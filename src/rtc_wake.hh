#pragma once

#include <ctime>
#include <string>

namespace nap {

class RtcWake {
public:
    static bool set_alarm(std::time_t wake_time, std::string& error_out);
    static bool clear_alarm(std::string& error_out);
};

} // namespace nap
