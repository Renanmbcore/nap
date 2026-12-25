#include "scheduler.hh"

#include "console.hh"
#include "utils.hh"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <unistd.h>
#include <vector>

namespace nap {

namespace {

constexpr const char* kLogindSuspendCommand =
    "gdbus call --system --dest org.freedesktop.login1 "
    "--object-path /org/freedesktop/login1 "
    "--method org.freedesktop.login1.Manager.Suspend true >/dev/null 2>&1";

constexpr const char* kSystemctlSuspendCommand = "systemctl suspend >/dev/null 2>&1";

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
constexpr long kOffsetStepSeconds = 15 * 60; // every time zone offset is a multiple

bool write_wake_alarm(const std::string& value, std::string& error_out) {
    Console::verbose("Writing '" + value + "' to " + kWakeAlarmPath);
    std::ofstream out(kWakeAlarmPath);
    if (!out.is_open()) {
        error_out = std::string("failed to open ") + kWakeAlarmPath + " (check permissions).";
        Console::verbose("Failed to open sysfs wakealarm path.");
        return false;
    }
    out << value << '\n';
    out.flush();
    if (!out.good()) {
        error_out = std::string("failed to write ") + kWakeAlarmPath + ".";
        Console::verbose("Failed while writing to sysfs wakealarm path.");
        return false;
    }
    return true;
}

// How far the hardware clock is ahead of UTC. It is measured, because the clock
// may hold UTC or local time. Rounding absorbs ordinary clock drift.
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

} // namespace

bool Scheduler::clear_wake_alarm(std::string& error_out) {
    error_out.clear();
    Console::verbose("Clearing existing RTC wake alarm.");
    return write_wake_alarm("0", error_out);
}

bool Scheduler::set_wake_alarm(std::time_t wake_time, std::string& error_out) {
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

    long rtc_offset = 0;
    if (!read_rtc_offset(now, rtc_offset, error_out)) {
        return false;
    }
    const std::time_t rtc_epoch = wake_time + rtc_offset;

    std::string clear_error;
    if (!clear_wake_alarm(clear_error)) {
        Console::warning("Warning: could not clear previous RTC alarm: " + clear_error);
    }

    const std::string value = std::to_string(rtc_epoch);
    Console::verbose("Setting RTC wake alarm to epoch " + value +
                     " (utc_epoch=" + std::to_string(wake_time) +
                     ", rtc_offset=" + std::to_string(rtc_offset) + ")");
    return write_wake_alarm(value, error_out);
}

namespace {

constexpr const char* kBeginPrefix = "# BEGIN NAP ";
constexpr const char* kEndPrefix = "# END NAP ";

bool read(std::string& content_out, std::string& error_out) {
    error_out.clear();
    Console::verbose("Reading current user crontab (crontab -l)...");
    int exit_code = 0;
    const std::string output = Utils::capture_output("crontab -l 2>/dev/null", exit_code);

    // Exit code 1 with no output is how crontab reports "no crontab yet".
    const bool has_no_crontab = exit_code == 1 && output.empty();
    if (exit_code != 0 && !has_no_crontab) {
        error_out = "failed to read crontab.";
        return false;
    }
    content_out = output;
    return true;
}

// Saves the crontab as it was before nap changes it.
bool back_up(const std::string& previous, std::string& error_out) {
    const char* home = std::getenv("HOME");
    if (home == nullptr || *home == '\0') {
        error_out = "failed to backup crontab: HOME is not set.";
        return false;
    }

    const auto directory = std::filesystem::path(home) / ".local" / "state" / "nap";
    const auto path = directory / "crontab.bak";
    Console::verbose("Backing up crontab to " + path.string() + "...");

    std::error_code ignored; // a failure here shows up when writing the file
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

    // without_block() always ends non-empty output with a newline.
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
    return write(content, without_block(content, tag), error_out);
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

// Date restrictions that nap expresses as shell tests; -1 means not present.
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

// Values of a numeric cron field such as "5", "1-5" or "6,0". Other tokens are skipped.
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

// Cron accepts both 0 and 7 for Sunday.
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

// The delay of the job's leading "sleep N" command, or 0.
int sleep_offset_seconds(const std::string& line) {
    const std::string marker = "sleep ";
    const std::size_t pos = line.find(marker);
    if (pos == std::string::npos) {
        return 0;
    }
    const int seconds = std::atoi(line.c_str() + pos + marker.size());
    return seconds > 0 ? seconds : 0;
}

// Reads the fixed-width number that follows token, or -1.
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

std::string describe_time(const CronFields& fields, const std::string& line) {
    const int hour = std::atoi(fields.hour.c_str());
    const int minute = std::atoi(fields.minute.c_str());
    const int seconds = sleep_offset_seconds(line);
    return seconds > 0 ? Utils::format_hms(hour, minute, seconds)
                       : Utils::format_hhmm(hour, minute);
}

std::string describe_schedule(const CronFields& fields, const DateGuard& guard) {
    if (guard.exact_year != -1 && fields.day != "*" && fields.month != "*") {
        char date[32];
        std::snprintf(date, sizeof(date), "%04d/%02d/%02d", guard.exact_year,
                      std::atoi(fields.month.c_str()), std::atoi(fields.day.c_str()));
        return std::string(" on ") + date;
    }
    if (guard.has_range()) {
        return " from " + format_ymd(guard.min_ymd) + " to " + format_ymd(guard.max_ymd);
    }
    if (fields.weekday != "*") {
        return " every " + describe_weekdays(fields.weekday);
    }
    return " every day";
}

} // namespace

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
    const DateGuard guard = parse_date_guard(line);

