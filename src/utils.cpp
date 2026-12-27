#include "utils.hh"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <sys/wait.h>
#include <vector>

namespace nap {

namespace {

bool is_space(unsigned char ch) {
    return std::isspace(ch) != 0;
}

} // namespace

std::string Utils::trim(const std::string& text) {
    const auto first = std::find_if_not(text.begin(), text.end(), is_space);
    const auto last = std::find_if_not(text.rbegin(), text.rend(), is_space).base();
    return first < last ? std::string(first, last) : std::string();
}

std::string Utils::to_lower(std::string text) {
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

bool Utils::is_all_digits(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char ch) {
        return std::isdigit(ch) != 0;
    });
}

bool Utils::starts_with(const std::string& text, const std::string& prefix) {
    return text.rfind(prefix, 0) == 0;
}

namespace {

int exit_code_of(int status) {
    return (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
}

} // namespace

std::string Utils::shell_quote(const std::string& text) {
    std::string quoted = "'";
    for (char ch : text) {
        if (ch == '\'') {
            quoted += "'\\''";
        } else {
            quoted += ch;
        }
    }
    quoted += "'";
    return quoted;
}

bool Utils::command_succeeds(const std::string& command) {
    return exit_code_of(std::system(command.c_str())) == 0;
}

std::string Utils::capture_output(const std::string& command, int& exit_code) {
    exit_code = -1;
    FILE* pipe = ::popen(command.c_str(), "r");
    if (pipe == nullptr) {
        return {};
    }

    std::string output;
    char buffer[4096];
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        output.append(buffer);
    }

    exit_code = exit_code_of(::pclose(pipe));
    return output;
}

bool Utils::pipe_to(const std::string& command, const std::string& input, bool& succeeded) {
    succeeded = false;
    FILE* pipe = ::popen(command.c_str(), "w");
    if (pipe == nullptr) {
        return false;
    }

    const std::size_t written = std::fwrite(input.data(), 1, input.size(), pipe);
    const bool exited_cleanly = exit_code_of(::pclose(pipe)) == 0;
    succeeded = exited_cleanly && written == input.size();
    return true;
}

namespace {

constexpr long long kSecondsPerMinute = 60;
constexpr long long kSecondsPerHour = 3600;

// Returns 0 for characters that are not a duration unit.
long long unit_multiplier(char unit) {
    switch (std::tolower(static_cast<unsigned char>(unit))) {
    case 's': return 1;
    case 'm': return kSecondsPerMinute;
    case 'h': return kSecondsPerHour;
    default: return 0;
    }
}

// Parses "90", "90s", "5m" or "2h"; a bare number means seconds.
bool parse_duration_token(const std::string& token, long long& seconds_out) {
    if (token.empty()) {
        return false;
    }

    long long multiplier = unit_multiplier(token.back());
    std::string digits = token;
    if (multiplier == 0) {
        multiplier = 1;
    } else {
        digits.pop_back();
    }

    if (!Utils::is_all_digits(digits)) {
        return false;
    }

    try {
        seconds_out = std::stoll(digits) * multiplier;
        return true;
    } catch (...) {
        return false;
    }
}

// Parses a sum of unit-suffixed parts such as "1h30m".
bool parse_compound_duration(const std::string& text, long long& seconds_out) {
    long long total_seconds = 0;
    std::size_t pos = 0;
    while (pos < text.size()) {
        const std::size_t number_start = pos;
        while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos])) != 0) {
            ++pos;
        }
        const bool has_number = pos > number_start;
        if (!has_number || pos >= text.size() || unit_multiplier(text[pos]) == 0) {
            return false;
        }
        ++pos;

        long long part_seconds = 0;
        if (!parse_duration_token(text.substr(number_start, pos - number_start), part_seconds)) {
            return false;
        }
        total_seconds += part_seconds;
    }

    seconds_out = total_seconds;
    return true;
}

bool has_letter(const std::string& text) {
    return std::any_of(text.begin(), text.end(), [](unsigned char ch) {
        return std::isalpha(ch) != 0;
    });
}

} // namespace

bool Utils::parse_duration_seconds(const std::string& duration_arg, long long& seconds_out) {
    if (duration_arg.size() < 2 || duration_arg[0] != '+') {
        return false;
    }

    const std::string body = duration_arg.substr(1);
    return has_letter(body) ? parse_compound_duration(body, seconds_out)
                            : parse_duration_token(body, seconds_out);
}

bool Utils::is_relative_duration(const std::string& time_arg) {
    long long ignored = 0;
    return parse_duration_seconds(time_arg, ignored);
}

