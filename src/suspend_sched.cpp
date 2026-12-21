#include "suspend_sched.hh"

#include "dbus_suspend.hh"
#include "logger.hh"
#include "rtc_wake.hh"
#include "time_util.hh"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace nap {

namespace {

constexpr const char* kBeginPrefix = "# BEGIN NAP ";
constexpr const char* kEndPrefix = "# END NAP ";

std::string trim_copy(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])) != 0) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])) != 0) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string shell_quote(const std::string& s) {
    std::string out = "'";
    for (char c : s) {
        if (c == '\'') {
            out += "'\\''";
        } else {
            out += c;
        }
    }
    out += "'";
    return out;
}

std::string run_command_capture(const std::string& cmd, int& exit_code) {
    exit_code = -1;
    FILE* pipe = ::popen(cmd.c_str(), "r");
    if (pipe == nullptr) {
        return {};
    }

    std::string output;
    char buf[4096];
    while (std::fgets(buf, sizeof(buf), pipe) != nullptr) {
        output.append(buf);
    }

    const int status = ::pclose(pipe);
    if (status != -1 && WIFEXITED(status)) {
        exit_code = WEXITSTATUS(status);
    }
    return output;
}

bool read_crontab(std::string& content_out, std::string& error_out) {
    error_out.clear();
    Log::verbose("Reading current user crontab (crontab -l)...");
    int code = 0;
    const std::string out = run_command_capture("crontab -l 2>/dev/null", code);
    if (code == 0) {
        content_out = out;
        return true;
    }
    if (code == 1 && out.empty()) {
        content_out.clear();
        return true;
    }
    error_out = "failed to read crontab.";
    return false;
}

bool backup_crontab(const std::string& content, std::string& error_out) {
    error_out.clear();
    if (!Log::is_verbose()) {
        return true;
    }

    const std::string backup_path = "/tmp/nap-crontab.bak";
    Log::verbose("Backing up crontab to " + backup_path + "...");
    std::ofstream out(backup_path, std::ios::trunc);
    if (!out.is_open()) {
        error_out = "failed to backup crontab.";
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    out.flush();
    if (!out.good()) {
        error_out = "failed to backup crontab.";
        return false;
    }
    return true;
}

bool write_crontab(const std::string& content, std::string& error_out) {
    error_out.clear();
    if (!backup_crontab(content, error_out)) {
        return false;
    }
    Log::verbose("Writing updated crontab (" + std::to_string(content.size()) + " bytes)...");
    const char* cmd = Log::is_verbose() ? "crontab -" : "crontab - >/dev/null 2>&1";
    FILE* pipe = ::popen(cmd, "w");
    if (pipe == nullptr) {
        error_out = "failed to open crontab for writing.";
        return false;
    }

    const std::size_t written = std::fwrite(content.data(), 1, content.size(), pipe);
    const int status = ::pclose(pipe);
    if (written != content.size() || status == -1 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        error_out = "failed to update crontab.";
        return false;
    }
    return true;
}

std::string strip_block_from_content(const std::string& content, const std::string& tag) {
    const std::string begin_marker = std::string(kBeginPrefix) + tag;
    const std::string end_marker = std::string(kEndPrefix) + tag;

    std::istringstream iss(content);
    std::ostringstream out;
    std::string line;
    bool skipping = false;

    while (std::getline(iss, line)) {
        const std::string trimmed = trim_copy(line);
        if (!skipping && trimmed == begin_marker) {
            skipping = true;
            continue;
        }
        if (skipping && trimmed == end_marker) {
            skipping = false;
            continue;
        }
        if (!skipping) {
            out << line << '\n';
        }
    }
    return out.str();
}

std::string format_ymd_slash(const std::string& ymd) {
    if (ymd.size() != 8) {
        return ymd;
    }
    return ymd.substr(0, 4) + "/" + ymd.substr(4, 2) + "/" + ymd.substr(6, 2);
}

std::string format_weekdays_human(const std::string& dow_field) {
    static constexpr const char* kNames[7] = {
        "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"
    };
    if (dow_field == "*") {
        return "every day";
    }

    std::vector<std::string> names;
    std::stringstream ss(dow_field);
    std::string part;
    while (std::getline(ss, part, ',')) {
        const std::string token = trim_copy(part);
        if (token.empty()) {
            continue;
        }
        char* end_ptr = nullptr;
        errno = 0;
        const unsigned long raw = std::strtoul(token.c_str(), &end_ptr, 10);
        if (errno != 0 || end_ptr == token.c_str() || *end_ptr != '\0') {
            continue;
        }
        int d = static_cast<int>(raw);
        if (d == 7) {
            d = 0;
        }
        if (d >= 0 && d <= 6) {
            names.emplace_back(kNames[d]);
        }
    }

    if (names.size() == 7) {
        return "every day";
    }
    if (names.empty()) {
        return dow_field;
    }

    std::ostringstream oss;
    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i > 0) {
            oss << ", ";
        }
        oss << names[i];
    }
    return oss.str();
}

