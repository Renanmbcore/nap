#include "console.hh"

#include "utils.hh"

#include <iostream>
#include <unistd.h>

namespace nap {

namespace {

constexpr const char* kDimCyan = "\033[2;36m";
constexpr const char* kGreen = "\033[32m";
constexpr const char* kBoldYellow = "\033[1;33m";
constexpr const char* kBoldRed = "\033[1;31m";
constexpr const char* kReset = "\033[0m";

// Colors the line only when the destination is a terminal.
void write_line(std::ostream& stream, int fd, const char* color, const std::string& text) {
    if (::isatty(fd) != 0) {
        stream << color << text << kReset << '\n';
    } else {
        stream << text << '\n';
    }
}

} // namespace

bool Console::verbose_enabled_ = false;

void Console::set_verbose(bool enabled) {
    verbose_enabled_ = enabled;
}

bool Console::is_verbose() {
    return verbose_enabled_;
}

void Console::verbose(const std::string& msg) {
    if (verbose_enabled_) {
        write_line(std::cerr, STDERR_FILENO, kDimCyan, "verbose: " + msg);
    }
}

void Console::info(const std::string& msg) {
    std::cout << msg << '\n';
}

void Console::success(const std::string& msg) {
    write_line(std::cout, STDOUT_FILENO, kGreen, msg);
}

void Console::warning(const std::string& msg) {
    write_line(std::cerr, STDERR_FILENO, kBoldYellow, msg);
}

void Console::error(const std::string& msg) {
    write_line(std::cerr, STDERR_FILENO, kBoldRed, msg);
}

bool Console::assume_yes_ = false;

void Console::set_assume_yes(bool enabled) {
    assume_yes_ = enabled;
}

bool Console::confirm(const std::string& question) {
    if (assume_yes_) {
        return true;
    }
    std::cout << question << "? [y/N]: " << std::flush;
    std::string reply;
    if (!std::getline(std::cin, reply)) {
        std::cout << '\n';
        return false;
    }
    const std::string answer = Utils::to_lower(reply);
    return answer == "y" || answer == "yes";
}

} // namespace nap
