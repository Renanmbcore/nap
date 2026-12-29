#include "scheduler.hh"

#include "console.hh"
#include "notifier.hh"
#include "utils.hh"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <sys/file.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace nap {

namespace {

constexpr const char* kLogindSuspendCommand =
    "gdbus call --system --dest org.freedesktop.login1 "
    "--object-path /org/freedesktop/login1 "
    "--method org.freedesktop.login1.Manager.Suspend true >/dev/null 2>&1";

constexpr const char* kSystemctlSuspendCommand = "systemctl suspend >/dev/null 2>&1";

constexpr int kNotifyLeadSeconds = 15;

int cron_lead_seconds(bool nowall) {
    return nowall ? 60 : 60 - kNotifyLeadSeconds;
}

bool runs_nap_now(const std::string& line) {
    return line.find("' --notify-suspend") != std::string::npos ||
           line.find("' now") != std::string::npos;
}

bool shift_cron_minute_back(std::time_t target_time,
                            std::tm& cron_tm_out,
                            int& lead_sleep_out) {
    std::tm target_tm{};
    if (!Utils::to_tm(target_time, target_tm)) {
        return false;
    }

    const int target_sec = target_tm.tm_sec;
    const std::time_t shifted_epoch = target_time - 60;
    if (!Utils::to_tm(shifted_epoch, cron_tm_out)) {
        return false;
    }

    lead_sleep_out = cron_lead_seconds(Notifier::nowall()) + target_sec;
    return true;
}

} // namespace

bool Scheduler::suspend(std::string& error_out) {
    error_out.clear();

    Console::verbose("Attempting suspend via logind D-Bus (gdbus)...");
    if (Utils::command_succeeds(kLogindSuspendCommand)) {
        Console::verbose("Suspend via logind D-Bus succeeded.");
        return true;
    }

    Console::verbose("logind D-Bus call failed; falling back to systemctl suspend...");
    if (Utils::command_succeeds(kSystemctlSuspendCommand)) {
        Console::verbose("Suspend via systemctl succeeded.");
        return true;
    }

    Console::verbose("systemctl suspend also failed.");
    error_out = "failed to suspend system via logind D-Bus or systemctl.";
    return false;
}

namespace {

constexpr const char* kWakeAlarmPath = "/sys/class/rtc/rtc0/wakealarm";
constexpr const char* kRtcClockPath = "/sys/class/rtc/rtc0/since_epoch";
constexpr long kOffsetStepSeconds = 15 * 60;
constexpr const char* kManualWakeOwner = Scheduler::kManualWakeOwner;

class WakeStateLock {
public:
    WakeStateLock() {
        std::error_code ignored;
        std::filesystem::create_directories("/var/lib/nap", ignored);
        fd_ = ::open("/var/lib/nap/wake.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0600);
        if (fd_ >= 0) {
            while (::flock(fd_, LOCK_EX) != 0 && errno == EINTR) {
            }
        }
    }
    ~WakeStateLock() {
        if (fd_ >= 0) {
            ::flock(fd_, LOCK_UN);
            ::close(fd_);
        }
    }
    WakeStateLock(const WakeStateLock&) = delete;
    WakeStateLock& operator=(const WakeStateLock&) = delete;

private:
    int fd_ = -1;
};

bool clear_rtc_via_rtcwake(std::string& error_out) {
    Console::verbose("Clearing RTC wake alarm via " + std::string(kWakeAlarmPath));
    std::ofstream out(kWakeAlarmPath);
    if (!out.is_open()) {
        error_out = std::string("failed to open ") + kWakeAlarmPath + " (check permissions).";
        Console::verbose("Failed to open sysfs wakealarm path.");
        return false;
    }
    out << "0\n";
    out.flush();
    if (!out.good()) {
        error_out = std::string("failed to clear ") + kWakeAlarmPath + ".";
        Console::verbose("Failed while clearing sysfs wakealarm path.");
        return false;
    }
    return true;
}

bool arm_rtc_via_rtcwake(std::time_t utc_epoch, std::string& error_out) {
    // rtcwake -m no uses the RTC_WKALM_SET ioctl without suspending.
    // --local matches the RTC timezone offset (-03:00 on this system).
    const std::string cmd =
        "rtcwake -m no --local -t " + std::to_string(static_cast<long long>(utc_epoch)) +
        " >/dev/null 2>&1";
    Console::verbose("Arming RTC wake alarm via ioctl: " + cmd);
    if (!Utils::command_succeeds(cmd)) {
        error_out = "rtcwake -m no failed (check permissions or rtc0).";
        return false;
    }
    return true;
}

bool read_rtc_offset(std::time_t now, long& offset_out, std::string& error_out) {
    std::ifstream in(kRtcClockPath);
    long long rtc_now = 0;
    if (!(in >> rtc_now)) {
        error_out = std::string("failed to read ") + kRtcClockPath + ".";
        return false;
    }
    offset_out = std::lround(static_cast<double>(rtc_now - now) / kOffsetStepSeconds) *
                 kOffsetStepSeconds;
    return true;
}

// A fixed path, so manual runs (sudo) and cron runs see the same state.
std::filesystem::path wake_state_path() {
    return "/var/lib/nap/wake.state";
}

// wake.state lists every wake that is still wanted, one "epoch owner" per line. The RTC holds
// only one alarm, so it gets the earliest; the others wait here for their turn.
struct PendingWake {
    std::time_t epoch = 0;
    std::string owner;
};

std::vector<PendingWake> read_all_pending_wakes() {
    std::vector<PendingWake> wakes;
    std::ifstream in(wake_state_path());
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        long long epoch = 0;
        if (!(fields >> epoch) || epoch <= 0) {
            continue;
        }
        std::string owner;
        std::getline(fields, owner);
        wakes.push_back(PendingWake{static_cast<std::time_t>(epoch), Utils::trim(owner)});
    }
    std::stable_sort(wakes.begin(), wakes.end(), [](const PendingWake& a, const PendingWake& b) {
        return a.epoch < b.epoch;
    });
    return wakes;
}

std::vector<PendingWake> filter_future_wakes(const std::vector<PendingWake>& wakes,
                                             std::time_t now) {
    std::vector<PendingWake> future;
    for (const auto& wake : wakes) {
        if (wake.epoch > now) {
            future.push_back(wake);
        }
    }
    return future;
}

void write_pending_wakes(const std::vector<PendingWake>& wakes) {
    const auto path = wake_state_path();
    std::error_code ignored;
    if (wakes.empty()) {
        std::filesystem::remove(path, ignored);
        return;
    }
    std::filesystem::create_directories(path.parent_path(), ignored);
    std::ofstream out(path, std::ios::trunc);
    for (const auto& wake : wakes) {
        out << wake.epoch;
        if (!wake.owner.empty()) {
            out << ' ' << wake.owner;
        }
        out << '\n';
    }
}

void add_pending_wake(std::vector<PendingWake>& wakes, const PendingWake& added) {
    const bool known = std::any_of(wakes.begin(), wakes.end(), [&added](const PendingWake& wake) {
        return wake.epoch == added.epoch && wake.owner == added.owner;
    });
    if (!known) {
        wakes.push_back(added);
    }
}

// The alarm the RTC holds now, in RTC time, or 0 if it is off.
long long hardware_wake_alarm() {
    std::ifstream in(kWakeAlarmPath);
    long long value = 0;
    return (in >> value) ? value : 0;
}

// Puts the earliest pending wake in the RTC via rtcwake ioctl. Caller must hold WakeStateLock.
bool arm_earliest_wake_locked(std::time_t now, std::string& error_out) {
    const auto all_wakes = read_all_pending_wakes();
    const auto future_wakes = filter_future_wakes(all_wakes, now);
    if (future_wakes.empty()) {
        write_pending_wakes({});
        return true;
    }

    long rtc_offset = 0;
    if (!read_rtc_offset(now, rtc_offset, error_out)) {
        return false; // Keep wake.state intact on read failure.
    }

    const long long wanted_rtc = future_wakes.front().epoch + rtc_offset;
    const long long current = hardware_wake_alarm();
    // Leave an earlier alarm that is still to come: another program set it.
    if (current > now + rtc_offset && current < wanted_rtc) {
        write_pending_wakes(future_wakes);
        return true;
    }

    std::string clear_error;
    if (current != 0 && !clear_rtc_via_rtcwake(clear_error)) {
        Console::warning("Warning: could not clear previous RTC alarm: " + clear_error);
    }
    Console::verbose("Arming RTC wake alarm (utc_epoch=" +
                     std::to_string(future_wakes.front().epoch) +
                     ", owner='" + future_wakes.front().owner + "').");
    if (!arm_rtc_via_rtcwake(future_wakes.front().epoch, error_out)) {
        return false; // Do not prune before a successful arm.
    }
    write_pending_wakes(future_wakes);
    return true;
}

// Forgets the wakes that match, and turns the RTC alarm off if it was one of them.
// Caller must hold WakeStateLock.
template <typename Predicate>
void drop_pending_wakes_locked(std::time_t now, Predicate matches) {
    auto wakes = filter_future_wakes(read_all_pending_wakes(), now);
    long rtc_offset = 0;
    std::string error;
    const bool have_offset = read_rtc_offset(now, rtc_offset, error);
    const long long current = hardware_wake_alarm();
    const bool armed_is_dropped =
        have_offset && std::any_of(wakes.begin(), wakes.end(), [&](const PendingWake& wake) {
            return matches(wake) && wake.epoch + rtc_offset == current;
        });
    wakes.erase(std::remove_if(wakes.begin(), wakes.end(), matches), wakes.end());
    write_pending_wakes(wakes);
    if (armed_is_dropped && !clear_rtc_via_rtcwake(error)) {
        Console::warning("Warning: could not clear RTC wake alarm: " + error);
    }
}

} // namespace