std::string extract_wake_arg(const std::string& line) {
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
        if (close == std::string::npos) {
            return {};
        }
        return line.substr(pos + 1, close - (pos + 1));
    }
    const std::size_t end = line.find_first_of(" \t", pos);
    return line.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
}

void extract_year_guard(const std::string& line,
                        int& exact_year,
                        int& min_ymd,
                        int& max_ymd) {
    exact_year = -1;
    min_ymd = -1;
    max_ymd = -1;

    const std::string eq_token = "\" = \"";
    const std::size_t eq_pos = line.find(eq_token);
    if (eq_pos != std::string::npos) {
        const std::size_t start = eq_pos + eq_token.size();
        if (start + 4 <= line.size() && line[start + 4] == '"') {
            exact_year = std::atoi(line.substr(start, 4).c_str());
        }
    }

    const std::string ge_token = "-ge ";
    const std::string le_token = "-le ";
    const std::size_t ge_pos = line.find(ge_token);
    const std::size_t le_pos = line.find(le_token);
    if (ge_pos != std::string::npos && le_pos != std::string::npos) {
        const std::size_t ge_start = ge_pos + ge_token.size();
        const std::size_t le_start = le_pos + le_token.size();
        if (ge_start + 8 <= line.size() && le_start + 8 <= line.size()) {
            min_ymd = std::atoi(line.substr(ge_start, 8).c_str());
            max_ymd = std::atoi(line.substr(le_start, 8).c_str());
        }
    }
}

bool within_window(std::time_t a, std::time_t b, long window_seconds) {
    if (a == 0 || b == 0) {
        return false;
    }
    return std::abs(std::difftime(a, b)) <= static_cast<double>(window_seconds);
}

bool matches_dow(int tm_wday, const std::string& dow_field) {
    if (dow_field == "*") {
        return true;
    }
    std::stringstream ss(dow_field);
    std::string part;
    while (std::getline(ss, part, ',')) {
        const std::string token = trim_copy(part);
        char* end_ptr = nullptr;
        errno = 0;
        const unsigned long val = std::strtoul(token.c_str(), &end_ptr, 10);
        if (errno == 0 && end_ptr != token.c_str() && *end_ptr == '\0') {
            int d = static_cast<int>(val);
            if (d == 7) {
                d = 0;
            }
            if (d == tm_wday) {
                return true;
            }
        }
    }
    return false;
}

std::string build_payload_command(const WakeConfig& wake,
                                  const std::string& remove_tag,
                                  int extra_sleep_sec) {
    const std::string bin = shell_quote(suspend_sched::binary_path());
    std::ostringstream cmd;

    if (extra_sleep_sec > 0) {
        cmd << "sleep " << extra_sleep_sec << " && ";
    }

    cmd << bin << " now";
    if (wake.enabled && !wake.wake_spec.empty()) {
        cmd << " --wake " << shell_quote(wake.wake_spec);
    }
    if (!remove_tag.empty()) {
        cmd << " && " << bin << " --cron-remove " << shell_quote(remove_tag);
    }
    return cmd.str();
}

std::string build_dated_cron_line(std::time_t sleep_time,
                                  const WakeConfig& wake,
                                  const std::string& tag,
                                  bool self_remove) {
    std::tm tm_sleep{};
    ::localtime_r(&sleep_time, &tm_sleep);

    std::ostringstream line;
    line << tm_sleep.tm_min << ' '
         << tm_sleep.tm_hour << ' '
         << tm_sleep.tm_mday << ' '
         << (tm_sleep.tm_mon + 1) << " * "
         << "[ \"$(date +\\%Y)\" = \"" << (tm_sleep.tm_year + 1900) << "\" ] && "
         << build_payload_command(wake, self_remove ? tag : "", tm_sleep.tm_sec);
    return line.str();
}

bool check_conflicts(std::time_t sleep_time,
                     const WakeConfig& wake,
                     std::string& error_out) {
    error_out.clear();
    const std::time_t now = std::time(nullptr);
    const std::time_t wake_t = wake.enabled ? wake.wake_time : 0;
    Log::verbose("Checking schedule conflicts within 60 seconds (sleep=" +
                 std::to_string(static_cast<long long>(sleep_time)) +
                 ", wake=" + std::to_string(static_cast<long long>(wake_t)) + ")...");
    suspend_sched::find_conflicts(sleep_time, wake_t, now, 60, error_out);
    return error_out.empty();
}

} // namespace

