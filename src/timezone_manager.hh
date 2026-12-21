#pragma once

#include <ctime>
#include <string>

namespace nap {

class TimezoneManager {
public:
    TimezoneManager() = default;
    explicit TimezoneManager(std::string timezone_id);

    const std::string& timezone_id() const noexcept;

    bool to_user_local_tm(std::time_t timestamp, std::tm& out_tm) const;
    bool resolve_user_local_time(std::tm local_tm, std::time_t& out_epoch) const;

    bool resolve_next_clock_time(int hour,
                                 int minute,
                                 int second,
                                 std::time_t reference_time,
                                 std::time_t& out_epoch) const;

private:
    std::string timezone_id_;
};

} // namespace nap
