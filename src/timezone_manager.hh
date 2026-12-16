#ifndef TIMEZONE_MANAGER_HH
#define TIMEZONE_MANAGER_HH

#include <ctime>  // std::time_t, std::tm
#include <string> // std::string

namespace suspend_sched {

enum class RtcClockMode {
    Utc,
    Local
};

class TimezoneManager {
public:
    static constexpr const char* kDefaultAdjtimePath = "/etc/adjtime";

    explicit TimezoneManager(std::string adjtime_path = kDefaultAdjtimePath);

    // Devolve o nome do fuso horário ativo do utilizador ("TZ", "/etc/timezone" ou "system").
    std::string active_user_timezone() const;

    // Formata um timestamp no fuso horário local do utilizador ("YYYY-MM-DD HH:MM:SS").
    std::string format_user_time(std::time_t timestamp) const;

    // Formata um offset UTC em segundos (ex.: -10800) como "+/-HH:MM" (ex.: "-03:00").
    static std::string format_utc_offset(long offset_seconds);

    // Deteta se o RTC de hardware está configurado em UTC ou hora local.
    RtcClockMode detect_rtc_clock_mode(RtcClockMode fallback_mode = RtcClockMode::Utc) const;

    // Converte `timestamp` para `std::tm` de acordo com o modo do relógio RTC.
    bool to_rtc_tm(std::time_t timestamp, RtcClockMode mode, std::tm& out_tm) const;

    // Deteta automaticamente o modo do RTC e converte `timestamp` para `std::tm`.
    bool to_rtc_tm(std::time_t timestamp, std::tm& out_tm) const;

    // Converte `timestamp` para `std::tm` no fuso horário local do utilizador.
    bool to_user_local_tm(std::time_t timestamp, std::tm& out_tm) const;

    // Converte `timestamp` para `std::tm` em UTC.
    bool to_utc_tm(std::time_t timestamp, std::tm& out_tm) const;

    // Devolve o offset atual em relação ao UTC (em segundos) para `reference_time`.
    long current_utc_offset_seconds(std::time_t reference_time) const;

    // Resolve uma hora local desdobrada (`std::tm`) do utilizador para `std::time_t`.
    bool resolve_user_local_time(std::tm& local_tm, std::time_t& out_epoch) const;

private:
    std::string adjtime_path_;
};

} // namespace suspend_sched

#endif // TIMEZONE_MANAGER_HH