std::string suspend_sched::binary_path() {
    char buf[4096];
    const ssize_t len = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (len > 0) {
        buf[len] = '\0';
        return std::string(buf);
    }
    return "/usr/local/bin/nap";
}

std::vector<suspend_sched::ScheduledEntry> suspend_sched::list_entries(std::string& error_out) {
    error_out.clear();
    std::vector<ScheduledEntry> entries;

    std::string content;
    if (!read_crontab(content, error_out)) {
        return entries;
    }

    std::istringstream iss(content);
    std::string line;
    std::string active_tag;
    const std::string begin_prefix(kBeginPrefix);
    const std::string end_prefix(kEndPrefix);

    while (std::getline(iss, line)) {
        const std::string trimmed = trim_copy(line);
        if (trimmed.rfind(begin_prefix, 0) == 0) {
            active_tag = trim_copy(trimmed.substr(begin_prefix.size()));
            continue;
        }
        if (trimmed.rfind(end_prefix, 0) == 0) {
            active_tag.clear();
            continue;
        }
        if (!active_tag.empty() && !trimmed.empty()) {
            entries.push_back(ScheduledEntry{active_tag, trimmed});
        }
    }

    Log::verbose("Found " + std::to_string(entries.size()) + " nap-managed crontab entries.");
    return entries;
}

bool suspend_sched::install_block(const std::string& tag,
                                  const std::string& line,
                                  std::string& error_out) {
    Log::verbose("Installing crontab block tag='" + tag + "' line='" + line + "'");
    std::string content;
    if (!read_crontab(content, error_out)) {
        return false;
    }

    const std::string cleaned = strip_block_from_content(content, tag);

    std::ostringstream oss;
    oss << cleaned;
    if (!cleaned.empty() && cleaned.back() != '\n') {
        oss << '\n';
    }
    oss << kBeginPrefix << tag << '\n'
        << line << '\n'
        << kEndPrefix << tag << '\n';

    return write_crontab(oss.str(), error_out);
}

bool suspend_sched::remove_block(const std::string& tag, std::string& error_out) {
    Log::verbose("Removing crontab block tag='" + tag + "'");
    std::string content;
    if (!read_crontab(content, error_out)) {
        return false;
    }
    return write_crontab(strip_block_from_content(content, tag), error_out);
}

bool suspend_sched::remove_entry_by_index(std::size_t one_based_index, std::string& error_out) {
    Log::verbose("Removing timer by index #" + std::to_string(one_based_index));
    const auto entries = list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }
    if (one_based_index == 0 || one_based_index > entries.size()) {
        error_out = "timer index out of range.";
        return false;
    }
    return remove_block(entries[one_based_index - 1].tag, error_out);
}

bool suspend_sched::next_trigger_time(const std::string& line,
                                      std::time_t now,
                                      std::time_t& next_out) {
    std::istringstream iss(line);
    std::string min_s, hour_s, dom_s, mon_s, dow_s;
    if (!(iss >> min_s >> hour_s >> dom_s >> mon_s >> dow_s)) {
        return false;
    }

    const int target_min = (min_s == "*") ? -1 : std::atoi(min_s.c_str());
    const int target_hour = (hour_s == "*") ? -1 : std::atoi(hour_s.c_str());
    const int target_dom = (dom_s == "*") ? -1 : std::atoi(dom_s.c_str());
    const int target_mon = (mon_s == "*") ? -1 : std::atoi(mon_s.c_str());
    const int sleep_sec = TimeUtil::extract_sleep_offset_seconds(line);

    int exact_year = -1;
    int min_ymd = -1;
    int max_ymd = -1;
    extract_year_guard(line, exact_year, min_ymd, max_ymd);

    std::time_t cursor = (now / 60) * 60;
    for (int step = 0; step < 366 * 24 * 60; ++step) {
        std::tm tm_cur{};
        ::localtime_r(&cursor, &tm_cur);

        const int year = tm_cur.tm_year + 1900;
        const int mon = tm_cur.tm_mon + 1;
        const int dom = tm_cur.tm_mday;
        const int ymd = year * 10000 + mon * 100 + dom;

        const bool min_ok = (target_min == -1 || tm_cur.tm_min == target_min);
        const bool hour_ok = (target_hour == -1 || tm_cur.tm_hour == target_hour);
        const bool dom_ok = (target_dom == -1 || dom == target_dom);
        const bool mon_ok = (target_mon == -1 || mon == target_mon);
        const bool dow_ok = matches_dow(tm_cur.tm_wday, dow_s);
        const bool year_ok = (exact_year == -1 || year == exact_year);
        const bool range_ok = (min_ymd == -1 || max_ymd == -1 || (ymd >= min_ymd && ymd <= max_ymd));

        if (min_ok && hour_ok && dom_ok && mon_ok && dow_ok && year_ok && range_ok) {
            const std::time_t candidate = cursor + static_cast<std::time_t>(sleep_sec);
            if (candidate >= now) {
                next_out = candidate;
                return true;
            }
        }
        cursor += 60;
    }

    return false;
}

