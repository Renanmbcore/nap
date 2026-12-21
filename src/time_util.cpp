#include "time_util.hh"

#include <cctype>
#include <cstdio>
#include <cstddef>
#include <string>

namespace nap {

namespace {

constexpr long long kSecondsPerMinute = 60;
constexpr long long kSecondsPerHour = 3600;

bool is_all_digits(const std::string& s) {
    if (s.empty()) {
        return false;
    }
    for (unsigned char ch : s) {
        if (std::isdigit(ch) == 0) {
            return false;
        }
    }
    return true;
}

bool parse_single_duration_token(const std::string& token, long long& seconds_out) {
    if (token.empty()) {
        return false;
    }

    long long multiplier = 1; // Default to seconds when no unit letter is provided
    std::string digits = token;
    const char suffix = static_cast<char>(std::tolower(static_cast<unsigned char>(digits.back())));
    if (suffix == 's') {
        multiplier = 1;
        digits.pop_back();
    } else if (suffix == 'm') {
        multiplier = kSecondsPerMinute;
        digits.pop_back();
    } else if (suffix == 'h') {
        multiplier = kSecondsPerHour;
        digits.pop_back();
    }

    if (!is_all_digits(digits)) {
        return false;
    }

    try {
        const long long value = std::stoll(digits);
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

bool TimeUtil::parse_duration_seconds(const std::string& duration_arg, long long& seconds_out) {
    if (duration_arg.size() < 2 || duration_arg[0] != '+') {
        return false;
    }

    const std::string s = duration_arg.substr(1);

    bool has_unit = false;
    for (unsigned char ch : s) {
        if (std::isalpha(ch) != 0) {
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
        const std::size_t num_start = pos;
        while (pos < s.size() && std::isdigit(static_cast<unsigned char>(s[pos])) != 0) {
            ++pos;
        }
        if (num_start == pos || pos >= s.size()) {
            return false;
        }
        const char unit = static_cast<char>(std::tolower(static_cast<unsigned char>(s[pos])));
        if (unit != 's' && unit != 'm' && unit != 'h') {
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
    if (time_arg.size() < 2 || time_arg[0] != '+' ||
        time_arg == "now" || time_arg.find(':') != std::string::npos) {
        return false;
    }
    long long dummy = 0;
    return parse_duration_seconds(time_arg, dummy);
}

bool TimeUtil::parse_clock_time(const std::string& time_arg, ParsedClockTime& out) {
    const std::size_t first_colon = time_arg.find(':');
    if (first_colon == std::string::npos) {
        return false;
    }

    const std::size_t second_colon = time_arg.find(':', first_colon + 1);
    const std::string hour_str = time_arg.substr(0, first_colon);
    std::string min_str;
    std::string sec_str = "0";

    if (second_colon == std::string::npos) {
        min_str = time_arg.substr(first_colon + 1);
    } else {
        if (time_arg.find(':', second_colon + 1) != std::string::npos) {
            return false;
        }
        min_str = time_arg.substr(first_colon + 1, second_colon - first_colon - 1);
        sec_str = time_arg.substr(second_colon + 1);
    }

    if (!is_all_digits(hour_str) || !is_all_digits(min_str) || !is_all_digits(sec_str)) {
        return false;
    }

    try {
        const int hour = std::stoi(hour_str);
        const int minute = std::stoi(min_str);
        const int second = std::stoi(sec_str);
        if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 59) {
            return false;
        }
        out.hour = hour;
        out.minute = minute;
        out.second = second;
        return true;
    } catch (...) {
        return false;
    }
}

bool TimeUtil::parse_clock_time_epoch(const std::string& time_arg,
                                      std::time_t reference_time,
                                      std::time_t& out_epoch) {
    const TimezoneManager tz_manager;
    return parse_clock_time_epoch(time_arg, reference_time, out_epoch, tz_manager);
}

bool TimeUtil::parse_clock_time_epoch(const std::string& time_arg,
                                      std::time_t reference_time,
                                      std::time_t& out_epoch,
                                      const TimezoneManager& tz_manager) {
    ParsedClockTime parsed{};
    if (!parse_clock_time(time_arg, parsed)) {
        return false;
    }
    return tz_manager.resolve_next_clock_time(
        parsed.hour, parsed.minute, parsed.second, reference_time, out_epoch);
}

bool TimeUtil::resolve_next_wake_time(const std::string& wake_spec,
                                      std::time_t sleep_trigger,
                                      std::time_t& wake_out) {
    const TimezoneManager tz_manager;
    return resolve_next_wake_time(wake_spec, sleep_trigger, wake_out, tz_manager);
}

bool TimeUtil::resolve_next_wake_time(const std::string& wake_spec,
                                      std::time_t sleep_trigger,
                                      std::time_t& wake_out,
                                      const TimezoneManager& tz_manager) {
    if (is_relative_duration(wake_spec)) {
        long long offset_seconds = 0;
        if (!parse_duration_seconds(wake_spec, offset_seconds) ||
            offset_seconds < kMinWakeGapSeconds) {
            return false;
        }
        wake_out = sleep_trigger + static_cast<std::time_t>(offset_seconds);
        return true;
    }

    ParsedClockTime parsed{};
    if (!parse_clock_time(wake_spec, parsed)) {
        return false;
    }
    if (!tz_manager.resolve_next_clock_time(
            parsed.hour, parsed.minute, parsed.second, sleep_trigger, wake_out)) {
        return false;
    }

    return (wake_out - sleep_trigger) >= static_cast<std::time_t>(kMinWakeGapSeconds);
}

int TimeUtil::extract_sleep_offset_seconds(const std::string& line) {
    const std::string marker = "sleep ";
    const std::size_t pos = line.find(marker);
    if (pos == std::string::npos) {
        return 0;
    }
    const std::size_t start = pos + marker.size();
    std::size_t end = start;
    while (end < line.size() && std::isdigit(static_cast<unsigned char>(line[end])) != 0) {
        ++end;
    }
    if (end == start) {
        return 0;
    }
    try {
        const int sec = std::stoi(line.substr(start, end - start));
        return sec > 0 ? sec : 0;
    } catch (...) {
        return 0;
    }
}

std::string TimeUtil::format_hhmm(int hour, int minute) {
    char buf[8];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", hour, minute);
    return std::string(buf);
}

std::string TimeUtil::format_hms(int hour, int minute, int second) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", hour, minute, second);
    return std::string(buf);
}

} // namespace nap