    std::time_t cursor = (now / 60) * 60;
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
            // Skip to the next midnight, so that distant dates stay cheap to reach.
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
            field_matches(fields.hour, current.tm_hour) && cursor + offset >= now) {
            next_out = cursor + offset;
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

    std::string text = "the system will sleep at " + describe_time(fields, entry.line);
    const std::string wake = wake_spec(entry.line);
    if (!wake.empty()) {
        text += " and wake at " + wake;
    }
    text += describe_schedule(fields, parse_date_guard(entry.line));
    return text;
}

namespace {

constexpr long kConflictWindowSeconds = 60;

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
                                  int delay_seconds) {
    const std::string binary = Utils::shell_quote(binary_path());
    std::ostringstream command;

    if (delay_seconds > 0) {
        command << "sleep " << delay_seconds << " && ";
    }
    command << binary << " now";
    if (wake.enabled && !wake.wake_spec.empty()) {
        command << " --wake " << Utils::shell_quote(wake.wake_spec);
    }
    if (!remove_tag.empty()) {
        command << " && " << binary << " --cron-remove " << Utils::shell_quote(remove_tag);
    }
    return command.str();
}

// A cron line guarded by year, so it matches in a single year only.
std::string build_one_shot_line(std::time_t sleep_time,
                                const WakeConfig& wake,
                                const std::string& tag) {
    std::tm when{};
    Utils::to_tm(sleep_time, when);

    std::ostringstream line;
    line << when.tm_min << ' ' << when.tm_hour << ' ' << when.tm_mday << ' '
         << (when.tm_mon + 1) << " * "
         << "[ \"$(date +\\%Y)\" = \"" << (when.tm_year + 1900) << "\" ] && "
         << build_payload_command(wake, tag, when.tm_sec);
    return line.str();
}

bool within_conflict_window(std::time_t a, std::time_t b) {
    return a != 0 && b != 0 && std::abs(std::difftime(a, b)) < kConflictWindowSeconds;
}

std::string unique_tag(const std::string& base_tag,
                       const std::vector<Scheduler::Entry>& entries) {
    auto exists = [&entries](const std::string& candidate) {
        return std::any_of(entries.begin(), entries.end(),
                           [&candidate](const Scheduler::Entry& entry) {
                               return entry.tag == candidate;
                           });
    };

    if (!exists(base_tag)) {
        return base_tag;
    }
    for (int i = 2;; ++i) {
        const std::string candidate = base_tag + "-" + std::to_string(i);
        if (!exists(candidate)) {
            return candidate;
        }
    }
}

// Describes how an existing job clashes with the new times, or returns nullptr.
const char* conflict_kind(const Scheduler::Entry& entry,
                          std::time_t sleep_time,
                          std::time_t wake_time,
                          std::time_t now) {
    std::time_t entry_sleep = 0;
    if (!Scheduler::next_trigger_time(entry.line, now, entry_sleep)) {
        return nullptr;
    }
    const bool sleep_clash = within_conflict_window(entry_sleep, sleep_time);

    bool wake_clash = false;
    const std::string wake_spec = Scheduler::wake_spec(entry.line);
    std::time_t entry_wake = 0;
    if (wake_time != 0 && !wake_spec.empty() &&
        Utils::resolve_next_wake_time(wake_spec, entry_sleep, entry_wake)) {
        wake_clash = within_conflict_window(entry_wake, wake_time);
    }

    if (sleep_clash && wake_clash) {
        return "sleep & wake";
    }
    if (sleep_clash) {
        return "sleep";
    }
    return wake_clash ? "wake" : nullptr;
}

// Finds entries that conflict on sleep, wake, or both (within 60s), warns,
// and offers to replace them. Returns false if the user declines or on error.
bool resolve_conflicts(std::time_t sleep_time, const WakeConfig& wake, std::string& error_out) {
    const std::time_t now = std::time(nullptr);
    const std::time_t wake_time = wake.enabled ? wake.wake_time : 0;
    Console::verbose("Checking schedule conflicts within " +
                     std::to_string(kConflictWindowSeconds) + " seconds (sleep=" +
                     std::to_string(sleep_time) + ", wake=" + std::to_string(wake_time) + ")...");

    const auto entries = Scheduler::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }

    std::vector<std::string> conflicting_tags;
    std::string details;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const char* kind = conflict_kind(entries[i], sleep_time, wake_time, now);
        if (kind != nullptr) {
            conflicting_tags.push_back(entries[i].tag);
            details += "\n  " + std::to_string(i + 1) + ". " +
                       Scheduler::describe(entries[i]);
        }
    }

    if (conflicting_tags.empty()) {
        return true;
    }

    Console::warning("Warning: schedule conflicts within " +
                     std::to_string(kConflictWindowSeconds) + " seconds:" + details);

    if (!Console::confirm("Replace conflicting job(s)")) {
        error_out = "kept existing job(s); nothing was scheduled.";
        return false;
    }

    for (const auto& tag : conflicting_tags) {
        if (!Scheduler::remove_block(tag, error_out)) {
            return false;
        }
    }
    return true;
}

bool suspend_now(const WakeConfig& wake, std::string& error_out) {
    error_out.clear();
    Console::verbose("Executing immediate suspend (wake_enabled=" +
                     std::string(wake.enabled ? "true" : "false") + ")...");
    if (wake.enabled && wake.wake_time > 0 && !Scheduler::set_wake_alarm(wake.wake_time, error_out)) {
        return false;
    }
    return Scheduler::suspend(error_out);
}

// guard is an optional shell test that must pass for the job to run.
bool install_recurring(std::time_t first_sleep_time,
                       const WakeConfig& wake,
                       const std::string& cron_expr,
                       const std::string& guard,
                       const std::string& tag,
                       bool remove_after_run,
                       std::string& error_out) {
    if (!resolve_conflicts(first_sleep_time, wake, error_out)) {
        return false;
    }

    const auto entries = Scheduler::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }
    const std::string block_tag = unique_tag(tag, entries);

    // Dated jobs keep the seconds of the requested time.
    std::tm first_sleep{};
    Utils::to_tm(first_sleep_time, first_sleep);
    const int delay_seconds = guard.empty() ? 0 : first_sleep.tm_sec;

    const std::string prefix = guard.empty() ? "" : guard + " && ";
    const std::string command =
        build_payload_command(wake, remove_after_run ? block_tag : "", delay_seconds);
    return Scheduler::install_block(block_tag, cron_expr + " " + prefix + command, error_out);
}

} // namespace

bool Scheduler::schedule_once(std::time_t sleep_time,
                              const WakeConfig& wake,
                              const std::string& tag,
                              std::string& error_out) {
    Console::verbose("Scheduling one-shot suspend at epoch " + std::to_string(sleep_time));
    if (!resolve_conflicts(sleep_time, wake, error_out)) {
        return false;
    }

    if (sleep_time <= std::time(nullptr)) {
        Console::verbose("Target time is now or in the past; executing immediately.");
        return suspend_now(wake, error_out);
    }

    return Scheduler::install_block(tag, build_one_shot_line(sleep_time, wake, tag), error_out);
}

bool Scheduler::schedule_repeat(std::time_t first_sleep_time,
                                const WakeConfig& wake,
                                const std::string& cron_expr,
                                const std::string& tag,
                                std::string& error_out) {
    Console::verbose("Scheduling repeat entry tag='" + tag + "' cron='" + cron_expr + "'");
    return install_recurring(first_sleep_time, wake, cron_expr, "", tag, false, error_out);
}

bool Scheduler::schedule_date(const DateSpec& date,
                              const WakeConfig& wake,
                              std::string& error_out) {
    Console::verbose("Scheduling date entry tag='" + date.tag + "' cron='" + date.cron_expr + "'");
    return install_recurring(date.first_sleep_time, wake, date.cron_expr, date.guard, date.tag,
                             date.single_day, error_out);
}

} // namespace nap
