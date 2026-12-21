#include "dbus_suspend.hh"
#include "help.hh"
#include "logger.hh"
#include "rtc_wake.hh"
#include "suspend_sched.hh"
#include "time_util.hh"
#include "timezone_manager.hh"

#include <cctype>
#include <cstddef>
#include <ctime>
#include <iostream>
#include <string>
#include <vector>

namespace {

void print_err(const std::string& msg) {
    nap::Log::error(msg);
}

void print_scheduled_entry(const std::string& kind, const std::string& tag) {
    std::string list_err;
    const auto entries = nap::suspend_sched::list_entries(list_err);
    if (list_err.empty()) {
        for (const auto& entry : entries) {
            if (entry.tag == tag) {
                nap::Log::success("Scheduled " + kind + ": " +
                                  nap::suspend_sched::format_entry(entry));
                return;
            }
        }
    }
    nap::Log::success("Scheduled " + kind + ".");
}

struct RepeatSpec {
    std::string cron_expr;
    std::string tag;
    bool once = false;
};

struct DateSpec {
    std::time_t first_sleep_time = 0;
    std::string cron_expr;
    std::string tag;
    bool single_day = false;
};

std::string to_lower(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool is_value_option(const std::string& arg) {
    return arg == "-w" || arg == "--wake" ||
           arg == "--repeat" || arg == "--date";
}

bool is_help_flag(const std::string& arg) {
    return arg == "-h" || arg == "--help";
}

std::string resolve_help_topic(const std::vector<std::string>& args, std::size_t help_idx) {
    if (args.size() == 1) {
        return {};
    }

    for (std::size_t i = help_idx; i > 0; --i) {
        const std::string& tok = args[i - 1];
        if (tok == "-v" || tok == "--verbose" || is_help_flag(tok)) {
            continue;
        }
        if (is_value_option(tok) ||
            (!tok.empty() && tok[0] == '-') ||
            tok == "list" || tok == "-s" || tok == "--status" ||
            tok == "cancel" || tok == "-c" || tok == "--cancel") {
            return tok;
        }
        if (i >= 2 && is_value_option(args[i - 2])) {
            return args[i - 2];
        }
        return tok;
    }

    for (std::size_t i = help_idx + 1; i < args.size(); ++i) {
        const std::string& tok = args[i];
        if (tok == "-v" || tok == "--verbose" || is_help_flag(tok)) {
            continue;
        }
        return tok;
    }

    return {};
}

bool parse_date_ymd(const std::string& raw, int& year, int& month, int& day) {
    std::string s = raw;
    for (char& ch : s) {
        if (ch == '/') {
            ch = '-';
        }
    }

    const std::size_t p1 = s.find('-');
    if (p1 == std::string::npos) {
        return false;
    }
    const std::size_t p2 = s.find('-', p1 + 1);
    if (p2 == std::string::npos || s.find('-', p2 + 1) != std::string::npos) {
        return false;
    }

    try {
        year = std::stoi(s.substr(0, p1));
        month = std::stoi(s.substr(p1 + 1, p2 - p1 - 1));
        day = std::stoi(s.substr(p2 + 1));
    } catch (...) {
        return false;
    }

    if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31) {
        return false;
    }
    return true;
}

bool parse_repeat_expr(const std::string& expr_raw,
                       const nap::ParsedClockTime& clock,
                       std::time_t /*first_sleep*/,
                       const nap::TimezoneManager& /*tz_manager*/,
                       RepeatSpec& out,
                       std::string& error_out) {
    const std::string expr = to_lower(expr_raw);
    const std::string min_str = std::to_string(clock.minute);
    const std::string hour_str = std::to_string(clock.hour);

    if (expr == "daily" || expr == "everyday") {
        out.cron_expr = min_str + " " + hour_str + " * * *";
        out.tag = "daily";
        out.once = false;
        return true;
    }
    if (expr == "weekdays" || expr == "weekday") {
        out.cron_expr = min_str + " " + hour_str + " * * 1-5";
        out.tag = "weekdays";
        out.once = false;
        return true;
    }
    if (expr == "weekends" || expr == "weekend") {
        out.cron_expr = min_str + " " + hour_str + " * * 6,0";
        out.tag = "weekends";
        out.once = false;
        return true;
    }

    if (expr == "mon" || expr == "monday") {
        out.cron_expr = min_str + " " + hour_str + " * * 1";
        out.tag = "mon";
        return true;
    }
    if (expr == "tue" || expr == "tuesday") {
        out.cron_expr = min_str + " " + hour_str + " * * 2";
        out.tag = "tue";
        return true;
    }
    if (expr == "wed" || expr == "wednesday") {
        out.cron_expr = min_str + " " + hour_str + " * * 3";
        out.tag = "wed";
        return true;
    }
    if (expr == "thu" || expr == "thursday") {
        out.cron_expr = min_str + " " + hour_str + " * * 4";
        out.tag = "thu";
        return true;
    }
    if (expr == "fri" || expr == "friday") {
        out.cron_expr = min_str + " " + hour_str + " * * 5";
        out.tag = "fri";
        return true;
    }
    if (expr == "sat" || expr == "saturday") {
        out.cron_expr = min_str + " " + hour_str + " * * 6";
        out.tag = "sat";
        return true;
    }
    if (expr == "sun" || expr == "sunday") {
        out.cron_expr = min_str + " " + hour_str + " * * 0";
        out.tag = "sun";
        return true;
    }

    error_out = "invalid --repeat pattern: " + expr_raw;
    return false;
}

bool parse_date_expr(const std::string& expr_raw,
                     const nap::ParsedClockTime& clock,
                     const nap::TimezoneManager& tz_manager,
                     std::time_t now,
                     DateSpec& out,
                     std::string& error_out) {
    int y1 = 0, m1 = 0, d1 = 0;
    const std::size_t dots = expr_raw.find("..");
    const std::size_t to_pos = to_lower(expr_raw).find(" to ");

    if (dots == std::string::npos && to_pos == std::string::npos) {
        if (!parse_date_ymd(expr_raw, y1, m1, d1)) {
            error_out = "invalid --date format (use YYYY-MM-DD or YYYY/MM/DD): " + expr_raw;
            return false;
        }
        std::tm tm_target{};
        tm_target.tm_year = y1 - 1900;
        tm_target.tm_mon = m1 - 1;
        tm_target.tm_mday = d1;
        tm_target.tm_hour = clock.hour;
        tm_target.tm_min = clock.minute;
        tm_target.tm_sec = clock.second;
        tm_target.tm_isdst = -1;

        std::time_t sleep_epoch = 0;
        if (!tz_manager.resolve_user_local_time(tm_target, sleep_epoch) || sleep_epoch <= now) {
            error_out = "scheduled date/time is invalid or in the past: " + expr_raw;
            return false;
        }

        out.first_sleep_time = sleep_epoch;
        out.cron_expr = std::to_string(clock.minute) + " " +
                        std::to_string(clock.hour) + " " +
                        std::to_string(d1) + " " +
                        std::to_string(m1) + " *";
        out.tag = expr_raw;
        out.single_day = true;
        return true;
    }

    const std::string start_str = (dots != std::string::npos)
                                      ? expr_raw.substr(0, dots)
                                      : expr_raw.substr(0, to_pos);
    const std::string end_str = (dots != std::string::npos)
                                    ? expr_raw.substr(dots + 2)
                                    : expr_raw.substr(to_pos + 4);

    int y2 = 0, m2 = 0, d2 = 0;
    if (!parse_date_ymd(start_str, y1, m1, d1) || !parse_date_ymd(end_str, y2, m2, d2)) {
        error_out = "invalid --date range: " + expr_raw;
        return false;
    }

    std::tm tm_start{};
    tm_start.tm_year = y1 - 1900;
    tm_start.tm_mon = m1 - 1;
    tm_start.tm_mday = d1;
    tm_start.tm_hour = clock.hour;
    tm_start.tm_min = clock.minute;
    tm_start.tm_sec = clock.second;
    tm_start.tm_isdst = -1;

    std::time_t start_epoch = 0;
    if (!tz_manager.resolve_user_local_time(tm_start, start_epoch)) {
        error_out = "invalid start date in range: " + start_str;
        return false;
    }

    out.first_sleep_time = start_epoch;
    out.cron_expr = std::to_string(clock.minute) + " " +
                    std::to_string(clock.hour) + " " +
                    std::to_string(d1) + "-" + std::to_string(d2) + " " +
                    std::to_string(m1) + " *";
    out.tag = start_str + ".." + end_str;
    out.single_day = false;
    return true;
}

bool cancel_all_entries(std::string& error_out) {
    const auto entries = nap::suspend_sched::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }
    for (const auto& entry : entries) {
        if (!nap::suspend_sched::remove_block(entry.tag, error_out)) {
            return false;
        }
    }
    return true;
}