bool Utils::parse_clock_time(const std::string& time_arg, ParsedClockTime& out) {
    const std::size_t first_colon = time_arg.find(':');
    if (first_colon == std::string::npos) {
        return false;
    }

    const std::size_t second_colon = time_arg.find(':', first_colon + 1);
    const bool has_seconds = second_colon != std::string::npos;

    const std::string hour_text = time_arg.substr(0, first_colon);
    const std::string minute_text =
        has_seconds ? time_arg.substr(first_colon + 1, second_colon - first_colon - 1)
                    : time_arg.substr(first_colon + 1);
    const std::string second_text = has_seconds ? time_arg.substr(second_colon + 1) : "0";

    // A third colon ends up in second_text and fails the digit check.
    if (!Utils::is_all_digits(hour_text) || !Utils::is_all_digits(minute_text) ||
        !Utils::is_all_digits(second_text)) {
        return false;
    }

    try {
        const int hour = std::stoi(hour_text);
        const int minute = std::stoi(minute_text);
        const int second = std::stoi(second_text);
        if (hour > 23 || minute > 59 || second > 59) {
            return false;
        }
        out = ParsedClockTime{hour, minute, second};
        return true;
    } catch (...) {
        return false;
    }
}

bool Utils::parse_clock_time_epoch(const std::string& time_arg,
                                      std::time_t reference_time,
                                      std::time_t& out_epoch) {
    ParsedClockTime clock{};
    return parse_clock_time(time_arg, clock) &&
           Utils::next_clock_time(
               clock.hour, clock.minute, clock.second, reference_time, out_epoch);
}

bool Utils::resolve_next_wake_time(const std::string& wake_spec,
                                      std::time_t sleep_trigger,
                                      std::time_t& wake_out) {
    long long offset_seconds = 0;
    if (parse_duration_seconds(wake_spec, offset_seconds)) {
        if (offset_seconds < kMinWakeGapSeconds) {
            return false;
        }
        wake_out = sleep_trigger + static_cast<std::time_t>(offset_seconds);
        return true;
    }

    return parse_clock_time_epoch(wake_spec, sleep_trigger, wake_out) &&
           (wake_out - sleep_trigger) >= static_cast<std::time_t>(kMinWakeGapSeconds);
}

// In a crontab, '%' must be escaped.
std::string Utils::year_guard(int year) {
    return "[ \"$(date +\\%Y)\" = \"" + std::to_string(year) + "\" ]";
}

std::string Utils::range_guard(int first_ymd, int last_ymd) {
    const std::string today = "[ \"$(date +\\%Y\\%m\\%d)\" ";
    return today + "-ge " + std::to_string(first_ymd) + " ] && " +
           today + "-le " + std::to_string(last_ymd) + " ]";
}

std::string Utils::format_hhmm(int hour, int minute) {
    char buffer[8];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d", hour, minute);
    return buffer;
}

std::string Utils::format_hms(int hour, int minute, int second) {
    char buffer[16];
    std::snprintf(buffer, sizeof(buffer), "%02d:%02d:%02d", hour, minute, second);
    return buffer;
}

bool Utils::to_tm(std::time_t timestamp, std::tm& out_tm) {
    out_tm = std::tm{};
    return ::localtime_r(&timestamp, &out_tm) != nullptr;
}

bool Utils::to_epoch(std::tm local_tm, std::time_t& out_epoch) {
    local_tm.tm_isdst = -1;
    const std::time_t resolved = std::mktime(&local_tm);
    if (resolved == static_cast<std::time_t>(-1)) {
        return false;
    }
    out_epoch = resolved;
    return true;
}

bool Utils::next_clock_time(int hour,
                     int minute,
                     int second,
                     std::time_t reference_time,
                     std::time_t& out_epoch) {
    std::tm candidate_tm{};
    if (!to_tm(reference_time, candidate_tm)) {
        return false;
    }
    candidate_tm.tm_hour = hour;
    candidate_tm.tm_min = minute;
    candidate_tm.tm_sec = second;

    std::time_t candidate = 0;
    if (!to_epoch(candidate_tm, candidate)) {
        return false;
    }

    if (candidate <= reference_time) {
        candidate_tm.tm_mday += 1;
        if (!to_epoch(candidate_tm, candidate)) {
            return false;
        }
    }

    out_epoch = candidate;
    return true;
}

