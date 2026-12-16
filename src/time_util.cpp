#include "time_util.hh" // TimeUtil class declaration

#include <iomanip>    // std::put_time for formatting local date and time fields
#include <sstream>    // std::ostringstream for building formatted timestamp strings
#include <string>     // std::stoi and std::stoll for parsing numeric tokens

namespace suspend_sched {

std::string TimeUtil::format_time(std::time_t timestamp) {
    std::tm tm_buf{};
    localtime_r(&timestamp, &tm_buf);
    std::ostringstream oss;
    oss << std::put_time(&tm_buf, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

bool TimeUtil::parse_duration_seconds(const std::string& arg, long long& seconds_out) {
    std::string s = arg;
    if (!s.empty() && s[0] == '+') {
        s.erase(0, 1);
    }
    if (s.empty()) {
        return false;
    }

    long long multiplier = 60;
    char last = s.back();
    if (last == 's' || last == 'S') {
        multiplier = 1;
        s.pop_back();
    } else if (last == 'm' || last == 'M') {
        multiplier = 60;
        s.pop_back();
    } else if (last == 'h' || last == 'H') {
        multiplier = 3600;
        s.pop_back();
    }

    if (s.empty()) {
        return false;
    }
    for (char c : s) {
        if (c < '0' || c > '9') {
            return false;
        }
    }

    try {
        long long val = std::stoll(s);
        if (val < 0) {
            return false;
        }
        seconds_out = val * multiplier;
        return true;
    } catch (...) {
        return false;
    }
}

bool TimeUtil::parse_clock_time_epoch(const std::string& arg, std::time_t now, std::time_t& target_out) {
    auto first_colon = arg.find(':');
    if (first_colon == std::string::npos) {
        return false;
    }

    auto second_colon = arg.find(':', first_colon + 1);
    bool has_seconds = (second_colon != std::string::npos);
    if (has_seconds && arg.find(':', second_colon + 1) != std::string::npos) {
        return false;
    }

    std::string hh_str = arg.substr(0, first_colon);
    std::string mm_str = has_seconds
        ? arg.substr(first_colon + 1, second_colon - first_colon - 1)
        : arg.substr(first_colon + 1);
    std::string ss_str = has_seconds ? arg.substr(second_colon + 1) : "00";

    if (hh_str.empty() || hh_str.size() > 2 || mm_str.size() != 2) {
        return false;
    }
    if (has_seconds && ss_str.size() != 2) {
        return false;
    }

    auto is_all_digits = [](const std::string& s) {
        for (char c : s) {
            if (c < '0' || c > '9') {
                return false;
            }
        }
        return !s.empty();
    };

    if (!is_all_digits(hh_str) || !is_all_digits(mm_str) || !is_all_digits(ss_str)) {
        return false;
    }

    int hour = 0;
    int minute = 0;
    int second = 0;
    try {
        hour = std::stoi(hh_str);
        minute = std::stoi(mm_str);
        second = std::stoi(ss_str);
    } catch (...) {
        return false;
    }

    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
        return false;
    }

    std::tm tm_target{};
    localtime_r(&now, &tm_target);
    tm_target.tm_hour = hour;
    tm_target.tm_min = minute;
    tm_target.tm_sec = second;
    tm_target.tm_isdst = -1;

    std::time_t candidate = std::mktime(&tm_target);
    if (candidate == static_cast<std::time_t>(-1)) {
        return false;
    }

    if (candidate <= now) {
        tm_target.tm_mday += 1;
        tm_target.tm_isdst = -1;
        candidate = std::mktime(&tm_target);
        if (candidate == static_cast<std::time_t>(-1)) {
            return false;
        }
    }

    target_out = candidate;
    return true;
}

bool TimeUtil::parse_shutdown_time(const std::string& arg, std::time_t now, std::time_t& target_out) {
    if (arg == "now") {
        target_out = now;
        return true;
    }

    if (arg.find(':') != std::string::npos) {
        return parse_clock_time_epoch(arg, now, target_out);
    }

    long long seconds = 0;
    if (!parse_duration_seconds(arg, seconds)) {
        return false;
    }
    target_out = now + static_cast<std::time_t>(seconds);
    return true;
}

long long TimeUtil::seconds_until(std::time_t target_epoch, std::time_t now) {
    long long remaining = static_cast<long long>(std::difftime(target_epoch, now));
    return (remaining < 0) ? 0 : remaining;
}

} // namespace suspend_sched