bool Scheduler::clear_wake_alarm(std::string& error_out) {
    error_out.clear();
    Console::verbose("Clearing existing RTC wake alarm.");
    WakeStateLock lock;
    write_pending_wakes({});
    return clear_rtc_via_rtcwake(error_out);
}

bool Scheduler::set_wake_alarm(std::time_t wake_time, std::string& error_out) {
    return set_wake_alarm(wake_time, "", false, error_out);
}

bool Scheduler::set_wake_alarm(std::time_t wake_time,
                               const std::string& owner_tag,
                               std::string& error_out) {
    return set_wake_alarm(wake_time, owner_tag, false, error_out);
}

bool Scheduler::set_wake_alarm(std::time_t wake_time,
                               const std::string& owner_tag,
                               bool allow_replace,
                               std::string& error_out) {
    error_out.clear();
    if (wake_time <= 0) {
        error_out = "invalid RTC wake timestamp.";
        return false;
    }

    const std::time_t now = std::time(nullptr);
    if (wake_time <= now) {
        error_out = "RTC wake timestamp is in the past or already due.";
        Console::verbose("Rejected stale RTC wake timestamp " + std::to_string(wake_time) +
                         " (now=" + std::to_string(now) + ").");
        return false;
    }

    WakeStateLock lock;
    auto wakes = filter_future_wakes(read_all_pending_wakes(), now);
    if (owner_tag == kManualWakeOwner) {
        // A new manual wake replaces the previous manual one; scheduled wakes stay intact.
        wakes.erase(std::remove_if(wakes.begin(), wakes.end(),
                                   [](const PendingWake& wake) {
                                       return wake.owner == kManualWakeOwner;
                                   }),
                    wakes.end());
    }
    (void)allow_replace;
    add_pending_wake(wakes, PendingWake{wake_time, owner_tag});
    write_pending_wakes(wakes);
    return arm_earliest_wake_locked(now, error_out);
}

namespace {

constexpr const char* kBeginPrefix = "# BEGIN NAP ";
constexpr const char* kEndPrefix = "# END NAP ";

bool read(std::string& content_out, std::string& error_out) {
    error_out.clear();
    Console::verbose("Reading current user crontab (crontab -l)...");
    int exit_code = 0;
    const std::string output = Utils::capture_output("crontab -l 2>/dev/null", exit_code);

    const bool has_no_crontab = exit_code == 1 && output.empty();
    if (exit_code != 0 && !has_no_crontab) {
        error_out = "failed to read crontab.";
        return false;
    }
    content_out = output;
    return true;
}

bool back_up(const std::string& previous, std::string& error_out) {
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') {
        error_out = "failed to backup crontab: HOME is not set.";
        return false;
    }

    const auto directory = std::filesystem::path(home) / ".local" / "state" / "nap";
    const auto path = directory / "crontab.bak";
    Console::verbose("Backing up crontab to " + path.string() + "...");

