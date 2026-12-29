#include "commands.hh"

#include "console.hh"
#include "scheduler.hh"
#include "utils.hh"
#include "wake_guard.hh"

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <iostream>
#include <optional>
#include <string>
#include <unistd.h>
#include <vector>

namespace nap {

namespace {

constexpr long kMaxLateSeconds = 60;

struct ScheduleOptions {
    std::string time;
    std::optional<std::string> wake;
    std::optional<std::string> repeat;
    std::optional<std::string> date;
};

int fail(const std::string& message) {
    Console::error(message);
    return 1;
}

bool parse_options(const std::vector<std::string>& args,
                   ScheduleOptions& out,
                   std::string& error_out) {
    out.time = args[0];

    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string& raw_option = args[i];
        std::string option = raw_option;
        std::optional<std::string> inline_value;

        if (raw_option.rfind("--", 0) == 0) {
            const std::size_t eq = raw_option.find('=');
            if (eq != std::string::npos) {
                option = raw_option.substr(0, eq);
                inline_value = raw_option.substr(eq + 1);
            }
        }

        std::optional<std::string>* value = nullptr;
        std::string missing_value_error;

        if (option == "-w" || option == "--wake") {
            value = &out.wake;
            missing_value_error = option + " requires a wake time argument.";
        } else if (option == "--repeat") {
            value = &out.repeat;
            missing_value_error = "--repeat requires a pattern argument.";
        } else if (option == "--date") {
            value = &out.date;
            missing_value_error = "--date requires a date or range argument.";
        } else {
            error_out = "unknown option: " + raw_option;
            return false;
        }

        if (inline_value) {
            *value = *inline_value;
        } else {
            if (i + 1 >= args.size()) {
                error_out = missing_value_error;
                return false;
            }
            *value = args[++i];
        }

        while (value == &out.repeat && i + 1 < args.size() && !(*value)->empty() &&
               (*value)->back() == ',' && !args[i + 1].empty() && args[i + 1][0] != '-') {
            **value += args[++i];
        }
    }

