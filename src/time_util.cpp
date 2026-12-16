#include "time_util.hh"        // TimeUtil class declaration
#include "timezone_manager.hh" // TimezoneManager for local timezone conversion

#include <cmath>    // std::difftime
#include <cstddef>  // std::size_t
#include <ctime>    // std::tm
#include <iomanip>  // std::put_time
#include <sstream>  // std::ostringstream
#include <string>   // std::stoi, std::stoll

namespace suspend_sched {

namespace {

constexpr long long kSecondsPerMinute = 60;
constexpr long long kSecondsPerHour = 3600;

bool parse_single_duration_token(const std::string& token, long long& seconds_out) {
    if (token.empty()) {
        return false;
    }

    long long multiplier = kSecondsPerMinute;
    std::string digits = token;
    char suffix = digits.back();
    if (suffix == 's' || suffix == 'S') {
        multiplier = 1;
        digits.pop_back();
    } else if (suffix == 'm' || suffix == 'M') {
        multiplier = kSecondsPerMinute;
        digits.pop_back();
    } else if (suffix == 'h' || suffix == 'H') {
        multiplier = kSecondsPerHour;
        digits.pop_back();
    }

    if (digits.empty()) {
        return false;
    }
    for (char ch : digits) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }

    try {
        long long value = std::stoll(digits);
        if (value < 0) {
            return false;
        }
        seconds_out = value * multiplier;
        return true;
    } catch (...) {
        return false;
    }
}

} // namespace

std::string TimeUtil::format_time(std::time_t timestamp) {
    TimezoneManager tz_manager;
    std::tm local_tm{};
    if (!tz_manager.to_user_local_tm(timestamp, local_tm)) {
        return {};
    }
    std::ostringstream formatted_stream;
    formatted_stream << std::put_time(&local_tm, "%Y-%m-%d %H:%M:%S");
    return formatted_stream.str();
}

bool TimeUtil::parse_duration_seconds(const std::string& duration_arg, long long& seconds_out) {
    std::string s = duration_arg;
    if (!s.empty() && s[0] == '+') {
        s.erase(0, 1);
    }
    if (s.empty()) {
        return false;
    }

    // Support combined unit segments such as "1h30m" or "2m15s" as well as single tokens like "30s" or "30"
    bool has_unit = false;
    for (char ch : s) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
            has_unit = true;
            break;
        }
    }

    if (!has_unit) {
        return parse_single_duration_token(s, seconds_out);
    }

    long long total_seconds = 0;
    std::size_t pos = 0;
    while (pos < s.size()) {
        std::size_t num_start = pos;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            ++pos;
        }
        if (num_start == pos || pos >= s.size()) {
            return false;
        }
        char unit = s[pos];
        if (unit != 's' && unit != 'S' &&
            unit != 'm' && unit != 'M' &&
            unit != 'h' && unit != 'H') {
            return false;
        }
        ++pos;

        long long part_seconds = 0;
        if (!parse_single_duration_token(s.substr(num_start, pos - num_start), part_seconds)) {
            return false;
        }
        total_seconds += part_seconds;
    }

    seconds_out = total_seconds;
    return true;
}

bool TimeUtil::is_relative_duration(const std::string& time_arg) {
    if (time_arg.empty() || time_arg == "now" || time_arg.find(':') != std::string::npos) {
        return false;
    }
    long long dummy = 0;
    return parse_duration_seconds(time_arg, dummy);
}

bool TimeUtil::parse_clock_time_epoch(const std::string& clock_arg, std::time_t reference, std::time_t& target_out) {
    auto first_colon = clock_arg.find(':');
    if (first_colon == std::string::npos) {
        return false;
    }

    auto second_colon = clock_arg.find(':', first_colon + 1);
    bool has_seconds = (second_colon != std::string::npos);
    if (has_seconds && clock_arg.find(':', second_colon + 1) != std::string::npos) {
        return false;
    }

    std::string hour_str = clock_arg.substr(0, first_colon);
    std::string minute_str = has_seconds
        ? clock_arg.substr(first_colon + 1, second_colon - first_colon - 1)
        : clock_arg.substr(first_colon + 1);
    std::string second_str = has_seconds ? clock_arg.substr(second_colon + 1) : "00";

    if (hour_str.empty() || hour_str.size() > 2 || minute_str.size() != 2) {
        return false;
    }
    if (has_seconds && second_str.size() != 2) {
        return false;
    }

    auto is_all_digits = [](const std::string& digits) {
        for (char ch : digits) {
            if (ch < '0' || ch > '9') {
                return false;
            }
        }
        return !digits.empty();
    };

    if (!is_all_digits(hour_str) || !is_all_digits(minute_str) || !is_all_digits(second_str)) {
        return false;
    }

    int hour = 0;
    int minute = 0;
    int second = 0;
    try {
        hour = std::stoi(hour_str);
        minute = std::stoi(minute_str);
        second = std::stoi(second_str);
    } catch (...) {
        return false;
    }

    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return false;
    }

    TimezoneManager tz_manager;
    std::tm target_tm{};
    if (!tz_manager.to_user_local_tm(reference, target_tm)) {
        return false;
    }
    target_tm.tm_hour = hour;
    target_tm.tm_min = minute;
    target_tm.tm_sec = second;

    std::time_t candidate_time = 0;
    if (!tz_manager.resolve_user_local_time(target_tm, candidate_time)) {
        return false;
    }

    if (candidate_time <= reference) {
        target_tm.tm_mday += 1;
        if (!tz_manager.resolve_user_local_time(target_tm, candidate_time)) {
            return false;
        }
    }

    target_out = candidate_time;
    return true;
}

bool TimeUtil::parse_shutdown_time(const std::string& time_arg, std::time_t reference, std::time_t& target_out) {
    if (time_arg == "now") {
        target_out = reference;
        return true;
    }

    if (time_arg.find(':') != std::string::npos) {
        return parse_clock_time_epoch(time_arg, reference, target_out);
    }

    long long duration_seconds = 0;
    if (!parse_duration_seconds(time_arg, duration_seconds)) {
        return false;
    }
    target_out = reference + static_cast<std::time_t>(duration_seconds);
    return true;
}

long long TimeUtil::seconds_until(std::time_t target_epoch, std::time_t now) {
    long long remaining_seconds = static_cast<long long>(std::difftime(target_epoch, now));
    return (remaining_seconds < 0) ? 0 : remaining_seconds;
}

} // namespace suspend_sched