std::vector<suspend_sched::ConflictEntry> suspend_sched::find_conflicts(
    std::time_t target_sleep_time,
    std::time_t target_wake_time,
    std::time_t now,
    long window_seconds,
    std::string& error_out) {
    error_out.clear();
    std::vector<ConflictEntry> conflicts;

    const auto entries = list_entries(error_out);
    if (!error_out.empty()) {
        return conflicts;
    }

    for (std::size_t i = 0; i < entries.size(); ++i) {
        std::time_t entry_sleep = 0;
        if (!next_trigger_time(entries[i].line, now, entry_sleep)) {
            continue;
        }

        const bool sleep_conflict =
            (target_sleep_time != 0) && within_window(entry_sleep, target_sleep_time, window_seconds);

        bool wake_conflict = false;
        if (target_wake_time != 0) {
            const std::string wake_spec = extract_wake_arg(entries[i].line);
            std::time_t entry_wake = 0;
            if (!wake_spec.empty() &&
                TimeUtil::resolve_next_wake_time(wake_spec, entry_sleep, entry_wake)) {
                wake_conflict = within_window(entry_wake, target_wake_time, window_seconds);
            }
        }

        if (!sleep_conflict && !wake_conflict) {
            continue;
        }

        ConflictReason reason = ConflictReason::Sleep;
        if (sleep_conflict && wake_conflict) {
            reason = ConflictReason::Both;
        } else if (wake_conflict) {
            reason = ConflictReason::Wake;
        }

        conflicts.push_back(ConflictEntry{i + 1, entries[i], reason});
    }

    if (!conflicts.empty()) {
        std::ostringstream oss;
        oss << "schedule conflicts with an existing timer within "
            << window_seconds << " seconds:";
        for (const auto& c : conflicts) {
            const char* kind = (c.reason == ConflictReason::Wake)   ? "wake"
                             : (c.reason == ConflictReason::Both) ? "sleep & wake"
                                                                  : "sleep";
            oss << "\n  " << c.id << ". " << kind << ": " << format_entry(c.entry);
        }
        error_out = oss.str();
    }

    return conflicts;
}

std::string suspend_sched::format_entry(const ScheduledEntry& entry) {
    std::istringstream iss(entry.line);
    std::string min_s, hour_s, dom_s, mon_s, dow_s;
    if (!(iss >> min_s >> hour_s >> dom_s >> mon_s >> dow_s)) {
        return entry.line;
    }

    const int hour = std::atoi(hour_s.c_str());
    const int minute = std::atoi(min_s.c_str());
    const int sleep_sec = TimeUtil::extract_sleep_offset_seconds(entry.line);
    const std::string wake_time = extract_wake_arg(entry.line);

    int exact_year = -1;
    int min_ymd = -1;
    int max_ymd = -1;
    extract_year_guard(entry.line, exact_year, min_ymd, max_ymd);

    std::ostringstream desc;
    desc << "the system will sleep at "
         << (sleep_sec > 0 ? TimeUtil::format_hms(hour, minute, sleep_sec)
                           : TimeUtil::format_hhmm(hour, minute));
    if (!wake_time.empty()) {
        desc << " and wake at " << wake_time;
    }

    if (exact_year != -1 && dom_s != "*" && mon_s != "*") {
        char date_buf[32];
        std::snprintf(date_buf, sizeof(date_buf), "%04d/%02d/%02d",
                      exact_year, std::atoi(mon_s.c_str()), std::atoi(dom_s.c_str()));
        desc << " on " << date_buf;
    } else if (min_ymd != -1 && max_ymd != -1) {
        desc << " from " << format_ymd_slash(std::to_string(min_ymd))
             << " to " << format_ymd_slash(std::to_string(max_ymd));
    } else if (dow_s != "*") {
        desc << " on " << format_weekdays_human(dow_s);
    } else {
        desc << " daily";
    }

    if (entry.tag == "repeat-once" || entry.tag == "date-once" ||
        entry.tag.rfind("once-", 0) == 0 || entry.tag.rfind("after-", 0) == 0) {
        desc << " once";
    }

    return desc.str();
}