    if (out.repeat && out.date) {
        error_out = "--repeat and --date cannot be used together.";
        return false;
    }
    return true;
}

bool resolve_wake(const std::optional<std::string>& wake_spec,
                  std::time_t sleep_time,
                  WakeConfig& out,
                  std::string& error_out) {
    if (!wake_spec) {
        return true;
    }
    out.enabled = true;
    out.wake_spec = *wake_spec;
    if (!Utils::resolve_next_wake_time(*wake_spec, sleep_time, out.wake_time)) {
        error_out = "invalid wake time (must be at least 60s after suspend): " + *wake_spec;
        return false;
    }
    return true;
}

// A missing watcher must not stop the schedule, so failure is only a warning.
void start_watcher() {
    std::string error;
    if (!WakeGuard::ensure_running(error)) {
        Console::warning("Warning: the wake alarm watcher is not running: " + error);
    }
}

void report_scheduled(const std::string& kind, const std::string& tag) {
    std::string error;
    const auto entries = Scheduler::list_entries(error);
    if (error.empty() && !entries.empty()) {
        for (const auto& entry : entries) {
            if (entry.tag == tag) {
                Console::success("Scheduled " + kind + ": " + Scheduler::describe(entry) + ".");
                return;
            }
        }
        Console::success("Scheduled " + kind + ": " + Scheduler::describe(entries.back()) + ".");
        return;
    }
    Console::success("Scheduled " + kind + ".");
}

int suspend_immediately(const ScheduleOptions& options, std::time_t now) {
    if (options.repeat || options.date) {
        return fail("'now' cannot be used with --repeat or --date.");
    }

    WakeConfig wake;
    std::string error;
    if (!resolve_wake(options.wake, now, wake, error) ||
        !Scheduler::check_immediate_conflicts(now, wake, error)) {
        return fail(error);
    }
    // Before suspending, so that the watcher sees this sleep and resume.
    if (wake.enabled) {
        start_watcher();
    }
    if ((wake.enabled
             ? !Scheduler::set_wake_alarm(wake.wake_time, Scheduler::kManualWakeOwner, error)
             : !Scheduler::ensure_pending_wake_armed(error)) ||
        !Scheduler::suspend(error)) {
        return fail(error);
    }

    if (!wake.enabled) {
        std::string rearm_err;
        if (!Scheduler::ensure_pending_wake_armed(rearm_err)) {
            Console::warning("Warning: " + rearm_err);
        }
    }
    return 0;
}

int schedule_recurring(const ScheduleOptions& options, std::time_t now) {
    if (Utils::is_relative_duration(options.time)) {
        return fail("relative timers cannot be used with --repeat (use HH:MM or HH:MM:SS).");
    }

    ParsedClockTime clock;
    std::time_t first_sleep = now;
    if (!Utils::parse_clock_time(options.time, clock) ||
        !Utils::parse_clock_time_epoch(options.time, now, first_sleep)) {
        return fail("invalid time for --repeat (use HH:MM or HH:MM:SS): " + options.time);
    }

    WakeConfig wake;
    RepeatSpec repeat;
    std::string error;
    if (!resolve_wake(options.wake, first_sleep, wake, error) ||
        !Utils::parse_repeat(*options.repeat, clock, repeat, error)) {
        return fail(error);
    }
    std::string tag = repeat.tag;
    if (!Scheduler::schedule_repeat(first_sleep, wake, repeat.cron_expr, tag, error)) {
        return fail(error);
    }
    report_scheduled("recurring", tag);
    if (wake.enabled) {
        start_watcher();
    }
    return 0;
}

int schedule_on_date(const ScheduleOptions& options, std::time_t now) {
    if (Utils::is_relative_duration(options.time)) {
        return fail("relative timers cannot be used with --date (use HH:MM or HH:MM:SS).");
    }

    ParsedClockTime clock;
    if (!Utils::parse_clock_time(options.time, clock)) {
        return fail("invalid time for --date (use HH:MM or HH:MM:SS): " + options.time);
    }

    WakeConfig wake;
    DateSpec date;
    std::string error;
    if (!Utils::parse_date(*options.date, clock, now, date, error) ||
        !resolve_wake(options.wake, date.first_sleep_time, wake, error) ||
        !Scheduler::schedule_date(date, wake, error)) {
        return fail(error);
    }
    report_scheduled("date", date.tag);
    if (wake.enabled) {
        start_watcher();
    }
    return 0;
}

bool resolve_sleep_time(const std::string& time,
                        std::time_t now,
                        std::time_t& out,
                        std::string& error_out) {
    long long delay_seconds = 0;
    if (Utils::parse_duration_seconds(time, delay_seconds)) {
        if (delay_seconds <= 0) {
            error_out = "invalid relative duration: " + time;
            return false;
        }
        out = now + static_cast<std::time_t>(delay_seconds);
        return true;
    }
    if (!Utils::parse_clock_time_epoch(time, now, out)) {
        error_out = "invalid time argument (use 'now', +duration, or HH:MM[:SS]): " + time;
        return false;
    }
    return true;
}

int schedule_one_shot(const ScheduleOptions& options, std::time_t now) {
    std::time_t sleep_time = 0;
    WakeConfig wake;
    std::string error;
    if (!resolve_sleep_time(options.time, now, sleep_time, error) ||
        !resolve_wake(options.wake, sleep_time, wake, error)) {
        return fail(error);
    }

    std::string tag = "once-" + std::to_string(sleep_time);
    if (!Scheduler::schedule_once(sleep_time, wake, tag, error)) {
        return fail(error);
    }
    report_scheduled("one-shot", tag);
    if (wake.enabled) {
        start_watcher();
    }
    return 0;
}

} // namespace

int Commands::watch() {
    std::string error;
    return WakeGuard::watch(error) ? 0 : fail(error);
}

int Commands::schedule(const std::vector<std::string>& args) {
    ScheduleOptions options;
    std::string error;
    if (!parse_options(args, options, error)) {
        return fail(error);
    }

    const std::time_t now = std::time(nullptr);
    Scheduler::reconcile_expired_one_shots(now);

    if (options.time == "now") {
        return suspend_immediately(options, now);
    }
    if (options.repeat) {
        return schedule_recurring(options, now);
    }
    if (options.date) {
        return schedule_on_date(options, now);
    }
    return schedule_one_shot(options, now);
}

int Commands::notify_suspend(const std::vector<std::string>& args) {
    std::optional<std::string> wake_spec;
    std::string remove_tag;
    long due = -1; // second of the day this job is meant to run

    for (std::size_t i = 1; i < args.size(); ++i) {
        if (args[i] == "--wake" && i + 1 < args.size()) {
            wake_spec = args[++i];
        } else if (args[i] == "--tag" && i + 1 < args.size()) {
            remove_tag = args[++i];
        } else if (args[i] == "--at" && i + 1 < args.size()) {
            due = std::atol(args[++i].c_str());
        }
    }

    // Cron runs jobs it missed while the machine was suspended. Suspending then
    // would put it back to sleep right after it woke, so drop late runs.
    if (due >= 0) {
        std::tm local{};
        Utils::to_tm(std::time(nullptr), local);
        const long now_of_day = local.tm_hour * 3600L + local.tm_min * 60L + local.tm_sec;
        if ((now_of_day - due + 86400) % 86400 > kMaxLateSeconds) {
            return 0;
        }
    }

    WakeConfig wake;
    std::string error;
    if (wake_spec && !resolve_wake(wake_spec, std::time(nullptr), wake, error)) {
        return fail(error);
    }

    return Scheduler::prompt_and_suspend(wake, remove_tag, error) ? 0 : fail(error);
}

