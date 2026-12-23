#pragma once

#include <string>

namespace nap {

// Terminal output and confirmation prompts.
class Console {
public:
    static void set_verbose(bool enabled);
    static bool is_verbose();

    static void verbose(const std::string& msg);
    static void info(const std::string& msg);
    static void success(const std::string& msg);
    static void warning(const std::string& msg);
    static void error(const std::string& msg);

    // Makes every later question answer itself with yes (-y, --yes).
    static void set_assume_yes(bool enabled);

    // Asks a yes/no question. Anything but "y" or "yes", including end of input, means no.
    static bool confirm(const std::string& question);

private:
    static bool verbose_enabled_;
    static bool assume_yes_;
};

} // namespace nap
