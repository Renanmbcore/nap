#include "time_util.hh" // TimeUtil class declaration

#include <iomanip>    // std::put_time for formatting local date and time fields
#include <sstream>    // std::ostringstream for building formatted timestamp strings
#include <string>     // std::stoi and std::stoll for parsing numeric tokens

namespace suspend_sched {

std::string TimeUtil::format_time(std::time_t timestamp) {
    std::tm local_tm{};
    localtime_r(&timestamp, &local_tm);
    std::ostringstream formatted_stream;
    formatted_stream << std::put_time(&local_tm, "%Y-%m-%d %H:%M:%S");
    return formatted_stream.str();
}

bool TimeUtil::parse_duration_seconds(const std::string& duration_arg, long long& seconds_out) {
    std::string duration_str = duration_arg;
    if (!duration_str.empty() && duration_str[0] == '+') {
        duration_str.erase(0, 1);
    }
    if (duration_str.empty()) {
        return false;
    }

    constexpr long long kSecondsPerMinute = 60;
    constexpr long long kSecondsPerHour = 3600;

    long long multiplier = kSecondsPerMinute;
    char unit_suffix = duration_str.back();
    if (unit_suffix == 's' || unit_suffix == 'S') {
        multiplier = 1;
        duration_str.pop_back();
    } else if (unit_suffix == 'm' || unit_suffix == 'M') {
        multiplier = kSecondsPerMinute;
        duration_str.pop_back();
    } else if (unit_suffix == 'h' || unit_suffix == 'H') {
        multiplier = kSecondsPerHour;
        duration_str.pop_back();
    }

    if (duration_str.empty()) {
        return false;
    }
    for (char ch : duration_str) {
        if (ch < '0' || ch > '9') {
            return false;
        }
    }

    try {
        long long duration_value = std::stoll(duration_str);
        if (duration_value < 0) {
            return false;
        }
        seconds_out = duration_value * multiplier;
        return true;
    } catch (...) {
        return false;
    }
}

bool TimeUtil::parse_clock_time_epoch(const std::string& clock_arg, std::time_t now, std::time_t& target_out) {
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

    std::tm target_tm{};
    localtime_r(&now, &target_tm);
    target_tm.tm_hour = hour;
    target_tm.tm_min = minute;
    target_tm.tm_sec = second;
    target_tm.tm_isdst = -1;

    std::time_t candidate_time = std::mktime(&target_tm);
    if (candidate_time == static_cast<std::time_t>(-1)) {
        return false;
    }

    if (candidate_time <= now) {
        target_tm.tm_mday += 1;
        target_tm.tm_isdst = -1;
        candidate_time = std::mktime(&target_tm);
        if (candidate_time == static_cast<std::time_t>(-1)) {
            return false;
        }
    }

    target_out = candidate_time;
    return true;
}

bool TimeUtil::parse_shutdown_time(const std::string& time_arg, std::time_t now, std::time_t& target_out) {
    if (time_arg == "now") {
        target_out = now;
        return true;
    }

    if (time_arg.find(':') != std::string::npos) {
        return parse_clock_time_epoch(time_arg, now, target_out);
    }

    long long duration_seconds = 0;
    if (!parse_duration_seconds(time_arg, duration_seconds)) {
        return false;
    }
    target_out = now + static_cast<std::time_t>(duration_seconds);
    return true;
}

long long TimeUtil::seconds_until(std::time_t target_epoch, std::time_t now) {
    long long remaining_seconds = static_cast<long long>(std::difftime(target_epoch, now));
    return (remaining_seconds < 0) ? 0 : remaining_seconds;
}

} // namespace suspend_sched