bool cancel_entry_arg(const std::string& target, std::string& error_out) {
    const auto entries = nap::suspend_sched::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }

    bool all_digits = !target.empty();
    for (unsigned char ch : target) {
        if (std::isdigit(ch) == 0) {
            all_digits = false;
            break;
        }
    }

    if (all_digits) {
        const std::size_t idx = static_cast<std::size_t>(std::stoull(target));
        if (idx >= 1 && idx <= entries.size()) {
            return nap::suspend_sched::remove_entry_by_index(idx, error_out);
        }
    }

    return nap::suspend_sched::remove_block(target, error_out);
}

bool prompt_confirm_cancel(const nap::suspend_sched::ScheduledEntry& entry,
                           std::time_t next_time) {
    std::cout << "Cancel closest scheduled job: "
              << nap::suspend_sched::format_entry(entry);
    if (next_time > 0) {
        std::tm tm_next{};
        ::localtime_r(&next_time, &tm_next);
        char buf[64];
        if (std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm_next) > 0) {
            std::cout << " (next: " << buf << ")";
        }
    }
    std::cout << "? [y/N]: " << std::flush;

    std::string reply;
    if (!std::getline(std::cin, reply)) {
        return false;
    }
    const std::string lower = to_lower(reply);
    return lower == "y" || lower == "yes";
}