namespace {

struct RepeatPattern {
    const char* name;
    const char* alias;
    const char* weekdays; // cron day-of-week field
};

constexpr RepeatPattern kRepeatPatterns[] = {
    {"daily", "everyday", "*"},
    {"weekdays", "weekday", "1-5"},
    {"weekends", "weekend", "6,0"},
    {"mon", "monday", "1"},
    {"tue", "tuesday", "2"},
    {"wed", "wednesday", "3"},
    {"thu", "thursday", "4"},
    {"fri", "friday", "5"},
    {"sat", "saturday", "6"},
    {"sun", "sunday", "0"},
};

constexpr const char* kDayNames[] = {"sun", "mon", "tue", "wed", "thu", "fri", "sat"};
constexpr int kWeekOrder[] = {1, 2, 3, 4, 5, 6, 0}; // Monday first

const RepeatPattern* find_pattern(const std::string& name) {
    for (const RepeatPattern& pattern : kRepeatPatterns) {
        if (name == pattern.name || name == pattern.alias) {
            return &pattern;
        }
    }
    return nullptr;
}

// The weekday number of a single day name, or -1 for groups and unknown names.
int day_number(const std::string& name) {
    const RepeatPattern* pattern = find_pattern(Utils::trim(name));
    const bool is_single_day = pattern != nullptr && std::string(pattern->weekdays).size() == 1;
    return is_single_day ? pattern->weekdays[0] - '0' : -1;
}

// Adds every day from first to last, wrapping around the week (sat...mon).
bool add_day_range(const std::string& first_name,
                   const std::string& last_name,
                   std::vector<const RepeatPattern*>& out) {
    const int first = day_number(first_name);
    const int last = day_number(last_name);
    if (first < 0 || last < 0) {
        return false;
    }
    for (int day = first;; day = (day + 1) % 7) {
        out.push_back(find_pattern(kDayNames[day]));
        if (day == last) {
            return true;
        }
    }
}

// An item is a pattern name, or a range of days written "fri...sun" or "fri..sun".
bool add_item(const std::string& item, std::vector<const RepeatPattern*>& out) {
    const std::size_t dots = item.find("..");
    if (dots == std::string::npos) {
        const RepeatPattern* pattern = find_pattern(Utils::trim(item));
        if (pattern != nullptr) {
            out.push_back(pattern);
        }
        return pattern != nullptr;
    }

    const bool has_third_dot = item.compare(dots, 3, "...") == 0;
    const std::size_t last_start = dots + (has_third_dot ? 3 : 2);
    return add_day_range(item.substr(0, dots), item.substr(last_start), out);
}

// Looks up every item of a comma-separated list; fails on an unknown or empty one.
bool find_patterns(const std::string& text, std::vector<const RepeatPattern*>& out) {
    const std::string list = Utils::to_lower(text);
    std::size_t start = 0;
    while (true) {
        const std::size_t comma = list.find(',', start);
        const std::size_t length = comma == std::string::npos ? comma : comma - start;
        if (!add_item(list.substr(start, length), out)) {
            return false;
        }
        if (comma == std::string::npos) {
            return true;
        }
        start = comma + 1;
    }
}

bool includes_day(const RepeatPattern& pattern, int day) {
    const std::string field = pattern.weekdays;
    if (field == "*") {
        return true;
    }
    if (field == "1-5") {
        return day >= 1 && day <= 5;
    }
    return field.find(std::to_string(day)) != std::string::npos;
}

// Cron day-of-week list without duplicates, so that input order does not matter.
std::string combined_weekdays(const std::vector<const RepeatPattern*>& patterns) {
    std::string field;
    for (int day : kWeekOrder) {
        const bool wanted = std::any_of(patterns.begin(), patterns.end(),
                                        [day](const RepeatPattern* pattern) {
                                            return includes_day(*pattern, day);
                                        });
        if (wanted) {
            field += (field.empty() ? "" : ",") + std::to_string(day);
        }
    }
    return field;
}

// "1,5,6" becomes "mon,fri,sat".
std::string combined_tag(const std::string& weekdays) {
    std::string tag;
    for (char ch : weekdays) {
        tag += ch == ',' ? std::string(",") : std::string(kDayNames[ch - '0']);
    }
    return tag;
}

struct Date {
    int year = 0;
    int month = 0;
    int day = 0;
};

bool read_date(std::string text, Date& out) {
    std::replace(text.begin(), text.end(), '/', '-');

    const std::size_t first = text.find('-');
    if (first == std::string::npos) {
        return false;
    }
    const std::size_t second = text.find('-', first + 1);
    if (second == std::string::npos || text.find('-', second + 1) != std::string::npos) {
        return false;
    }

    try {
        out.year = std::stoi(text.substr(0, first));
        out.month = std::stoi(text.substr(first + 1, second - first - 1));
        out.day = std::stoi(text.substr(second + 1));
    } catch (...) {
        return false;
    }

    return out.year >= 1970 && out.month >= 1 && out.month <= 12 && out.day >= 1 && out.day <= 31;
}

// Also rejects dates that do not exist, such as February 31.
bool to_epoch(const Date& date, const ParsedClockTime& clock, std::time_t& out_epoch) {
    std::tm when{};
    when.tm_year = date.year - 1900;
    when.tm_mon = date.month - 1;
    when.tm_mday = date.day;
    when.tm_hour = clock.hour;
    when.tm_min = clock.minute;
    when.tm_sec = clock.second;

    std::tm resolved{};
    return Utils::to_epoch(when, out_epoch) && Utils::to_tm(out_epoch, resolved) &&
           resolved.tm_mday == date.day;
}

int ymd(const Date& date) {
    return date.year * 10000 + date.month * 100 + date.day;
}

std::string clock_fields(const ParsedClockTime& clock) {
    return std::to_string(clock.minute) + " " + std::to_string(clock.hour);
}

bool parse_single_date(const std::string& text,
                       const ParsedClockTime& clock,
                       std::time_t now,
                       DateSpec& out,
                       std::string& error_out) {
    Date date;
    if (!read_date(text, date)) {
        error_out = "invalid --date format (use YYYY-MM-DD or YYYY/MM/DD): " + text;
        return false;
    }

    std::time_t sleep_time = 0;
    if (!to_epoch(date, clock, sleep_time) || sleep_time <= now) {
        error_out = "scheduled date/time is invalid or in the past: " + text;
        return false;
    }

    out.first_sleep_time = sleep_time;
    out.cron_expr = clock_fields(clock) + " " + std::to_string(date.day) + " " +
                    std::to_string(date.month) + " *";
    out.guard = Utils::year_guard(date.year);
    out.tag = text;
    out.single_day = true;
    return true;
}

bool parse_date_range(const std::string& text,
                      const std::string& start_text,
                      const std::string& end_text,
                      const ParsedClockTime& clock,
                      std::time_t now,
                      DateSpec& out,
                      std::string& error_out) {
    Date start;
    Date end;
    std::time_t start_time = 0;
    std::time_t end_time = 0;
    if (!read_date(start_text, start) || !read_date(end_text, end) ||
        !to_epoch(start, clock, start_time) || !to_epoch(end, clock, end_time) ||
        ymd(end) < ymd(start)) {
        error_out = "invalid --date range: " + text;
        return false;
    }

    // A range already under way first sleeps at the next occurrence of the time.
    std::time_t first_sleep = start_time;
    if (first_sleep <= now &&
        !Utils::next_clock_time(clock.hour, clock.minute, clock.second, now, first_sleep)) {
        first_sleep = 0;
    }
    if (first_sleep == 0 || first_sleep > end_time) {
        error_out = "date range is in the past: " + text;
        return false;
    }

    out.first_sleep_time = first_sleep;
    out.cron_expr = clock_fields(clock) + " * * *";
    out.guard = Utils::range_guard(ymd(start), ymd(end));
    out.tag = start_text + ".." + end_text;
    out.single_day = false;
    return true;
}

} // namespace

