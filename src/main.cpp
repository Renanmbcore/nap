#include "commands.hh"
#include "console.hh"
#include "notifier.hh"

#include <cstddef>
#include <string>
#include <unistd.h>
#include <vector>

namespace nap {
namespace {

struct ParsedArgs {
    bool verbose = false;
    bool yes = false;
    bool help = false;
    bool list = false;
    bool nowall = false;
    bool watch = false;
    std::string help_topic;
    std::string command; // "list", "cancel", "--cron-remove", "--notify-suspend", or empty
    std::vector<std::string> positionals;
};

bool takes_value_long(const std::string& name) {
    return name == "wake" || name == "repeat" || name == "date" || name == "tag" || name == "at";
}

bool takes_value_short(char opt) {
    return opt == 'w';
}

bool parse_posix_args(const std::vector<std::string>& raw,
                      ParsedArgs& out,
                      std::string& error_out) {
    bool end_of_options = false;

    for (std::size_t i = 0; i < raw.size(); ++i) {
        const std::string& arg = raw[i];

        if (end_of_options || arg == "-" || arg.empty() || arg[0] != '-') {
            if (out.command.empty() && out.positionals.empty() &&
                (arg == "list" || arg == "cancel" || arg == "--cron-remove" || arg == "--notify-suspend")) {
                out.command = arg;
            } else {
                out.positionals.push_back(arg);
            }
            continue;
        }

        if (arg == "--") {
            end_of_options = true;
            continue;
        }

        if (arg.rfind("--", 0) == 0) {
            const std::size_t eq = arg.find('=');
            const std::string name = eq == std::string::npos ? arg.substr(2) : arg.substr(2, eq - 2);
            const bool has_inline_val = eq != std::string::npos;
            std::string val = has_inline_val ? arg.substr(eq + 1) : std::string();

            if (name == "verbose") {
                out.verbose = true;
            } else if (name == "yes") {
                out.yes = true;
            } else if (name == "nowall") {
                out.nowall = true;
            } else if (name == "watch") {
                out.watch = true;
                if (out.help && out.help_topic.empty()) {
                    out.help_topic = "--watch";
                }
            } else if (name == "help") {
                out.help = true;
                if (out.help_topic.empty() && !out.positionals.empty()) {
                    out.help_topic = out.positionals.back();
                }
            } else if (name == "list" || name == "status") {
                out.list = true;
                if (out.help && out.help_topic.empty()) {
                    out.help_topic = "--list";
                }
            } else if (name == "cancel") {
                out.command = "cancel";
            } else if (takes_value_long(name)) {
                if (!has_inline_val) {
                    if (i + 1 >= raw.size()) {
                        error_out = "--" + name + " requires an argument.";
                        return false;
                    }
                    val = raw[++i];
                }
                if (out.help && out.help_topic.empty()) {
                    out.help_topic = "--" + name;
                }
                out.positionals.push_back("--" + name);
                out.positionals.push_back(val);
                while (name == "repeat" && i + 1 < raw.size() && !val.empty() &&
                       val.back() == ',' && !raw[i + 1].empty() && raw[i + 1][0] != '-') {
                    val = raw[++i];
                    out.positionals.push_back(val);
                }
            } else if (name == "cron-remove") {
                out.command = "--cron-remove";
            } else if (name == "notify-suspend") {
                out.command = "--notify-suspend";
            } else {
                error_out = "unknown option: --" + name;
                return false;
            }
            continue;
        }

        for (std::size_t j = 1; j < arg.size(); ++j) {
            const char opt = arg[j];
            if (opt == 'v') {
                out.verbose = true;
            } else if (opt == 'y') {
                out.yes = true;
            } else if (opt == 'h') {
                out.help = true;
                if (out.help_topic.empty() && !out.positionals.empty()) {
                    out.help_topic = out.positionals.back();
                }
            } else if (opt == 'l' || opt == 's') {
                out.list = true;
                if (out.help && out.help_topic.empty()) {
                    out.help_topic = "-l";
                }
            } else if (opt == 'c') {
                out.command = "cancel";
            } else if (takes_value_short(opt)) {
                std::string val;
                if (j + 1 < arg.size()) {
                    val = arg.substr(j + 1);
                    j = arg.size();
                } else {
                    if (i + 1 >= raw.size()) {
                        error_out = std::string("-") + opt + " requires an argument.";
                        return false;
                    }
                    val = raw[++i];
                }
                if (out.help && out.help_topic.empty()) {
                    out.help_topic = "-w";
                }
                out.positionals.push_back("-" + std::string(1, opt));
                out.positionals.push_back(val);
            } else {
                error_out = std::string("unknown option: -") + opt;
                return false;
            }
        }
    }

    return true;
}

} // namespace
} // namespace nap

int main(int argc, char* argv[]) {
    if (::geteuid() != 0) {
        nap::Console::error("Nap requires sudo.");
        return 1;
    }

    std::vector<std::string> raw(argv + (argc > 0 ? 1 : 0), argv + argc);
    if (raw.empty()) {
        nap::Commands::help_overview();
        return 0;
    }

    nap::ParsedArgs parsed;
    std::string error;
    if (!nap::parse_posix_args(raw, parsed, error)) {
        nap::Console::error(error);
        return 1;
    }

    nap::Console::set_verbose(parsed.verbose);
    nap::Console::set_assume_yes(parsed.yes);
    nap::Notifier::set_nowall(parsed.nowall);

    if (parsed.help) {
        nap::Commands::help(parsed.help_topic);
        return 0;
    }

    if (parsed.watch) {
        return nap::Commands::watch();
    }

    if (parsed.list || parsed.command == "list") {
        return nap::Commands::list();
    }
    if (parsed.command == "cancel") {
        std::vector<std::string> cancel_args = {"cancel"};
        cancel_args.insert(cancel_args.end(), parsed.positionals.begin(), parsed.positionals.end());
        return nap::Commands::cancel(cancel_args);
    }
    if (parsed.command == "--cron-remove") {
        std::vector<std::string> rm_args = {"--cron-remove"};
        rm_args.insert(rm_args.end(), parsed.positionals.begin(), parsed.positionals.end());
        return nap::Commands::remove_finished(rm_args);
    }
    if (parsed.command == "--notify-suspend") {
        std::vector<std::string> notify_args = {"--notify-suspend"};
        notify_args.insert(notify_args.end(), parsed.positionals.begin(), parsed.positionals.end());
        return nap::Commands::notify_suspend(notify_args);
    }

    if (parsed.positionals.empty()) {
        nap::Commands::help_overview();
        return 0;
    }
    return nap::Commands::schedule(parsed.positionals);
}
