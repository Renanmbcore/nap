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

    std::string param = argv[1];
    Scheduler scheduler;

    if (param == "-c" || param == "--cancel") {
        scheduler.cancel();
        return 0;
    }
    if (param == "-s" || param == "--status") {
        scheduler.status();
        return 0;
    }
    if (param == "-h" || param == "--help") {
        Scheduler::help();
        return 0;
    }

    if (argc > 2) {
        std::cerr << "Unknown argument: " << argv[2] << "\n";
        Scheduler::help();
        return 1;
    }

    std::time_t now = std::time(nullptr);
    std::time_t suspend_epoch = 0;
    if (!TimeUtil::parse_shutdown_time(param, now, suspend_epoch)) {
        std::cerr << "Invalid time format!\n"
                  << "Use: now, +m/m, hh:mm[:ss], s/m/h\n";
        return 1;
    }

    scheduler.schedule_at(suspend_epoch);
    return 0;
}