    std::error_code ignored;
    std::filesystem::create_directories(directory, ignored);
    std::ofstream out(path, std::ios::trunc);
    out << previous;
    out.flush();
    if (!out.good()) {
        error_out = "failed to backup crontab to " + path.string() + ".";
        return false;
    }
    return true;
}

bool write(const std::string& previous, const std::string& content, std::string& error_out) {
    error_out.clear();
    if (!back_up(previous, error_out)) {
        return false;
    }

    Console::verbose("Writing updated crontab (" + std::to_string(content.size()) + " bytes)...");
    const char* command = Console::is_verbose() ? "crontab -" : "crontab - >/dev/null 2>&1";
    bool succeeded = false;
    if (!Utils::pipe_to(command, content, succeeded)) {
        error_out = "failed to open crontab for writing.";
        return false;
    }
    if (!succeeded) {
        error_out = "failed to update crontab.";
        return false;
    }
    return true;
}

std::string without_block(const std::string& content, const std::string& tag) {
    const std::string begin_marker = kBeginPrefix + tag;
    const std::string end_marker = kEndPrefix + tag;

    std::istringstream input(content);
    std::ostringstream output;
    std::string line;
    bool inside_block = false;

    while (std::getline(input, line)) {
        const std::string trimmed = Utils::trim(line);
        if (!inside_block && trimmed == begin_marker) {
            inside_block = true;
        } else if (inside_block && trimmed == end_marker) {
            inside_block = false;
        } else if (!inside_block) {
            output << line << '\n';
        }
    }
    return output.str();
}

} // namespace

std::vector<Scheduler::Entry> Scheduler::list_entries(std::string& error_out) {
    std::vector<Entry> entries;
    std::string content;
    if (!read(content, error_out)) {
        return entries;
    }

    const std::string begin_prefix = kBeginPrefix;
    const std::string end_prefix = kEndPrefix;
    std::istringstream input(content);
    std::string line;
    std::string active_tag;

    while (std::getline(input, line)) {
        const std::string trimmed = Utils::trim(line);
        if (Utils::starts_with(trimmed, begin_prefix)) {
            active_tag = Utils::trim(trimmed.substr(begin_prefix.size()));
        } else if (Utils::starts_with(trimmed, end_prefix)) {
            active_tag.clear();
        } else if (!active_tag.empty() && !trimmed.empty()) {
            entries.push_back(Entry{active_tag, trimmed});
        }
    }

    Console::verbose("Found " + std::to_string(entries.size()) + " nap-managed crontab entries.");
    return entries;
}

bool Scheduler::install_block(const std::string& tag, const std::string& line, std::string& error_out) {
    Console::verbose("Installing crontab block tag='" + tag + "' line='" + line + "'");
    std::string content;
    if (!read(content, error_out)) {
        return false;
    }

    const std::string updated = without_block(content, tag) +
                                kBeginPrefix + tag + '\n' +
                                line + '\n' +
                                kEndPrefix + tag + '\n';
    return write(content, updated, error_out);
}

bool Scheduler::remove_block(const std::string& tag, std::string& error_out) {
    Console::verbose("Removing crontab block tag='" + tag + "'");
    std::string content;
    if (!read(content, error_out)) {
        return false;
    }
    if (!write(content, without_block(content, tag), error_out)) {
        return false;
    }

    // Forget only the wakes owned by this exact tag.
    WakeStateLock lock;
    drop_pending_wakes_locked(std::time(nullptr), [&tag](const PendingWake& wake) {
        return wake.owner == tag;
    });
    return true;
}

namespace {

constexpr std::time_t kSearchLimitSeconds = 50LL * 366 * 24 * 60 * 60;
constexpr const char* kWeekdayNames[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};

struct CronFields {
    std::string minute;
    std::string hour;
    std::string day;
    std::string month;
    std::string weekday;
};

struct DateGuard {
    int exact_year = -1;
    int min_ymd = -1;
    int max_ymd = -1;

    bool has_range() const { return min_ymd != -1 && max_ymd != -1; }

