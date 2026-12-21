#ifndef HELP_HH
#define HELP_HH

#include <string>

namespace nap {

class Help {
public:
    static void show(const std::string& topic);
    static void show_full();
    static void show_short();
};

} // namespace nap

#endif // HELP_HH
