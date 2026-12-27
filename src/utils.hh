#pragma once

#include <ctime>
#include <string>

namespace nap {

struct ParsedClockTime {
    int hour = 0;
    int minute = 0;
    int second = 0;
};

struct RepeatSpec {
    std::string cron_expr;
    std::string tag;
};

struct DateSpec {
    std::time_t first_sleep_time = 0;
    std::string cron_expr;
    std::string guard; // shell test limiting the job to the requested dates
    std::string tag;
    bool single_day = false;
};

// String, shell, time and schedule-argument helpers.
class Utils {
public:
    static std::string trim(const std::string& text);
    static std::string to_lower(std::string text);
    static bool is_all_digits(const std::string& text);
    static bool starts_with(const std::string& text, const std::string& prefix);

    static std::string shell_quote(const std::string& text);

    // True only if the command ran and exited with status 0.
    static bool command_succeeds(const std::string& command);

    // Returns the command's stdout; exit_code is -1 if it did not exit normally.
    static std::string capture_output(const std::string& command, int& exit_code);

    // Feeds input to the command's stdin. False if the command could not be started.
    static bool pipe_to(const std::string& command, const std::string& input, bool& succeeded);

    static constexpr long long kMinWakeGapSeconds = 60;

    static bool is_relative_duration(const std::string& time_arg);
    static bool parse_duration_seconds(const std::string& duration_arg, long long& seconds_out);

    static bool parse_clock_time(const std::string& time_arg, ParsedClockTime& out);
    static bool parse_clock_time_epoch(const std::string& time_arg,
                                       std::time_t reference_time,
                                       std::time_t& out_epoch);

    // Fails if the wake time is less than kMinWakeGapSeconds after sleep_trigger.
    static bool resolve_next_wake_time(const std::string& wake_spec,
                                       std::time_t sleep_trigger,
                                       std::time_t& wake_out);

    // Shell tests for cron lines, limiting a job to a year or to a YYYYMMDD range.
    static std::string year_guard(int year);
    static std::string range_guard(int first_ymd, int last_ymd);

    static std::string format_hhmm(int hour, int minute);
    static std::string format_hms(int hour, int minute, int second);

    static bool to_tm(std::time_t timestamp, std::tm& out_tm);
    static bool to_epoch(std::tm local_tm, std::time_t& out_epoch);

    // First occurrence of hour:minute:second strictly after reference_time.
    static bool next_clock_time(int hour,
                                int minute,
                                int second,
                                std::time_t reference_time,
                                std::time_t& out_epoch);

    // Turn --repeat and --date arguments into cron expressions.
    static bool parse_repeat(const std::string& text,
                             const ParsedClockTime& clock,
                             RepeatSpec& out,
                             std::string& error_out);

    static bool parse_date(const std::string& text,
                           const ParsedClockTime& clock,
                           std::time_t now,
                           DateSpec& out,
                           std::string& error_out);
};

} // namespace nap
