#include "time_util.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace Utils {

    // Algoritmo civil puro de Howard Hinnant para dias UTC a partir de 1970-01-01
    static inline int64_t daysFromCivilUtc(int y, unsigned m, unsigned d) noexcept {
        y -= (m <= 2);
        const int era = (y >= 0 ? y : y - 399) / 400;
        const unsigned yoe = static_cast<unsigned>(y - era * 400);
        const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
        const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return era * 146097LL + static_cast<int64_t>(doe) - 719468LL;
    }

    std::time_t TimeUtil::parseIso8601ToUnixTime(std::string_view iso) {
        if (iso.empty()) return 0;

        int year = 0, month = 0, day = 0, hour = 0, min = 0, sec = 0;
        std::string str(iso);

        if (std::sscanf(str.c_str(), "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &min, &sec) < 6) {
            return 0;
        }

        if (year < 1970 || month < 1 || month > 12 || day < 1 || day > 31 ||
            hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
            return 0;
        }

        int64_t days = daysFromCivilUtc(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
        int64_t epochSeconds = days * 86400LL + hour * 3600LL + min * 60LL + sec;

        size_t tzPos = str.find_first_of("+-", 19);
        if (tzPos != std::string::npos && tzPos + 5 < str.size()) {
            char sign = str[tzPos];
            int tzHour = 0, tzMin = 0;
            if (std::sscanf(str.c_str() + tzPos + 1, "%d:%d", &tzHour, &tzMin) >= 1) {
                int offsetSeconds = tzHour * 3600 + tzMin * 60;
                if (sign == '+') {
                    epochSeconds -= offsetSeconds;
                } else if (sign == '-') {
                    epochSeconds += offsetSeconds;
                }
            }
        }

        return static_cast<std::time_t>(epochSeconds);
    }

    std::string TimeUtil::formatUtcDateTime(std::time_t epochSeconds) {
        if (epochSeconds <= 0) return "Nunca";

        // Converte para UTC-3 (Horário de Brasília / BRT)
        std::time_t brtSeconds = epochSeconds - (3 * 3600);
        struct tm ti;
#if defined(_WIN32)
        gmtime_s(&ti, &brtSeconds);
#else
        gmtime_r(&brtSeconds, &ti);
#endif

        char buf[96];
        const int mday = std::clamp(ti.tm_mday, 1, 31);
        const int mon  = std::clamp(ti.tm_mon + 1, 1, 12);
        const int year = std::clamp(ti.tm_year + 1900, 0, 9999);
        const int hour = std::clamp(ti.tm_hour, 0, 23);
        const int min  = std::clamp(ti.tm_min, 0, 59);
        std::snprintf(buf, sizeof(buf), "%02d/%02d/%04d %02d:%02d BRT",
                      mday, mon, year, hour, min);
        return std::string(buf);
    }

    std::time_t TimeUtil::getNowUtc() noexcept {
        const std::time_t fixedNow = fixedNowRef().load(std::memory_order_relaxed);
        if (fixedNow != 0) return fixedNow;
        return std::time(nullptr);
    }

} // namespace Utils