bool suspend_sched::schedule_at(std::time_t sleep_time,
                                const WakeConfig& wake,
                                const std::string& tag_override,
                                std::string& error_out) {
    Log::verbose("Scheduling one-shot suspend at epoch " +
                 std::to_string(static_cast<long long>(sleep_time)));
    if (!check_conflicts(sleep_time, wake, error_out)) {
        return false;
    }

    const std::time_t now = std::time(nullptr);
    const std::string tag = tag_override.empty()
                                ? ("once-" + std::to_string(sleep_time))
                                : tag_override;

    if (sleep_time <= now) {
        Log::verbose("Target time is now or in the past; executing immediately.");
        return run_now(wake, error_out);
    }

    const std::string line = build_dated_cron_line(sleep_time, wake, tag, true);
    return install_block(tag, line, error_out);
}

bool suspend_sched::schedule_after(std::chrono::seconds delay,
                                   const WakeConfig& wake,
                                   std::string& error_out) {
    const std::time_t now = std::time(nullptr);
    const std::time_t target = now + static_cast<std::time_t>(delay.count());
    Log::verbose("Scheduling relative suspend after " + std::to_string(delay.count()) + "s");
    return schedule_at(target, wake, "after-" + std::to_string(target), error_out);
}

bool suspend_sched::schedule_wake_only(std::time_t wake_time,
                                       const std::string& wake_spec,
                                       std::string& error_out) {
    error_out.clear();
    Log::verbose("Scheduling wake-only alarm for epoch " +
                 std::to_string(static_cast<long long>(wake_time)));
    const std::time_t now = std::time(nullptr);
    find_conflicts(0, wake_time, now, 60, error_out);
    if (!error_out.empty()) {
        return false;
    }

    std::tm tm_wake{};
    ::localtime_r(&wake_time, &tm_wake);

    const std::string tag = "wake-" + std::to_string(wake_time);
    const std::string bin = shell_quote(binary_path());

    std::ostringstream line;
    line << tm_wake.tm_min << ' '
         << tm_wake.tm_hour << ' '
         << tm_wake.tm_mday << ' '
         << (tm_wake.tm_mon + 1) << " * "
         << "[ \"$(date +\\%Y)\" = \"" << (tm_wake.tm_year + 1900) << "\" ] && ";
    if (tm_wake.tm_sec > 0) {
        line << "sleep " << tm_wake.tm_sec << " && ";
    }
    line << bin << " rtc-set " << wake_time;
    if (!wake_spec.empty()) {
        line << " " << shell_quote(wake_spec);
    }
    line << " && " << bin << " --cron-remove " << shell_quote(tag);

    return install_block(tag, line.str(), error_out);
}

bool suspend_sched::schedule_repeat(std::time_t first_sleep_time,
                                    const WakeConfig& wake,
                                    const std::string& cron_expr,
                                    const std::string& tag,
                                    bool once,
                                    std::string& error_out) {
    Log::verbose("Scheduling repeat entry tag='" + tag + "' cron='" + cron_expr + "'");
    if (!check_conflicts(first_sleep_time, wake, error_out)) {
        return false;
    }

    const std::string line =
        cron_expr + " " + build_payload_command(wake, once ? tag : "", 0);
    return install_block(tag, line, error_out);
}

bool suspend_sched::schedule_date(std::time_t first_sleep_time,
                                  const WakeConfig& wake,
                                  const std::string& cron_expr,
                                  const std::string& tag,
                                  bool single_day,
                                  std::string& error_out) {
    Log::verbose("Scheduling date entry tag='" + tag + "' cron='" + cron_expr + "'");
    if (!check_conflicts(first_sleep_time, wake, error_out)) {
        return false;
    }

    const std::string line =
        cron_expr + " " + build_payload_command(wake, single_day ? tag : "", 0);
    return install_block(tag, line, error_out);
}

bool suspend_sched::run_now(const WakeConfig& wake, std::string& error_out) {
    error_out.clear();
    Log::verbose("Executing immediate suspend (wake_enabled=" +
                 std::string(wake.enabled ? "true" : "false") + ")...");
    if (wake.enabled && wake.wake_time > 0) {
        if (!RtcWake::set_alarm(wake.wake_time, error_out)) {
            return false;
        }
    }
    return DbusSuspend::suspend(error_out);
}

bool suspend_sched::set_rtc_wake(std::time_t wake_time, std::string& error_out) {
    error_out.clear();
    Log::verbose("Setting RTC wake via suspend_sched.");
    return RtcWake::set_alarm(wake_time, error_out);
}

} // namespace nap
