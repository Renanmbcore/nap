#pragma once

#include "timezone_manager.hh"

#include <ctime>
#include <string>

namespace nap {

struct ParsedClockTime {
    int hour = 0;
    int minute = 0;
    int second = 0;
};

class TimeUtil {
public:
    static constexpr long long kMinWakeGapSeconds = 60;

    static bool is_relative_duration(const std::string& time_arg);
    static bool parse_duration_seconds(const std::string& duration_arg, long long& seconds_out);

    static bool parse_clock_time(const std::string& time_arg, ParsedClockTime& out);
    static bool parse_clock_time_epoch(const std::string& time_arg,
                                       std::time_t reference_time,
                                       std::time_t& out_epoch);
    static bool parse_clock_time_epoch(const std::string& time_arg,
                                       std::time_t reference_time,
                                       std::time_t& out_epoch,
                                       const TimezoneManager& tz_manager);

    static bool resolve_next_wake_time(const std::string& wake_spec,
                                       std::time_t sleep_trigger,
                                       std::time_t& wake_out);
    static bool resolve_next_wake_time(const std::string& wake_spec,
                                       std::time_t sleep_trigger,
                                       std::time_t& wake_out,
                                       const TimezoneManager& tz_manager);

    static int extract_sleep_offset_seconds(const std::string& line);
    static std::string format_hhmm(int hour, int minute);
    static std::string format_hms(int hour, int minute, int second);
};

} // namespace nap
