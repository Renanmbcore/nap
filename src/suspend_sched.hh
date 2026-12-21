#pragma once

#include <chrono>
#include <cstddef>
#include <ctime>
#include <string>
#include <vector>

namespace nap {

struct WakeConfig {
    bool enabled = false;
    std::time_t wake_time = 0;
    std::string wake_spec; // "HH:MM" or "HH:MM:SS"
};

class suspend_sched {
public:
    struct ScheduledEntry {
        std::string tag;
        std::string line;
    };

    enum class ConflictReason {
        Sleep,
        Wake,
        Both,
    };

    struct ConflictEntry {
        std::size_t id = 0;
        ScheduledEntry entry;
        ConflictReason reason = ConflictReason::Sleep;
    };

    static std::string binary_path();
    static std::vector<ScheduledEntry> list_entries(std::string& error_out);
    static bool install_block(const std::string& tag,
                              const std::string& line,
                              std::string& error_out);
    static bool remove_block(const std::string& tag, std::string& error_out);
    static bool remove_entry_by_index(std::size_t one_based_index, std::string& error_out);
    static bool next_trigger_time(const std::string& line,
                                  std::time_t now,
                                  std::time_t& next_out);
    static std::vector<ConflictEntry> find_conflicts(std::time_t target_sleep_time,
                                                     std::time_t target_wake_time,
                                                     std::time_t now,
                                                     long window_seconds,
                                                     std::string& error_out);
    static std::string format_entry(const ScheduledEntry& entry);

    static bool schedule_at(std::time_t sleep_time,
                            const WakeConfig& wake,
                            const std::string& tag_override,
                            std::string& error_out);
    static bool schedule_after(std::chrono::seconds delay,
                               const WakeConfig& wake,
                               std::string& error_out);
    static bool schedule_wake_only(std::time_t wake_time,
                                   const std::string& wake_spec,
                                   std::string& error_out);
    static bool schedule_repeat(std::time_t first_sleep_time,
                                const WakeConfig& wake,
                                const std::string& cron_expr,
                                const std::string& tag,
                                bool once,
                                std::string& error_out);
    static bool schedule_date(std::time_t first_sleep_time,
                              const WakeConfig& wake,
                              const std::string& cron_expr,
                              const std::string& tag,
                              bool single_day,
                              std::string& error_out);

    static bool run_now(const WakeConfig& wake, std::string& error_out);
    static bool set_rtc_wake(std::time_t wake_time, std::string& error_out);
};

} // namespace nap
