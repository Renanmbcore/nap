#pragma once

#include <string>

namespace nap {

class DbusSuspend {
public:
    static bool suspend(std::string& error_out);
};

} // namespace nap