    bool allows(int year, int ymd) const {
        const bool year_ok = exact_year == -1 || year == exact_year;
        const bool range_ok = !has_range() || (ymd >= min_ymd && ymd <= max_ymd);
        return year_ok && range_ok;
    }
};

bool parse_fields(const std::string& line, CronFields& out) {
    std::istringstream input(line);
    return static_cast<bool>(input >> out.minute >> out.hour >> out.day >> out.month >>
                             out.weekday);
}

std::vector<int> field_values(const std::string& field) {
    std::vector<int> values;
    std::istringstream input(field);
    std::string part;
    while (std::getline(input, part, ',')) {
        int first = 0;
        int last = 0;
        const int count = std::sscanf(part.c_str(), "%d-%d", &first, &last);
        if (count < 1) {
            continue;
        }
        if (count == 1) {
            last = first;
        }
        for (int value = first; value <= last && value <= 59; ++value) {
            values.push_back(value);
        }
    }
    return values;
}

bool field_matches(const std::string& field, int actual) {
    if (field == "*") {
        return true;
    }
    const std::vector<int> values = field_values(field);
    return std::find(values.begin(), values.end(), actual) != values.end();
}

bool weekday_matches(const std::string& field, int weekday) {
    return field_matches(field, weekday) || (weekday == 0 && field_matches(field, 7));
}

std::string describe_weekdays(const std::string& field) {
    const std::vector<int> days = field_values(field);
    if (days.size() == 7) {
        return "day";
    }

    std::string names;
    for (int day : days) {
        if (!names.empty()) {
            names += ", ";
        }
        names += kWeekdayNames[day % 7];
    }
    return names.empty() ? field : names;
}

int sleep_offset_seconds(const std::string& line) {
    const std::string marker = "sleep ";
    const std::size_t pos = line.find(marker);
    if (pos == std::string::npos) {
        return 0;
    }
    const int seconds = std::atoi(line.c_str() + pos + marker.size());
    if (seconds <= 0) {
        return 0;
    }
    const int lead = cron_lead_seconds(line.find(" --nowall") != std::string::npos);
    if (runs_nap_now(line) && seconds >= lead) {
        return seconds - lead;
    }
    return seconds;
}

int number_after(const std::string& line, const std::string& token, std::size_t width) {
    const std::size_t pos = line.find(token);
    if (pos == std::string::npos || pos + token.size() + width > line.size()) {
        return -1;
    }
    return std::atoi(line.substr(pos + token.size(), width).c_str());
}

DateGuard parse_date_guard(const std::string& line) {
    DateGuard guard;

    const std::string equals_token = "\" = \"";
    const std::size_t equals_pos = line.find(equals_token);
    if (equals_pos != std::string::npos) {
        const std::size_t start = equals_pos + equals_token.size();
        if (start + 4 < line.size() && line[start + 4] == '"') {
            guard.exact_year = std::atoi(line.substr(start, 4).c_str());
        }
    }

    const int min_ymd = number_after(line, "-ge ", 8);
    const int max_ymd = number_after(line, "-le ", 8);
    if (min_ymd != -1 && max_ymd != -1) {
        guard.min_ymd = min_ymd;
        guard.max_ymd = max_ymd;
    }
    return guard;
}

std::string format_ymd(int ymd) {
    const std::string text = std::to_string(ymd);
    if (text.size() != 8) {
        return text;
    }
    return text.substr(0, 4) + "/" + text.substr(4, 2) + "/" + text.substr(6, 2);
}

bool starts_previous_day(const CronFields& fields, const std::string& line) {
    return runs_nap_now(line) && fields.hour == "23" && fields.minute == "59";
}

std::string shift_weekdays(const std::string& field, int days) {
    if (field == "*") {
        return field;
    }
    std::string shifted;
    for (int day : field_values(field)) {
        shifted += (shifted.empty() ? "" : ",") + std::to_string((day + days + 7) % 7);
    }
    return shifted;
}

int shift_ymd(int ymd, int days) {
    std::tm when{};
    when.tm_year = ymd / 10000 - 1900;
    when.tm_mon = ymd / 100 % 100 - 1;
    when.tm_mday = ymd % 100 + days;
    when.tm_hour = 12;
    std::time_t epoch = 0;
    std::tm result{};
    if (!Utils::to_epoch(when, epoch) || !Utils::to_tm(epoch, result)) {
        return ymd;
    }
    return (result.tm_year + 1900) * 10000 + (result.tm_mon + 1) * 100 + result.tm_mday;
}

std::string describe_time(const CronFields& fields, const std::string& line) {
    int hour = std::atoi(fields.hour.c_str());
    int minute = std::atoi(fields.minute.c_str());
    const int seconds = sleep_offset_seconds(line);

    if (runs_nap_now(line)) {
        minute += 1;
        if (minute >= 60) {
            minute -= 60;
            hour = (hour + 1) % 24;
        }
    }

    return seconds > 0 ? Utils::format_hms(hour, minute, seconds)
                       : Utils::format_hhmm(hour, minute);
}

std::string describe_schedule(const CronFields& fields, const DateGuard& guard) {
    if (guard.exact_year != -1) {
        return "";
    }
    if (guard.has_range()) {
        return " from " + format_ymd(guard.min_ymd) + " to " + format_ymd(guard.max_ymd);
    }
    if (fields.weekday != "*") {
        return " every " + describe_weekdays(fields.weekday);
    }
    return " every day";
}

std::string format_date(std::time_t timestamp) {
    std::tm when{};
    Utils::to_tm(timestamp, when);
    char buffer[16];
    const std::size_t length = std::strftime(buffer, sizeof(buffer), "%Y/%m/%d", &when);
    return std::string(buffer, length);
}

bool single_run_time(const CronFields& fields,
                     const DateGuard& guard,
                     int seconds,
                     std::time_t& out) {
    std::tm when{};
    when.tm_year = guard.exact_year - 1900;
    when.tm_mon = std::atoi(fields.month.c_str()) - 1;
    when.tm_mday = std::atoi(fields.day.c_str());
    when.tm_hour = std::atoi(fields.hour.c_str());
    when.tm_min = std::atoi(fields.minute.c_str());
    when.tm_sec = seconds;
    return Utils::to_epoch(when, out);
}

bool is_recurring_entry(const Scheduler::Entry& entry) {
    return parse_date_guard(entry.line).exact_year == -1;
}

bool one_shot_finished(const Scheduler::Entry& entry, std::time_t now) {
    if (is_recurring_entry(entry)) {
        return false;
    }

    const DateGuard guard = parse_date_guard(entry.line);
    if (guard.has_range() && guard.min_ymd != guard.max_ymd) {
        return false;
    }

    CronFields fields;
    if (!parse_fields(entry.line, fields)) {
        return false;
    }

    std::time_t sleep_time = 0;
    if (!single_run_time(fields, guard, sleep_offset_seconds(entry.line), sleep_time)) {
        return false;
    }
    if (runs_nap_now(entry.line)) {
        sleep_time += 60;
    }

    std::time_t finish_time = sleep_time;
    const std::string wake = Scheduler::wake_spec(entry.line);
    std::time_t wake_time = 0;
    if (!wake.empty() && Utils::resolve_next_wake_time(wake, sleep_time, wake_time)) {
        finish_time = wake_time;
    }
    return now >= finish_time;
}

struct NextWake {
    std::time_t wake_time = 0;
    std::string owner_tag;
};

std::optional<NextWake> next_scheduled_wake(std::time_t now) {
    std::string error;
    const auto entries = Scheduler::list_entries(error);
    if (!error.empty()) {
        return std::nullopt;
    }

    std::optional<NextWake> earliest;
    for (const auto& entry : entries) {
        const std::string wake = Scheduler::wake_spec(entry.line);
        if (wake.empty()) {
            continue;
        }
        std::time_t next_sleep = 0;
        if (!Scheduler::next_trigger_time(entry.line, now, next_sleep)) {
            continue;
        }
        std::time_t wake_time = 0;
        if (!Utils::resolve_next_wake_time(wake, next_sleep, wake_time) || wake_time <= now) {
            continue;
        }
        if (!earliest || wake_time < earliest->wake_time) {
            earliest = NextWake{wake_time, entry.tag};
        }
    }
    return earliest;
}

} // namespace

void Scheduler::sync_wake_alarm_to_next_occurrence(std::time_t now) {
    const auto next_wake = next_scheduled_wake(now);
    WakeStateLock lock;
    if (next_wake) {
        auto wakes = filter_future_wakes(read_all_pending_wakes(), now);
        add_pending_wake(wakes, PendingWake{next_wake->wake_time, next_wake->owner_tag});
        write_pending_wakes(wakes);
    }

    std::string error;
    if (!arm_earliest_wake_locked(now, error)) {
        Console::warning("Warning: could not arm the RTC wake alarm: " + error);
    }
}

bool Scheduler::ensure_pending_wake_armed(std::string& error_out) {
    error_out.clear();
    WakeStateLock lock;
    return arm_earliest_wake_locked(std::time(nullptr), error_out);
}