bool prompt_confirm_cancel_all(std::size_t count) {
    std::cout << "Cancel all " << count << " scheduled job(s)? [y/N]: " << std::flush;

    std::string reply;
    if (!std::getline(std::cin, reply)) {
        return false;
    }
    const std::string lower = to_lower(reply);
    return lower == "y" || lower == "yes";
}

bool has_yes_flag(const std::vector<std::string>& args, std::size_t start_idx) {
    for (std::size_t i = start_idx; i < args.size(); ++i) {
        if (args[i] == "-y") {
            return true;
        }
    }
    return false;
}

bool cancel_next_entry(std::string& removed_tag_out, std::string& error_out) {
    const auto entries = nap::suspend_sched::list_entries(error_out);
    if (!error_out.empty()) {
        return false;
    }
    if (entries.empty()) {
        error_out = "no scheduled nap jobs to cancel.";
        return false;
    }

    const std::time_t now = std::time(nullptr);
    bool found = false;
    std::time_t best_time = 0;
    std::size_t best_idx = 0;

    for (std::size_t i = 0; i < entries.size(); ++i) {
        std::time_t next_t = 0;
        if (!nap::suspend_sched::next_trigger_time(entries[i].line, now, next_t)) {
            continue;
        }
        if (!found || next_t < best_time) {
            found = true;
            best_time = next_t;
            best_idx = i;
        }
    }

    const auto& target = entries[best_idx];
    if (!prompt_confirm_cancel(target, found ? best_time : 0)) {
        nap::Log::warning("Cancelled.");
        removed_tag_out.clear();
        return true;
    }

    if (!nap::suspend_sched::remove_block(target.tag, error_out)) {
        return false;
    }

    removed_tag_out = target.tag;
    return true;
}

} // namespace

