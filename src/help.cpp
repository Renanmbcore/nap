#include "help.hh"

#include <iostream>
#include <string>

namespace nap {

void Help::show_full() {
    std::cout
        << "nap - schedule system suspend with optional RTC wake\n\n"
        << "Usage:\n"
        << "  nap <time> [options]\n"
        << "  nap list | -s | --status\n"
        << "  nap cancel [id|all [-y]] | -c [id|all [-y]] | --cancel [id|all [-y]]\n\n"
        << "Time formats:\n"
        << "  now                    Suspend immediately\n"
        << "  +<n>[s|m|h]            Relative duration (leading + required; bare number = seconds)\n"
        << "  HH:MM[:SS]             Next occurrence of clock time\n\n"
        << "Options:\n"
        << "  -w, --wake <waketime>  Schedule RTC wake (HH:MM[:SS] or +duration, min 60s after suspend)\n"
        << "  --repeat <pattern>     Recurring suspend (requires HH:MM[:SS], cannot use with --date)\n"
        << "  --date <date|range>    Specific date or range (requires HH:MM[:SS], cannot use with --repeat)\n"
        << "  -v, --verbose          Enable verbose debug logging\n"
        << "  -h, --help             Show this help message (use nap <option> --help for details)\n";
}

void Help::show_short() {
    std::cout
        << "Usage: nap <time> [-w <waketime>] [--repeat <pattern> | --date <date|range>] [-v]\n"
        << "       nap list|-s|--status | nap cancel|-c|--cancel [id|all [-y]] | nap -h|--help\n";
}

void Help::show(const std::string& topic) {
    if (topic == "-w" || topic == "--wake" || topic == "wake") {
        std::cout << "--wake, -w <waketime>\n"
                  << "  Schedule an RTC wake alarm after suspend.\n"
                  << "  Formats: HH:MM[:SS], +s/+m/+h, +seconds (counted from suspend time).\n"
                  << "  Must be at least 60 seconds after the suspend trigger.\n";
    } else if (topic == "--repeat" || topic == "repeat") {
        std::cout << "--repeat <pattern>\n"
                  << "  Requires full clock-time format (HH:MM or HH:MM:SS).\n"
                  << "  Cannot be combined with --date.\n"
                  << "  Schedule a recurring suspend.\n";
    } else if (topic == "--date" || topic == "date") {
        std::cout << "--date <date|range>\n"
                  << "  Requires full clock-time format (HH:MM or HH:MM:SS).\n"
                  << "  Cannot be combined with --repeat.\n"
                  << "  Schedule suspend on a specific date or date range.\n"
                  << "  Formats: YYYY-MM-DD, YYYY/MM/DD, start..end, start to end\n";
    } else if (topic == "-v" || topic == "--verbose" || topic == "verbose") {
        std::cout << "--verbose, -v\n"
                  << "  Print step-by-step diagnostic logs during execution.\n";
    } else if (topic == "list" || topic == "-s" || topic == "--status" || topic == "status") {
        std::cout << "nap list | -s | --status\n"
                  << "  Show scheduled nap suspend jobs.\n";
    } else if (topic == "cancel" || topic == "-c" || topic == "--cancel") {
        std::cout << "nap cancel [id|all [-y]] | -c [id|all [-y]] | --cancel [id|all [-y]]\n"
                  << "  Without arguments, prompts to cancel the closest upcoming job.\n"
                  << "  Cancel a specific scheduled job by ID, or cancel all jobs (use -y to skip prompt).\n";
    } else {
        show_full();
    }
}

} // namespace nap