void Scheduler::reconcile_expired_one_shots(std::time_t now) {
    std::string error;
    const auto entries = list_entries(error);
    if (!error.empty()) {
        return;
    }

    for (const auto& entry : entries) {
        if (!one_shot_finished(entry, now)) {
            continue;
        }
        std::string rm_err;
        Console::verbose("Cleaning finished one-shot/date job: " + entry.tag);
        (void)remove_block(entry.tag, rm_err);
    }

    sync_wake_alarm_to_next_occurrence(now);
}

std::vector<Scheduler::QueueItem> Scheduler::list_queue(std::time_t now, std::string& error_out) {
    const auto entries = list_entries(error_out);
    if (!error_out.empty()) {
        return {};
    }

    std::vector<QueueItem> queue;
    queue.reserve(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        std::time_t next = 0;
        (void)next_trigger_time(entries[i].line, now, next);
        queue.push_back(QueueItem{i + 1, next, entries[i]});
    }
    return queue;
}

std::string Scheduler::wake_spec(const std::string& line) {
    const std::string flag = "--wake";
    std::size_t pos = line.find(flag);
    if (pos == std::string::npos) {
        return {};
    }
    pos += flag.size();
    while (pos < line.size() && std::isspace(static_cast<unsigned char>(line[pos])) != 0) {
        ++pos;
    }
    if (pos >= line.size()) {
        return {};
    }

    if (line[pos] == '\'') {
        const std::size_t close = line.find('\'', pos + 1);
        return close == std::string::npos ? std::string() : line.substr(pos + 1, close - pos - 1);
    }
    const std::size_t end = line.find_first_of(" \t", pos);
    return line.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

bool Scheduler::next_trigger_time(const std::string& line,
                                  std::time_t now,
                                  std::time_t& next_out) {
    CronFields fields;
    if (!parse_fields(line, fields)) {
        return false;
    }

    const int offset = sleep_offset_seconds(line);
    const int notify_shift = runs_nap_now(line) ? 60 : 0;
    const DateGuard guard = parse_date_guard(line);

    std::time_t cursor = (now / 60) * 60 - 60;
    const std::time_t limit = cursor + kSearchLimitSeconds;
    while (cursor < limit) {
        std::tm current{};
        Utils::to_tm(cursor, current);

        const int year = current.tm_year + 1900;
        const int ymd = year * 10000 + (current.tm_mon + 1) * 100 + current.tm_mday;
        const bool date_matches = field_matches(fields.day, current.tm_mday) &&
                                  field_matches(fields.month, current.tm_mon + 1) &&
                                  weekday_matches(fields.weekday, current.tm_wday) &&
                                  guard.allows(year, ymd);
        if (!date_matches) {
            current.tm_mday += 1;
            current.tm_hour = 0;
            current.tm_min = 0;
            current.tm_sec = 0;
            if (!Utils::to_epoch(current, cursor)) {
                return false;
            }
            continue;
        }

        if (field_matches(fields.minute, current.tm_min) &&
            field_matches(fields.hour, current.tm_hour) &&
            cursor + notify_shift + offset >= now) {
            next_out = cursor + notify_shift + offset;
            return true;
        }
        cursor += 60;
    }
    return false;
}

std::string Scheduler::describe(const Scheduler::Entry& entry) {
    CronFields fields;
    if (!parse_fields(entry.line, fields)) {
        return entry.line;
    }

    DateGuard guard = parse_date_guard(entry.line);
    std::time_t sleep_time = 0;
    const bool runs_once =
        guard.exact_year != -1 &&
        single_run_time(fields, guard, sleep_offset_seconds(entry.line), sleep_time);
    if (runs_once && runs_nap_now(entry.line)) {
        sleep_time += 60;
    }

    std::string text = "The system will sleep at " + describe_time(fields, entry.line);
    if (runs_once) {
        text += " (" + format_date(sleep_time) + ")";
    }

    const std::string wake = wake_spec(entry.line);
    if (!wake.empty()) {
        text += " and wake at " + wake;
        std::time_t wake_time = 0;
        if (runs_once && Utils::resolve_next_wake_time(wake, sleep_time, wake_time)) {
            text += " (" + format_date(wake_time) + ")";
        }
    }
    if (starts_previous_day(fields, entry.line)) {
        fields.weekday = shift_weekdays(fields.weekday, 1);
        if (guard.has_range()) {
            guard.min_ymd = shift_ymd(guard.min_ymd, 1);
            guard.max_ymd = shift_ymd(guard.max_ymd, 1);
        }
    }
    text += describe_schedule(fields, guard);
    return text;
}

namespace {

constexpr long kSameEntryWindowSeconds = 60;
constexpr long kCrossEntryWindowSeconds = 300;
constexpr int kMaxSampledTriggers = 14;

std::string binary_path() {
    char buffer[4096];
    const ssize_t length = ::readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
    if (length > 0) {
        return std::string(buffer, static_cast<std::size_t>(length));
    }
    return "/usr/local/bin/nap";
}

std::string build_payload_command(const WakeConfig& wake,
                                  const std::string& remove_tag,
                                  int delay_seconds,
                                  int cron_hour,
                                  int cron_minute) {
    const std::string binary = Utils::shell_quote(binary_path());
    std::ostringstream command;

    if (delay_seconds > 0) {
        command << "sleep " << delay_seconds << " && ";
    }
    command << binary << " --notify-suspend";
    command << " --at " << (cron_hour * 3600 + cron_minute * 60 + delay_seconds) % 86400;
    if (Notifier::nowall()) {
        command << " --nowall";
    }
    if (wake.enabled && !wake.wake_spec.empty()) {
        command << " --wake " << Utils::shell_quote(wake.wake_spec);
    }
    if (!remove_tag.empty()) {
        command << " --tag " << Utils::shell_quote(remove_tag);
    }
    return command.str();
}

std::string build_one_shot_line(std::time_t sleep_time,
                                const WakeConfig& wake,
                                const std::string& tag) {
    std::tm cron_tm{};
    int lead_sleep = cron_lead_seconds(Notifier::nowall());
    if (!shift_cron_minute_back(sleep_time, cron_tm, lead_sleep)) {
        Utils::to_tm(sleep_time, cron_tm);
        lead_sleep = 0;
    }

    std::ostringstream line;
    line << cron_tm.tm_min << ' ' << cron_tm.tm_hour << ' ' << cron_tm.tm_mday << ' '
         << (cron_tm.tm_mon + 1) << " * "
         << "[ \"$(date +\\%Y)\" = \"" << (cron_tm.tm_year + 1900) << "\" ] && "
         << build_payload_command(wake, tag, lead_sleep, cron_tm.tm_hour, cron_tm.tm_min);
    return line.str();
}

bool within_window(std::time_t a, std::time_t b, long window_seconds) {
    return a != 0 && b != 0 && std::abs(std::difftime(a, b)) < window_seconds;
}

std::vector<std::time_t> collect_triggers(const std::string& line,
                                          std::time_t from,
                                          int max_count = kMaxSampledTriggers) {
    std::vector<std::time_t> triggers;
    std::time_t cursor = from;
    for (int i = 0; i < max_count; ++i) {
        std::time_t next = 0;
        if (!Scheduler::next_trigger_time(line, cursor, next)) {
            break;
        }
        triggers.push_back(next);
        cursor = next + 60;
    }
    return triggers;
}

// Primary conflict is sleep_time vs sleep_time; wake is only checked against another job's sleep.
const char* pair_conflict_kind(std::time_t new_sleep,
                               std::time_t new_wake,
                               std::time_t existing_sleep,
                               std::time_t existing_wake,
                               long window_seconds) {
    const bool sleep_sleep = within_window(existing_sleep, new_sleep, window_seconds);
    const bool new_sleep_vs_old_wake = within_window(new_sleep, existing_wake, window_seconds);
    const bool new_wake_vs_old_sleep = within_window(new_wake, existing_sleep, window_seconds);

    if (sleep_sleep) {
        return "sleep";
    }
    if (new_sleep_vs_old_wake) {
        return "sleep vs existing wake";
    }
    if (new_wake_vs_old_sleep) {
        return "wake vs existing sleep";
    }
    return nullptr;
}

const char* entry_conflict_kind(const Scheduler::Entry& entry,
                                const std::string& candidate_tag,
                                const std::vector<std::time_t>& new_sleeps,
                                const WakeConfig& new_wake,
                                std::time_t now,
                                long& used_window_out) {
    const auto existing_sleeps = collect_triggers(entry.line, now);
    if (existing_sleeps.empty()) {
        return nullptr;
    }
    const std::string existing_wake_spec = Scheduler::wake_spec(entry.line);
    const bool same_entry = !candidate_tag.empty() && entry.tag == candidate_tag;
    used_window_out = same_entry ? kSameEntryWindowSeconds : kCrossEntryWindowSeconds;

    for (std::time_t new_sleep : new_sleeps) {
        std::time_t new_wake_time = 0;
        if (new_wake.enabled && !new_wake.wake_spec.empty()) {
            Utils::resolve_next_wake_time(new_wake.wake_spec, new_sleep, new_wake_time);
        } else if (new_wake.enabled) {
            new_wake_time = new_wake.wake_time;
        }

        for (std::time_t existing_sleep : existing_sleeps) {
            std::time_t existing_wake_time = 0;
            if (!existing_wake_spec.empty()) {
                Utils::resolve_next_wake_time(existing_wake_spec, existing_sleep, existing_wake_time);
            }
            if (const char* kind = pair_conflict_kind(
                    new_sleep, new_wake_time, existing_sleep, existing_wake_time, used_window_out)) {
                return kind;
            }
        }
    }
    return nullptr;
}

enum class ConflictPolicy {
    WarnOnly,
    ReplaceOrPrompt,
};

bool resolve_conflicts(const std::string& candidate_tag,
                       const std::vector<std::time_t>& new_sleeps,
                       const WakeConfig& wake,
                       bool new_is_one_shot,
                       ConflictPolicy policy,
                       std::string& error_out) {
    const std::time_t now = std::time(nullptr);
    const auto entries = Scheduler::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }

    std::vector<std::string> removable_tags;
    bool hits_recurring = false;
    std::string details;

    for (std::size_t i = 0; i < entries.size(); ++i) {
        long used_window = kCrossEntryWindowSeconds;
        const char* kind = entry_conflict_kind(
            entries[i], candidate_tag, new_sleeps, wake, now, used_window);
        if (kind == nullptr) {
            continue;
        }
        if (new_is_one_shot && is_recurring_entry(entries[i])) {
            hits_recurring = true;
        }
        removable_tags.push_back(entries[i].tag);
        details += "\n  " + std::to_string(i + 1) + ". [" + kind + ", " +
                   std::to_string(used_window) + "s] " + Scheduler::describe(entries[i]);
    }

    if (removable_tags.empty()) {
        return true;
    }

    Console::warning("Warning: schedule conflicts detected (cross-entry " +
                     std::to_string(kCrossEntryWindowSeconds) + "s / same-entry " +
                     std::to_string(kSameEntryWindowSeconds) + "s):" + details);

    if (policy == ConflictPolicy::WarnOnly) {
        return true;
    }

    if (hits_recurring) {
        Console::warning("Note: replacing would delete the entire recurring job(s) listed above.");
        if (!Console::confirm("Proceed anyway and keep recurring job(s) intact")) {
            error_out = "kept existing job(s); nothing was scheduled.";
            return false;
        }
        return true;
    }

    if (!Console::confirm("Replace conflicting job(s)")) {
        error_out = "kept existing job(s); nothing was scheduled.";
        return false;
    }

    for (const auto& tag : removable_tags) {
        if (!Scheduler::remove_block(tag, error_out)) {
            return false;
        }
    }
    return true;
}

int next_queue_seq(const std::vector<Scheduler::Entry>& entries) {
    int max_seq = 0;
    for (const auto& entry : entries) {
        if (entry.tag.size() >= 6 && entry.tag[0] == 'q') {
            const std::size_t dash = entry.tag.find('-', 1);
            if (dash != std::string::npos && Utils::is_all_digits(entry.tag.substr(1, dash - 1))) {
                max_seq = std::max(max_seq, std::stoi(entry.tag.substr(1, dash - 1)));
            }
        }
    }
    return max_seq + 1;
}

std::string make_queue_tag(const std::string& base_tag,
                           const std::vector<Scheduler::Entry>& entries) {
    char prefix[16];
    std::snprintf(prefix, sizeof(prefix), "q%04d-", next_queue_seq(entries));
    std::string candidate = std::string(prefix) + base_tag;
    auto exists = [&entries](const std::string& name) {
        return std::any_of(entries.begin(), entries.end(),
                           [&name](const Scheduler::Entry& e) { return e.tag == name; });
    };
    if (!exists(candidate)) {
        return candidate;
    }
    for (int i = 2;; ++i) {
        const std::string alt = candidate + "-" + std::to_string(i);
        if (!exists(alt)) {
            return alt;
        }
    }
}

bool wait_in_background(std::time_t sleep_time,
                        const WakeConfig& wake,
                        const std::string& tag,
                        std::string& error_out) {
    const auto previous_hup = std::signal(SIGHUP, SIG_IGN);
    const pid_t pid = ::fork();
    if (pid != 0) {
        std::signal(SIGHUP, previous_hup);
        if (pid < 0) {
            error_out = "failed to start the background timer.";
            return false;
        }
        return true;
    }

    ::setsid();
    const int null_fd = ::open("/dev/null", O_RDWR);
    if (null_fd >= 0) {
        ::dup2(null_fd, STDIN_FILENO);
        ::dup2(null_fd, STDOUT_FILENO);
        ::dup2(null_fd, STDERR_FILENO);
        if (null_fd > STDERR_FILENO) {
            ::close(null_fd);
        }
    }

    const std::time_t lead = Notifier::nowall() ? 0 : kNotifyLeadSeconds;
    std::this_thread::sleep_until(std::chrono::system_clock::from_time_t(sleep_time - lead));

    // The machine slept through the scheduled time: do not suspend it late.
    if (std::time(nullptr) > sleep_time + 60) {
        ::_exit(0);
    }

    std::string error;
    const auto entries = Scheduler::list_entries(error);
    const bool still_scheduled =
        std::any_of(entries.begin(), entries.end(),
                    [&tag](const Scheduler::Entry& entry) { return entry.tag == tag; });
    const bool ok = !still_scheduled || Scheduler::prompt_and_suspend(wake, tag, error);
    ::_exit(ok ? 0 : 1);
}

bool install_recurring(std::time_t first_sleep_time,
                       const WakeConfig& wake,
                       const std::string& cron_expr,
                       const std::string& guard,
                       std::string& tag,
                       bool remove_after_run,
                       std::string& error_out) {
    Scheduler::reconcile_expired_one_shots(std::time(nullptr));

    const std::string probe_line =
        cron_expr + " " + (guard.empty() ? "" : guard + " && ") + "true";
    std::vector<std::time_t> new_sleeps = collect_triggers(probe_line, std::time(nullptr));
    if (new_sleeps.empty()) {
        new_sleeps.push_back(first_sleep_time);
    }
    if (!resolve_conflicts(tag, new_sleeps, wake, remove_after_run,
                           ConflictPolicy::ReplaceOrPrompt, error_out)) {
        return false;
    }

    const auto entries = Scheduler::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }
    tag = make_queue_tag(tag, entries);

    std::tm first_sleep{};
    Utils::to_tm(first_sleep_time, first_sleep);

    std::string effective_cron = cron_expr;
    std::string effective_guard = guard;
    int delay_seconds = cron_lead_seconds(Notifier::nowall()) + first_sleep.tm_sec;

    std::istringstream iss(cron_expr);
    std::string min_s, hour_s, dom_s, mon_s, dow_s;
    if (iss >> min_s >> hour_s >> dom_s >> mon_s >> dow_s &&
        Utils::is_all_digits(min_s) && Utils::is_all_digits(hour_s)) {
        std::tm shifted_tm = first_sleep;
        shifted_tm.tm_hour = std::stoi(hour_s);
        shifted_tm.tm_min = std::stoi(min_s);
        shifted_tm.tm_sec = 0;
        std::time_t shifted_epoch = 0;
        if (Utils::to_epoch(shifted_tm, shifted_epoch)) {
            std::tm prev_tm{};
            if (Utils::to_tm(shifted_epoch - 60, prev_tm)) {
                const bool previous_day = shifted_tm.tm_hour == 0 && shifted_tm.tm_min == 0;
                if (previous_day) {
                    if (dom_s != "*") {
                        dom_s = std::to_string(prev_tm.tm_mday);
                        mon_s = std::to_string(prev_tm.tm_mon + 1);
                    }
                    dow_s = shift_weekdays(dow_s, -1);

                    const DateGuard dates = parse_date_guard(guard);
                    if (dates.has_range()) {
                        effective_guard = Utils::range_guard(shift_ymd(dates.min_ymd, -1),
                                                             shift_ymd(dates.max_ymd, -1));
                    } else if (dates.exact_year != -1) {
                        effective_guard = Utils::year_guard(prev_tm.tm_year + 1900);
                    }
                }
                effective_cron = std::to_string(prev_tm.tm_min) + ' ' +
                                 std::to_string(prev_tm.tm_hour) + ' ' +
                                 dom_s + ' ' + mon_s + ' ' + dow_s;
            }
        }
    }

    const std::string prefix = effective_guard.empty() ? "" : effective_guard + " && ";
    std::istringstream cron_fields(effective_cron);
    int cron_minute = 0;
    int cron_hour = 0;
    cron_fields >> cron_minute >> cron_hour;
    const std::string command = build_payload_command(
        wake, remove_after_run ? tag : "", delay_seconds, cron_hour, cron_minute);
    if (!Scheduler::install_block(tag, effective_cron + " " + prefix + command, error_out)) {
        return false;
    }
    Scheduler::sync_wake_alarm_to_next_occurrence(std::time(nullptr));
    return true;
}

