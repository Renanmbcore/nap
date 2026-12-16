#ifndef TIME_UTIL_HH
#define TIME_UTIL_HH

#include <ctime>  // std::time_t for timestamps and target epochs
#include <string> // std::string for formatted timestamps and time inputs

namespace suspend_sched {

class TimeUtil {
public:
    // Formats a local timestamp as "YYYY-MM-DD HH:MM:SS"
    static std::string format_time(std::time_t timestamp);

    // Parses duration strings such as "30", "+30", "+30m", "90s", "2h", or "+1h30m10s" into seconds
    static bool parse_duration_seconds(const std::string& duration_arg, long long& seconds_out);

    // Returns true if `time_arg` is a relative duration (e.g. "+30s", "5m", "+1h30m", "30")
    static bool is_relative_duration(const std::string& time_arg);

    // Parses 24-hour "HH:MM" or "HH:MM:SS" clock time into the next matching epoch timestamp at or after `reference`
    static bool parse_clock_time_epoch(const std::string& clock_arg, std::time_t reference, std::time_t& target_out);

    // Parses shutdown-style time strings ("now", "+m"/"m", "hh:mm[:ss]", or unit durations) into a target epoch
    static bool parse_shutdown_time(const std::string& time_arg, std::time_t reference, std::time_t& target_out);

    // Computes non-negative remaining seconds between `now` and `target_epoch`
    static long long seconds_until(std::time_t target_epoch, std::time_t now);
};

} // namespace suspend_sched

#endif // TIME_UTIL_HH
