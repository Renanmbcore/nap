#include "timezone_manager.hh" // TimezoneManager class declaration

#include <cstdio>  // std::snprintf
#include <cstdlib> // std::getenv
#include <fstream> // std::ifstream
#include <iomanip> // std::put_time
#include <sstream> // std::istringstream, std::ostringstream
#include <string>  // std::string, std::getline

namespace suspend_sched {

TimezoneManager::TimezoneManager(std::string adjtime_path)
    : adjtime_path_(std::move(adjtime_path)) {}

std::string TimezoneManager::active_user_timezone() const {
    const char* tz_env = std::getenv("TZ");
    if (tz_env != nullptr && tz_env[0] != '\0') {
        return std::string(tz_env);
    }

    std::ifstream tz_file("/etc/timezone");
    if (tz_file.is_open()) {
        std::string tz_name;
        if (std::getline(tz_file, tz_name) && !tz_name.empty()) {
            return tz_name;
        }
    }

    return "system";
}

std::string TimezoneManager::format_user_time(std::time_t timestamp) const {
    std::tm local_tm{};
    if (!to_user_local_tm(timestamp, local_tm)) {
        return {};
    }
    std::ostringstream oss;
    oss << std::put_time(&local_tm, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

std::string TimezoneManager::format_utc_offset(long offset_seconds) {
    char sign = (offset_seconds < 0) ? '-' : '+';
    unsigned long long abs_sec = (offset_seconds < 0)
        ? static_cast<unsigned long long>(-(offset_seconds + 1)) + 1ULL
        : static_cast<unsigned long long>(offset_seconds);

    unsigned long long total_minutes = abs_sec / 60ULL;
    unsigned long long hours = total_minutes / 60ULL;
    unsigned long long minutes = total_minutes % 60ULL;

    if (hours > 99ULL) {
        hours = 99ULL;
    }

    char buf[16];
    std::snprintf(buf, sizeof(buf), "%c%02llu:%02llu", sign, hours, minutes);
    return std::string(buf);
}

RtcClockMode TimezoneManager::detect_rtc_clock_mode(RtcClockMode fallback_mode) const {
    std::ifstream adjtime_stream(adjtime_path_);
    if (!adjtime_stream.is_open()) {
        return fallback_mode;
    }

    std::string line;
    std::string third_line;
    int line_number = 0;
    while (std::getline(adjtime_stream, line)) {
        ++line_number;
        if (line_number == 3) {
            third_line = line;
            break;
        }
    }

    std::istringstream iss(third_line);
    std::string mode_token;
    if (!(iss >> mode_token)) {
        return fallback_mode;
    }

    if (mode_token == "LOCAL") {
        return RtcClockMode::Local;
    }
    if (mode_token == "UTC") {
        return RtcClockMode::Utc;
    }

    return fallback_mode;
}

bool TimezoneManager::to_rtc_tm(std::time_t timestamp, RtcClockMode mode, std::tm& out_tm) const {
    if (mode == RtcClockMode::Local) {
        return to_user_local_tm(timestamp, out_tm);
    }
    return to_utc_tm(timestamp, out_tm);
}

bool TimezoneManager::to_rtc_tm(std::time_t timestamp, std::tm& out_tm) const {
    return to_rtc_tm(timestamp, detect_rtc_clock_mode(), out_tm);
}

bool TimezoneManager::to_user_local_tm(std::time_t timestamp, std::tm& out_tm) const {
    return localtime_r(&timestamp, &out_tm) != nullptr;
}

bool TimezoneManager::to_utc_tm(std::time_t timestamp, std::tm& out_tm) const {
    return gmtime_r(&timestamp, &out_tm) != nullptr;
}

long TimezoneManager::current_utc_offset_seconds(std::time_t reference_time) const {
    std::tm local_tm{};
    std::tm utc_tm{};
    if (!to_user_local_tm(reference_time, local_tm) || !to_utc_tm(reference_time, utc_tm)) {
        return 0;
    }

#if defined(_BSD_SOURCE) || defined(_SVID_SOURCE) || defined(__GLIBC__)
    std::tm local_copy = local_tm;
    local_copy.tm_isdst = -1;
    std::time_t local_as_epoch_if_utc = timegm(&local_copy);
    if (local_as_epoch_if_utc != static_cast<std::time_t>(-1)) {
        return static_cast<long>(local_as_epoch_if_utc - reference_time);
    }
#endif
    return 0;
}

bool TimezoneManager::resolve_user_local_time(std::tm& local_tm, std::time_t& out_epoch) const {
    local_tm.tm_isdst = -1;
    std::time_t resolved = std::mktime(&local_tm);
    if (resolved == static_cast<std::time_t>(-1)) {
        return false;
    }
    out_epoch = resolved;
    return true;
}

} // namespace suspend_sched
