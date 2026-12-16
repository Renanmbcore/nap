#include "suspend_sched.hh" // Scheduler class and Scheduler::help()
#include "time_util.hh"     // TimeUtil::parse_shutdown_time()

#include <ctime>    // std::time and std::time_t for target timestamp calculation
#include <iostream> // std::cerr for invalid argument messages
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

    if (argc > 2) {
        std::cerr << "Unknown argument: " << argv[2] << "\n";
        Scheduler::help();
        return 1;
    }

    std::time_t current_time = std::time(nullptr);
    std::time_t suspend_timestamp = 0;
    if (!TimeUtil::parse_shutdown_time(command_arg, current_time, suspend_timestamp)) {
        std::cerr << "Invalid time format!\n"
                  << "Use: now, +m/m, hh:mm[:ss], s/m/h\n";
        return 1;
    }

    scheduler.schedule_at(suspend_timestamp);
    return 0;
}
