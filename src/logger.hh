#pragma once

#include <string>

namespace nap {

class Log {
public:
    static void set_verbose(bool enabled);
    static bool is_verbose();

    static void verbose(const std::string& msg);
    static void info(const std::string& msg);
    static void success(const std::string& msg);
    static void warning(const std::string& msg);
    static void error(const std::string& msg);

private:
    static bool verbose_enabled_;
};

} // namespace nap