int main(int argc, char* argv[]) {
    using Sched = nap::suspend_sched;

    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(argc > 1 ? argc - 1 : 0));
    for (int i = 1; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }

    if (args.empty()) {
        nap::Help::show_full();
        return 0;
    }

    std::vector<std::string> filtered;
    filtered.reserve(args.size());
    for (const auto& arg : args) {
        if (arg == "-v" || arg == "--verbose") {
            nap::Log::set_verbose(true);
        } else {
            filtered.push_back(arg);
        }
    }
    args.swap(filtered);

    if (args.empty()) {
        nap::Help::show_full();
        return 0;
    }

    for (std::size_t i = 0; i < args.size(); ++i) {
        if (is_help_flag(args[i])) {
            const std::string topic = resolve_help_topic(args, i);
            if (topic.empty()) {
                nap::Help::show_full();
            } else {
                nap::Help::show(topic);
            }
            return 0;
        }
    }

    const std::string& cmd = args[0];

    if (cmd == "list" || cmd == "-s" || cmd == "--status") {
        std::string err;
        const auto entries = Sched::list_entries(err);
        if (!err.empty()) {
            print_err(err);
            return 1;
        }
        if (entries.empty()) {
            nap::Log::info("No scheduled nap jobs.");
            return 0;
        }
        for (std::size_t i = 0; i < entries.size(); ++i) {
            nap::Log::info(std::to_string(i + 1) + ". " +
                           Sched::format_entry(entries[i]));
        }
        return 0;
    }

    if (cmd == "cancel" || cmd == "-c" || cmd == "--cancel") {
        std::string err;
        if (args.size() < 2) {
            std::string removed_tag;
            if (!cancel_next_entry(removed_tag, err)) {
                print_err(err);
                return 1;
            }
            if (!removed_tag.empty()) {
                nap::Log::success("Cancelled next scheduled job.");
            }
            return 0;
        }
        if (args[1] == "all") {
            const bool skip_confirm = has_yes_flag(args, 2);
            for (std::size_t i = 2; i < args.size(); ++i) {
                if (args[i] != "-y") {
                    print_err("unknown option: " + args[i]);
                    return 1;
                }
            }

            const auto entries = Sched::list_entries(err);
            if (!err.empty()) {
                print_err(err);
                return 1;
            }
            if (entries.empty()) {
                print_err("no scheduled nap jobs to cancel.");
                return 1;
            }
            if (!skip_confirm && !prompt_confirm_cancel_all(entries.size())) {
                nap::Log::warning("Cancelled.");
                return 0;
            }
            if (!cancel_all_entries(err)) {
                print_err(err);
                return 1;
            }
            nap::Log::success("Cancelled all scheduled nap jobs.");
            return 0;
        }
        if (!cancel_entry_arg(args[1], err)) {
            print_err(err);
            return 1;
        }
        nap::Log::success("Cancelled job " + args[1] + ".");
        return 0;
    }

    if (!cmd.empty() && cmd[0] == '-') {
        print_err("unknown option: " + cmd);
        return 1;
    }

    const std::string time_arg = cmd;
    bool has_wake = false;
    std::string wake_spec;
    bool has_repeat = false;
    std::string repeat_arg;
    bool has_date = false;
    std::string date_arg;

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& opt = args[i];
        if (opt == "-w" || opt == "--wake") {
            if (i + 1 >= args.size()) {
                print_err(opt + " requires a wake time argument.");
                return 1;
            }
            has_wake = true;
            wake_spec = args[++i];
        } else if (opt == "--repeat") {
            if (i + 1 >= args.size()) {
                print_err("--repeat requires a pattern argument.");
                return 1;
            }
            has_repeat = true;
            repeat_arg = args[++i];
        } else if (opt == "--date") {
            if (i + 1 >= args.size()) {
                print_err("--date requires a date or range argument.");
                return 1;
            }
            has_date = true;
            date_arg = args[++i];
        } else {
            print_err("unknown option: " + opt);
            return 1;
        }
    }

    if (has_repeat && has_date) {
        print_err("--repeat and --date cannot be used together.");
        return 1;
    }

    const std::time_t now = std::time(nullptr);
    const nap::TimezoneManager tz_manager;
    nap::WakeConfig wake{};
    wake.enabled = has_wake;
    wake.wake_spec = wake_spec;
    std::string err;

    if (time_arg == "now") {
        if (has_repeat || has_date) {
            print_err("'now' cannot be used with --repeat or --date.");
            return 1;
        }

        if (has_wake) {
            if (!nap::TimeUtil::resolve_next_wake_time(wake_spec, now, wake.wake_time, tz_manager)) {
                print_err("invalid wake time (must be at least 60s after suspend): " + wake_spec);
                return 1;
            }
            if (!nap::RtcWake::set_alarm(wake.wake_time, err)) {
                print_err(err);
                return 1;
            }
        }

        if (!nap::DbusSuspend::suspend(err)) {
            print_err(err);
            return 1;
        }
        return 0;
    }

    if (has_repeat) {
        if (nap::TimeUtil::is_relative_duration(time_arg)) {
            print_err("relative timers cannot be used with --repeat (use HH:MM or HH:MM:SS).");
            return 1;
        }

        nap::ParsedClockTime clock{};
        std::time_t first_sleep = now;

        if (!nap::TimeUtil::parse_clock_time(time_arg, clock) ||
            !nap::TimeUtil::parse_clock_time_epoch(time_arg, now, first_sleep, tz_manager)) {
            print_err("invalid time for --repeat (use HH:MM or HH:MM:SS): " + time_arg);
            return 1;
        }

        if (has_wake && !nap::TimeUtil::resolve_next_wake_time(wake_spec, first_sleep, wake.wake_time, tz_manager)) {
            print_err("invalid wake time (must be at least 60s after suspend): " + wake_spec);
            return 1;
        }

        RepeatSpec rep{};
        if (!parse_repeat_expr(repeat_arg, clock, first_sleep, tz_manager, rep, err)) {
            print_err(err);
            return 1;
        }

        if (!Sched::schedule_repeat(first_sleep, wake, rep.cron_expr, rep.tag, rep.once, err)) {
            print_err(err);
            return 1;
        }
        print_scheduled_entry("recurring", rep.tag);
        return 0;
    }

    if (has_date) {
        if (nap::TimeUtil::is_relative_duration(time_arg)) {
            print_err("relative timers cannot be used with --date (use HH:MM or HH:MM:SS).");
            return 1;
        }

        nap::ParsedClockTime clock{};
        if (!nap::TimeUtil::parse_clock_time(time_arg, clock)) {
            print_err("invalid time for --date (use HH:MM or HH:MM:SS): " + time_arg);
            return 1;
        }

        DateSpec ds{};
        if (!parse_date_expr(date_arg, clock, tz_manager, now, ds, err)) {
            print_err(err);
            return 1;
        }

        if (has_wake && !nap::TimeUtil::resolve_next_wake_time(wake_spec, ds.first_sleep_time, wake.wake_time, tz_manager)) {
            print_err("invalid wake time (must be at least 60s after suspend): " + wake_spec);
            return 1;
        }

        if (!Sched::schedule_date(ds.first_sleep_time, wake, ds.cron_expr, ds.tag, ds.single_day, err)) {
            print_err(err);
            return 1;
        }
        print_scheduled_entry("date", ds.tag);
        return 0;
    }

    std::time_t sleep_time = 0;
    if (nap::TimeUtil::is_relative_duration(time_arg)) {
        long long delay_seconds = 0;
        if (!nap::TimeUtil::parse_duration_seconds(time_arg, delay_seconds) || delay_seconds <= 0) {
            print_err("invalid relative duration: " + time_arg);
            return 1;
        }
        sleep_time = now + static_cast<std::time_t>(delay_seconds);
    } else if (!nap::TimeUtil::parse_clock_time_epoch(time_arg, now, sleep_time, tz_manager)) {
        print_err("invalid time argument (use 'now', +duration, or HH:MM[:SS]): " + time_arg);
        return 1;
    }

    if (has_wake && !nap::TimeUtil::resolve_next_wake_time(wake_spec, sleep_time, wake.wake_time, tz_manager)) {
        print_err("invalid wake time (must be at least 60s after suspend): " + wake_spec);
        return 1;
    }

    const std::string once_tag = "once-" + std::to_string(sleep_time);
    if (!Sched::schedule_at(sleep_time, wake, once_tag, err)) {
        print_err(err);
        return 1;
    }
    print_scheduled_entry("one-shot", once_tag);
    return 0;
}
