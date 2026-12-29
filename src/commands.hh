#pragma once

#include <string>
#include <vector>

namespace nap {

// The subcommands and help of nap.
class Commands {
public:
    static int list();
    // Used by cron lines to delete a one-shot job after it has run.
    static int remove_finished(const std::vector<std::string>& args);
    // Internal hook invoked by cron to show a 15s resident prompt before suspending.
    static int notify_suspend(const std::vector<std::string>& args);
    static int cancel(const std::vector<std::string>& args);
    static int schedule(const std::vector<std::string>& args);
    static int watch();

    // Prints help for one topic, or the full help if the topic is unknown.
    static void help(const std::string& topic);
    static void help_overview();
};

} // namespace nap
