#include "rtc_wake.hh"      // RtcWake class for setting RTC wake alarms
#include "suspend_sched.hh" // Scheduler class and Scheduler::help()
#include "time_util.hh"     // TimeUtil parsing and formatting helpers

#include <ctime>    // std::time and std::time_t for target timestamp calculation
#include <iostream> // std::cout and std::cerr for CLI messages
#include <string>   // std::string for CLI arguments

int main(int argc, char* argv[]) {
    using suspend_sched::Scheduler;
    using suspend_sched::TimeUtil;

    if (argc < 2) {
        Scheduler::help();
        return 1;
    }

    std::string command_arg = argv[1];
    Scheduler scheduler;

    if (command_arg == "-c" || command_arg == "--cancel") {
        scheduler.cancel();
        return 0;
    }
    if (command_arg == "-s" || command_arg == "--status") {
        scheduler.status();
        return 0;
    }
    if (command_arg == "-h" || command_arg == "--help") {
        Scheduler::help();
        return 0;
    }

    std::time_t current_time = std::time(nullptr);
    std::time_t suspend_timestamp = 0;
    if (!TimeUtil::parse_shutdown_time(command_arg, current_time, suspend_timestamp)) {
        std::cerr << "Invalid suspend time format!\n"
                  << "Use: now, +m/m, hh:mm[:ss], s/m/h\n";
        return 1;
    }

    if (argc == 2) {
        scheduler.schedule_at(suspend_timestamp);
        return 0;
    }

    std::string option_arg = argv[2];
    if (option_arg != "--wake" && option_arg != "-w") {
        std::cerr << "Unknown argument: " << option_arg << "\n";
        Scheduler::help();
        return 1;
    }
    if (argc < 4) {
        std::cerr << "Missing time argument for " << option_arg << "\n"
                  << "Use: nap <time> --wake <+m/m | hh:mm[:ss] | s/m/h>\n";
        return 1;
    }
    if (argc > 4) {
        std::cerr << "Unknown argument: " << argv[4] << "\n";
        Scheduler::help();
        return 1;
    }

    std::string wake_arg = argv[3];
    long long wake_delay_seconds = 0;
    std::time_t wake_timestamp = 0;

    if (TimeUtil::is_relative_duration(wake_arg)) {
        if (!TimeUtil::parse_duration_seconds(wake_arg, wake_delay_seconds) || wake_delay_seconds <= 0) {
            std::cerr << "Invalid wake duration format!\n"
                      << "Use: +m/m, hh:mm[:ss], s/m/h\n";
            return 1;
        }
        scheduler.schedule_at(suspend_timestamp, wake_delay_seconds, 0);
        return 0;
    }

    if (!TimeUtil::parse_shutdown_time(wake_arg, suspend_timestamp, wake_timestamp)) {
        std::cerr << "Invalid wake time format!\n"
                  << "Use: +m/m, hh:mm[:ss], s/m/h\n";
        return 1;
    }

    if (wake_timestamp <= suspend_timestamp) {
        std::cerr << "Error: Wake time (" << TimeUtil::format_time(wake_timestamp)
                  << ") must be after the shutdown/suspend time ("
                  << TimeUtil::format_time(suspend_timestamp) << ").\n";
        return 1;
    }

    scheduler.schedule_at(suspend_timestamp, 0, wake_timestamp);
    return 0;
}
