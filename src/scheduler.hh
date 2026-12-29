#pragma once

#include "utils.hh"

#include <ctime>
#include <string>
#include <vector>

namespace nap {

struct WakeConfig {
    bool enabled = false;
    std::time_t wake_time = 0;
    std::string wake_spec; // "HH:MM[:SS]" or "+duration"
};

// nap's cron jobs, and the suspend and wake actions they perform.
class Scheduler {
public:
    // Owner recorded for a wake set by `nap now`.
    static constexpr const char* kManualWakeOwner = "manual";

    struct Entry {
        std::string tag;
        std::string line;
    };

    struct QueueItem {
        std::size_t position = 0;
        std::time_t next_trigger = 0;
        Entry entry;
    };

    static bool schedule_once(std::time_t sleep_time,
                              const WakeConfig& wake,
                              std::string& tag,
                              std::string& error_out);

    static bool schedule_repeat(std::time_t first_sleep_time,
                                const WakeConfig& wake,
                                const std::string& cron_expr,
                                std::string& tag,
                                std::string& error_out);

    static bool schedule_date(DateSpec& date,
                              const WakeConfig& wake,
                              std::string& error_out);

    static bool check_immediate_conflicts(std::time_t now,
                                          const WakeConfig& wake,
                                          std::string& error_out);

    // Removes expired one-shot / single-date jobs while leaving recurring jobs intact,
    // then syncs the RTC wake alarm.
    static void reconcile_expired_one_shots(std::time_t now);

    // Adds the next scheduled wake to the pending ones and arms the earliest.
    static void sync_wake_alarm_to_next_occurrence(std::time_t now);

    // Arms the earliest wake in /var/lib/nap/wake.state, restoring it if the hardware alarm
    // was cleared (e.g. by firmware on an early resume).
    static bool ensure_pending_wake_armed(std::string& error_out);

    // Shared 15s resident notification -> Skip / Delay 5m / Proceed suspend flow.
    static bool prompt_and_suspend(const WakeConfig& wake,
                                   const std::string& remove_tag,
                                   std::string& error_out);

    static std::vector<Entry> list_entries(std::string& error_out);
    static std::vector<QueueItem> list_queue(std::time_t now, std::string& error_out);

    static bool install_block(const std::string& tag,
                              const std::string& line,
                              std::string& error_out);

    static bool remove_block(const std::string& tag, std::string& error_out);

    static std::string wake_spec(const std::string& line);

    static bool next_trigger_time(const std::string& line, std::time_t now, std::time_t& next_out);

    static std::string describe(const Entry& entry);

    static bool suspend(std::string& error_out);

    static bool set_wake_alarm(std::time_t wake_time, std::string& error_out);
    static bool set_wake_alarm(std::time_t wake_time,
                               const std::string& owner_tag,
                               std::string& error_out);
    static bool set_wake_alarm(std::time_t wake_time,
                               const std::string& owner_tag,
                               bool allow_replace,
                               std::string& error_out);
    static bool clear_wake_alarm(std::string& error_out);
};

} // namespace nap