bool Utils::parse_repeat(const std::string& text,
                                const ParsedClockTime& clock,
                                RepeatSpec& out,
                                std::string& error_out) {
    std::vector<const RepeatPattern*> patterns;
    if (!find_patterns(text, patterns)) {
        error_out = "invalid --repeat pattern: " + text;
        return false;
    }

    // A single pattern keeps its own name; a list is combined into one set of days.
    const bool is_single = patterns.size() == 1;
    const std::string weekdays = is_single ? patterns[0]->weekdays : combined_weekdays(patterns);
    out.tag = is_single ? patterns[0]->name : combined_tag(weekdays);
    out.cron_expr = clock_fields(clock) + " * * " + weekdays;
    return true;
}

bool Utils::parse_date(const std::string& text,
                              const ParsedClockTime& clock,
                              std::time_t now,
                              DateSpec& out,
                              std::string& error_out) {
    std::size_t separator = text.find("..");
    std::size_t separator_length = 2;
    if (separator == std::string::npos) {
        separator = Utils::to_lower(text).find(" to ");
        separator_length = 4;
    }

    if (separator == std::string::npos) {
        return parse_single_date(text, clock, now, out, error_out);
    }
    return parse_date_range(text,
                            text.substr(0, separator),
                            text.substr(separator + separator_length),
                            clock,
                            now,
                            out,
                            error_out);
}

} // namespace nap