// Why a delayed suspend cannot be scheduled, or empty if it can.
std::string delay_collision(std::time_t delayed_sleep,
                            const WakeConfig& wake,
                            const std::string& running_tag,
                            const std::vector<Scheduler::Entry>& entries) {
    if (wake.enabled && !Utils::is_relative_duration(wake.wake_spec) &&
        wake.wake_time - delayed_sleep < Utils::kMinWakeGapSeconds) {
        return "the delayed suspend would reach the wake time " + wake.wake_spec;
    }

    // Start a minute ahead, so the occurrence being delayed is not counted.
    const std::time_t from = std::time(nullptr) + 60;
    for (const auto& entry : entries) {
        if (entry.tag == running_tag) {
            continue;
        }
        long window = kCrossEntryWindowSeconds;
        if (entry_conflict_kind(entry, "", {delayed_sleep}, wake, from, window) != nullptr) {
            return Scheduler::describe(entry);
        }
    }
    return {};
}

} // namespace

bool Scheduler::check_immediate_conflicts(std::time_t now,
                                          const WakeConfig& wake,
                                          std::string& error_out) {
    reconcile_expired_one_shots(now);
    return resolve_conflicts("", {now}, wake, true, ConflictPolicy::WarnOnly, error_out);
}

bool Scheduler::prompt_and_suspend(const WakeConfig& wake,
                                   const std::string& remove_tag,
                                   std::string& error_out) {
    error_out.clear();

    std::string summary = "System will suspend in " + std::to_string(kNotifyLeadSeconds) + "s";
    if (wake.enabled && !wake.wake_spec.empty()) {
        summary += "\nWake alarm: " + wake.wake_spec;
    }

    // Add this job's wake to the pending ones.
    std::time_t wake_time = wake.wake_time;
    if (wake.enabled) {
        if (Utils::is_relative_duration(wake.wake_spec)) {
            const int lead = Notifier::nowall() ? 0 : kNotifyLeadSeconds;
            (void)Utils::resolve_next_wake_time(wake.wake_spec, std::time(nullptr) + lead,
                                                wake_time);
        }
        if (!set_wake_alarm(wake_time, remove_tag, false, error_out)) {
            return false;
        }
    }

    std::string notify_err;
    const NotifyDecision decision =
        Notifier::prompt_before_suspend(summary, kNotifyLeadSeconds, notify_err);
    if (!notify_err.empty()) {
        Console::warning("Warning: " + notify_err);
    }

    const auto dropped_run = [&](const PendingWake& pending) {
        return pending.owner != kManualWakeOwner &&
               ((wake.enabled && pending.epoch == wake_time) ||
                (!remove_tag.empty() && pending.owner == remove_tag));
    };

    if (decision == NotifyDecision::Skip) {
        const std::time_t now = std::time(nullptr);
        {
            WakeStateLock lock;
            drop_pending_wakes_locked(now, dropped_run);
        }
        sync_wake_alarm_to_next_occurrence(now);
        return true;
    }

    if (decision == NotifyDecision::Delay5m) {
        const std::time_t now = std::time(nullptr);
        std::string clear_err;
        const std::time_t delayed_sleep = now + 300;

        {
            WakeStateLock lock;
            drop_pending_wakes_locked(now, dropped_run);
        }

        const auto entries = list_entries(error_out);
        if (!error_out.empty()) {
            return false;
        }
        const std::string collision = delay_collision(delayed_sleep, wake, remove_tag, entries);
        if (!collision.empty()) {
            Console::warning("Warning: not delayed, it collides: " + collision);
            sync_wake_alarm_to_next_occurrence(now);
            return true;
        }
        WakeConfig delayed_wake = wake;
        if (wake.enabled && !wake.wake_spec.empty()) {
            if (!Utils::resolve_next_wake_time(wake.wake_spec, delayed_sleep,
                                               delayed_wake.wake_time)) {
                error_out = "invalid wake time (must be at least 60s after suspend): " +
                            wake.wake_spec;
                return false;
            }
        }
        const std::string delay_tag =
            make_queue_tag("delay-" + std::to_string(delayed_sleep), entries);
        if (!install_block(delay_tag, build_one_shot_line(delayed_sleep, delayed_wake, delay_tag),
                           error_out)) {
            return false;
        }
        if (!remove_tag.empty()) {
            (void)remove_block(remove_tag, clear_err);
        }
        sync_wake_alarm_to_next_occurrence(now);
        return true;
    }

    if (!wake.enabled && !ensure_pending_wake_armed(error_out)) {
        return false;
    }
    if (!suspend(error_out)) {
        return false;
    }
    if (!remove_tag.empty() && !wake.enabled) {
        std::string rm_err;
        (void)remove_block(remove_tag, rm_err);
    }
    return true;
}