namespace {

constexpr const char* kNothingToCancel = "no scheduled nap jobs to cancel.";

int keep_jobs() {
    Console::warning("Nothing was removed.");
    return 0;
}

std::string format_timestamp(std::time_t timestamp) {
    std::tm when{};
    ::localtime_r(&timestamp, &when);
    char buffer[64];
    const std::size_t length = std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &when);
    return std::string(buffer, length);
}

const Scheduler::Entry& soonest_entry(const std::vector<Scheduler::Entry>& entries,
                                      std::time_t& next_out) {
    const std::time_t now = std::time(nullptr);
    std::size_t best_index = 0;
    next_out = 0;

    for (std::size_t i = 0; i < entries.size(); ++i) {
        std::time_t next = 0;
        if (Scheduler::next_trigger_time(entries[i].line, now, next) &&
            (next_out == 0 || next < next_out)) {
            next_out = next;
            best_index = i;
        }
    }
    return entries[best_index];
}

int cancel_soonest() {
    std::string error;
    const auto entries = Scheduler::list_entries(error);
    if (!error.empty()) {
        return fail(error);
    }
    if (entries.empty()) {
        return fail(kNothingToCancel);
    }

    std::time_t next_time = 0;
    const Scheduler::Entry& target = soonest_entry(entries, next_time);

    std::string question = "Cancel closest scheduled job: " + Scheduler::describe(target);
    if (next_time > 0) {
        question += " (next: " + format_timestamp(next_time) + ")";
    }
    if (!Console::confirm(question)) {
        return keep_jobs();
    }

    if (!Scheduler::remove_block(target.tag, error)) {
        return fail(error);
    }
    Scheduler::sync_wake_alarm_to_next_occurrence(std::time(nullptr));
    Console::success("Canceled next scheduled job.");
    return 0;
}

int cancel_all() {
    std::string error;
    const auto entries = Scheduler::list_entries(error);
    if (!error.empty()) {
        return fail(error);
    }
    if (entries.empty()) {
        return fail(kNothingToCancel);
    }

    if (!Console::confirm("Cancel all " + std::to_string(entries.size()) + " scheduled job(s)")) {
        return keep_jobs();
    }

    for (const auto& entry : entries) {
        if (!Scheduler::remove_block(entry.tag, error)) {
            return fail(error);
        }
    }
    Scheduler::sync_wake_alarm_to_next_occurrence(std::time(nullptr));
    Console::success("Canceled all scheduled nap jobs.");
    return 0;
}

int cancel_one(const std::string& target) {
    std::string error;
    const auto entries = Scheduler::list_entries(error);
    if (!error.empty()) {
        return fail(error);
    }

    for (std::size_t i = 0; i < entries.size(); ++i) {
        if (target == std::to_string(i + 1)) {
            if (!Console::confirm("Cancel job " + target + ": " + Scheduler::describe(entries[i]))) {
                return keep_jobs();
            }
            if (!Scheduler::remove_block(entries[i].tag, error)) {
                return fail(error);
            }
            Scheduler::sync_wake_alarm_to_next_occurrence(std::time(nullptr));
            Console::success("Canceled job " + target + ".");
            return 0;
        }
    }
    return fail("no scheduled nap job with number: " + target + " (see nap list).");
}

} // namespace

int Commands::cancel(const std::vector<std::string>& args) {
    Scheduler::reconcile_expired_one_shots(std::time(nullptr));

    if (args.size() < 2) {
        return cancel_soonest();
    }
    const bool all = args[1] == "all";
    if (args.size() > 2) {
        return fail("unknown option: " + args[2]);
    }
    return all ? cancel_all() : cancel_one(args[1]);
}

int Commands::remove_finished(const std::vector<std::string>& args) {
    if (args.size() != 2) {
        return fail("--cron-remove requires exactly one tag.");
    }
    if (::isatty(STDIN_FILENO) != 0 && !Console::confirm("Remove job " + args[1])) {
        return keep_jobs();
    }
    std::string error;
    if (!Scheduler::remove_block(args[1], error)) {
        return fail(error);
    }
    Scheduler::sync_wake_alarm_to_next_occurrence(std::time(nullptr));
    return 0;
}

