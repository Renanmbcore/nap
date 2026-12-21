#include "logger.hh"

#include <iostream>
#include <unistd.h>

namespace nap {

bool Log::verbose_enabled_ = false;

void Log::set_verbose(bool enabled) {
    verbose_enabled_ = enabled;
}

bool Log::is_verbose() {
    return verbose_enabled_;
}

void Log::verbose(const std::string& msg) {
    if (!verbose_enabled_) {
        return;
    }
    if (::isatty(STDERR_FILENO) != 0) {
        std::cerr << "\033[2;36mverbose: " << msg << "\033[0m\n";
    } else {
        std::cerr << "verbose: " << msg << '\n';
    }
}

void Log::info(const std::string& msg) {
    std::cout << msg << '\n';
}

void Log::success(const std::string& msg) {
    if (::isatty(STDOUT_FILENO) != 0) {
        std::cout << "\033[32m" << msg << "\033[0m\n";
    } else {
        std::cout << msg << '\n';
    }
}

void Log::warning(const std::string& msg) {
    if (::isatty(STDERR_FILENO) != 0) {
        std::cerr << "\033[1;33m" << msg << "\033[0m\n";
    } else {
        std::cerr << msg << '\n';
    }
}

void Log::error(const std::string& msg) {
    if (::isatty(STDERR_FILENO) != 0) {
        std::cerr << "\033[1;31m" << msg << "\033[0m\n";
    } else {
        std::cerr << msg << '\n';
    }
}

} // namespace nap