bool Scheduler::schedule_once(std::time_t sleep_time,
                              const WakeConfig& wake,
                              std::string& tag,
                              std::string& error_out) {
    Console::verbose("Scheduling one-shot suspend at epoch " + std::to_string(sleep_time));
    reconcile_expired_one_shots(std::time(nullptr));

    if (!resolve_conflicts(tag, {sleep_time}, wake, true,
                           ConflictPolicy::ReplaceOrPrompt, error_out)) {
        return false;
    }

    const auto entries = list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }
    tag = make_queue_tag(tag, entries);

    const std::time_t now = std::time(nullptr);
    std::tm cron_tm{};
    int lead_sleep = cron_lead_seconds(Notifier::nowall());
    std::time_t shifted_cron_epoch = sleep_time - 60;

    if (shift_cron_minute_back(sleep_time, cron_tm, lead_sleep)) {
        std::tm shifted_start = cron_tm;
        shifted_start.tm_sec = 0;
        std::time_t minute_tick = 0;
        if (Utils::to_epoch(shifted_start, minute_tick)) {
            shifted_cron_epoch = minute_tick;
        }
    }

    if (sleep_time <= now || shifted_cron_epoch <= now) {
        Console::verbose(
            "Shifted cron minute has already started or passed (now=" + std::to_string(now) +
            ", shifted_cron_epoch=" + std::to_string(shifted_cron_epoch) +
            ", sleep_time=" + std::to_string(sleep_time) +
            "); waiting in a background process instead.");
        if (!install_block(tag, build_one_shot_line(sleep_time, wake, tag), error_out)) {
            return false;
        }
        sync_wake_alarm_to_next_occurrence(now);
        return wait_in_background(sleep_time, wake, tag, error_out);
    }

    if (!Scheduler::install_block(tag, build_one_shot_line(sleep_time, wake, tag), error_out)) {
        return false;
    }
    sync_wake_alarm_to_next_occurrence(now);
    return true;
}

bool Scheduler::schedule_repeat(std::time_t first_sleep_time,
                                const WakeConfig& wake,
                                const std::string& cron_expr,
                                std::string& tag,
                                std::string& error_out) {
    Console::verbose("Scheduling repeat entry tag='" + tag + "' cron='" + cron_expr + "'");
    return install_recurring(first_sleep_time, wake, cron_expr, "", tag, false, error_out);
}

bool Scheduler::schedule_date(DateSpec& date,
                              const WakeConfig& wake,
                              std::string& error_out) {
    Console::verbose("Scheduling date entry tag='" + date.tag + "' cron='" + date.cron_expr + "'");
    return install_recurring(date.first_sleep_time, wake, date.cron_expr, date.guard, date.tag,
                             date.single_day, error_out);
}

} // namespace nap