int Commands::list() {
    const std::time_t now = std::time(nullptr);
    Scheduler::reconcile_expired_one_shots(now);

    std::string error;
    const auto queue = Scheduler::list_queue(now, error);
    if (!error.empty()) {
        return fail(error);
    }
    if (queue.empty()) {
        Console::info("No scheduled nap jobs.");
        return 0;
    }
    for (const auto& item : queue) {
        std::string line = std::to_string(item.position) + ". " + Scheduler::describe(item.entry);
        if (item.next_trigger > 0) {
            line += " (next: " + format_timestamp(item.next_trigger) + ")";
        }
        Console::info(line);
    }
    return 0;
}

namespace {

struct HelpTopic {
    std::vector<std::string> aliases;
    const char* text;
};

const std::vector<HelpTopic>& help_topics() {
    static const std::vector<HelpTopic> topics = {
        {{"-w", "--wake", "wake"},
         "--wake, -w <waketime>\n"
         "  Schedule an RTC wake alarm after suspend.\n"
         "  Formats: HH:MM[:SS], +s/+m/+h, +seconds (counted from suspend time).\n"
         "  Must be at least 60 seconds after the suspend trigger.\n"},
        {{"--repeat", "repeat"},
         "--repeat <pattern>\n"
         "  Requires full clock-time format (HH:MM or HH:MM:SS).\n"
         "  Cannot be combined with --date.\n"
         "  Schedule a recurring suspend.\n"
         "  Patterns: daily, weekdays, weekends, or mon ... sun.\n"
         "  Combine them with commas, for example: fri,sat,mon\n"
         "  Give a range of days with dots, for example: fri...sun\n"},
        {{"--date", "date"},
         "--date <date|range>\n"
         "  Requires full clock-time format (HH:MM or HH:MM:SS).\n"
         "  Cannot be combined with --repeat.\n"
         "  Schedule suspend on a specific date or date range.\n"
         "  Formats: YYYY-MM-DD, YYYY/MM/DD, start..end, start to end\n"},
        {{"-y", "--yes", "yes"},
         "--yes, -y\n"
         "  Answer yes to every confirmation prompt (cancel, removal, replacement).\n"},
        {{"--nowall", "nowall"},
         "--nowall\n"
         "  Suspend without showing the notification first.\n"},
        {{"-v", "--verbose", "verbose"},
         "--verbose, -v\n"
         "  Print step-by-step diagnostic logs during execution.\n"},
        {{"--watch", "watch"},
         "--watch\n"
         "  Listen to systemd-logind PrepareForSleep over D-Bus and re-arm RTC wake alarms.\n"
         "  Installed as nap-wake-guard.service when a wake time is set.\n"},
        {{"list", "-l", "--list", "-s", "--status", "status"},
         "nap list | -l | --list | -s | --status\n"
         "  Show scheduled nap suspend jobs.\n"},
        {{"cancel", "-c", "--cancel"},
         "nap cancel [id|all] | -c [id|all] | --cancel [id|all]\n"
         "  Without arguments, prompts to cancel the closest upcoming job.\n"
         "  Cancel a job by its number from nap list, or cancel all jobs. Asks first unless -y or --yes is given.\n"},
    };
    return topics;
}

} // namespace

void Commands::help_overview() {
    std::cout
        << "nap - schedule system suspend with optional RTC wake\n\n"
        << "Usage:\n"
        << "  nap <time> [options]\n"
        << "  nap list | -l | --list | -s | --status\n"
        << "  nap cancel [id|all] | -c [id|all] | --cancel [id|all]\n"
        << "  nap --watch\n\n"
        << "Time formats:\n"
        << "  now                    Suspend immediately\n"
        << "  +<n>[s|m|h]            Relative duration (leading + required; bare number = seconds)\n"
        << "  HH:MM[:SS]             Next occurrence of clock time\n\n"
        << "Options:\n"
        << "  -w, --wake <waketime>  Schedule RTC wake (HH:MM[:SS] or +duration, min 60s after suspend)\n"
        << "  --repeat <pattern>     Recurring suspend (HH:MM[:SS], e.g. daily, weekdays, mon,fri, fri...sun; no --date)\n"
        << "  --date <date|range>    Specific date/range (HH:MM[:SS], e.g. 2026-12-31, 2026/12/31, 2026-12-24..2026-12-26; no --repeat)\n"
        << "  --nowall               Suspend without the notification\n"
        << "  --watch                Watch D-Bus PrepareForSleep and re-arm pending RTC alarms\n"
        << "  -y, --yes              Answer yes to every confirmation prompt\n"
        << "  -v, --verbose          Enable verbose debug logging\n"
        << "  -h, --help             Show this help message (use nap <option> --help for details)\n";
}

void Commands::help(const std::string& topic) {
    for (const HelpTopic& entry : help_topics()) {
        if (std::find(entry.aliases.begin(), entry.aliases.end(), topic) != entry.aliases.end()) {
            std::cout << entry.text;
            return;
        }
    }
    help_overview();
}

} // namespace nap
