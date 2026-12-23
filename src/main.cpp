#include "commands.hh"
#include "console.hh"

#include <algorithm>
#include <string>
#include <unistd.h>
#include <vector>

namespace nap {
namespace {

bool is_verbose_flag(const std::string& arg) {
    return arg == "-v" || arg == "--verbose";
}

bool is_yes_flag(const std::string& arg) {
    return arg == "-y" || arg == "--yes";
}

bool is_help_flag(const std::string& arg) {
    return arg == "-h" || arg == "--help";
}

bool is_value_option(const std::string& arg) {
    return arg == "-w" || arg == "--wake" || arg == "--repeat" || arg == "--date";
}

bool is_command_or_option(const std::string& arg) {
    return arg == "list" || arg == "cancel" || (!arg.empty() && arg[0] == '-');
}

// The topic is what precedes the help flag, or else what follows it.
std::string help_topic(const std::vector<std::string>& args, std::size_t help_index) {
    for (std::size_t i = help_index; i > 0; --i) {
        const std::string& token = args[i - 1];
        if (is_help_flag(token)) {
            continue;
        }
        // For "--repeat daily -h" the topic is the option, not its value.
        if (!is_command_or_option(token) && i >= 2 && is_value_option(args[i - 2])) {
            return args[i - 2];
        }
        return token;
    }

    for (std::size_t i = help_index + 1; i < args.size(); ++i) {
        if (!is_help_flag(args[i])) {
            return args[i];
        }
    }
    return {};
}

// Removes every argument the predicate matches and reports whether there was one.
bool take_flag(std::vector<std::string>& args, bool (*is_flag)(const std::string&)) {
    const auto first_removed = std::remove_if(args.begin(), args.end(), is_flag);
    const bool found = first_removed != args.end();
    args.erase(first_removed, args.end());
    return found;
}

// Flags that apply to every command and may appear anywhere.
void apply_global_flags(std::vector<std::string>& args) {
    Console::set_verbose(take_flag(args, is_verbose_flag));
    Console::set_assume_yes(take_flag(args, is_yes_flag));
}

int run(const std::vector<std::string>& args) {
    const std::string& command = args[0];

    if (command == "list" || command == "-s" || command == "--status") {
        return Commands::list();
    }
    if (command == "cancel" || command == "-c" || command == "--cancel") {
        return Commands::cancel(args);
    }
    if (command == "--cron-remove") {
        return Commands::remove_finished(args);
    }
    if (!command.empty() && command[0] == '-') {
        Console::error("unknown option: " + command);
        return 1;
    }
    return Commands::schedule(args);
}

} // namespace
} // namespace nap

int main(int argc, char* argv[]) {
    // The wake alarm, suspending from cron and root's crontab all need root.
    if (::geteuid() != 0) {
        nap::Console::error("Nap requires sudo.");
        return 1;
    }

    std::vector<std::string> args(argv + (argc > 0 ? 1 : 0), argv + argc);
    nap::apply_global_flags(args);

    if (args.empty()) {
        nap::Commands::help_overview();
        return 0;
    }

    const auto help = std::find_if(args.begin(), args.end(), nap::is_help_flag);
    if (help != args.end()) {
        const auto help_index = static_cast<std::size_t>(help - args.begin());
        nap::Commands::help(nap::help_topic(args, help_index));
        return 0;
    }

    return nap::run(args);
}
