#include "timezone_manager.hh"

#include <cstring>
#include <utility>

namespace nap {

TimezoneManager::TimezoneManager(std::string timezone_id)
    : timezone_id_(std::move(timezone_id)) {}

const std::string& TimezoneManager::timezone_id() const noexcept {
    return timezone_id_;
}

bool TimezoneManager::to_user_local_tm(std::time_t timestamp, std::tm& out_tm) const {
    std::memset(&out_tm, 0, sizeof(out_tm));
    return ::localtime_r(&timestamp, &out_tm) != nullptr;
}

bool TimezoneManager::resolve_user_local_time(std::tm local_tm, std::time_t& out_epoch) const {
    local_tm.tm_isdst = -1;
    const std::time_t resolved = std::mktime(&local_tm);
    if (resolved == static_cast<std::time_t>(-1)) {
        return false;
    }
    out_epoch = resolved;
    return true;
}

bool TimezoneManager::resolve_next_clock_time(int hour,
                                              int minute,
                                              int second,
                                              std::time_t reference_time,
                                              std::time_t& out_epoch) const {
    std::tm tm_candidate{};
    if (!to_user_local_tm(reference_time, tm_candidate)) {
        return false;
    }

    tm_candidate.tm_hour = hour;
    tm_candidate.tm_min = minute;
    tm_candidate.tm_sec = second;
    tm_candidate.tm_isdst = -1;

    std::time_t candidate = 0;
    if (!resolve_user_local_time(tm_candidate, candidate)) {
        return false;
    }

    if (candidate <= reference_time) {
        tm_candidate.tm_mday += 1;
        tm_candidate.tm_isdst = -1;
        if (!resolve_user_local_time(tm_candidate, candidate)) {
            return false;
        }
    }

    out_epoch = candidate;
    return true;
}

} // namespace nap
