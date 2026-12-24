#include "catch.hpp"
#include "utils/time_util.hpp"
#include <ctime>
#include <string>

namespace {
    constexpr std::time_t MIN_SANE_RTC_TIMESTAMP = Utils::TimeUtil::MIN_SANE_RTC_TIMESTAMP;
    std::time_t parseIso8601ToUnixTime(std::string_view s) { return Utils::TimeUtil::parseIso8601ToUnixTime(s); }
    bool isTimestampSane(std::time_t ts) { return Utils::TimeUtil::isTimestampSane(ts); }
} // namespace

TEST_CASE("Timestamp Engine - RFC 3339 / ISO 8601 Precise UTC Parsing", "[timestamp]") {
    SECTION("Standard UTC timestamp with 'Z' suffix") {
        std::string tsStr = "2026-11-03T10:15:30Z";
        std::time_t epoch = parseIso8601ToUnixTime(tsStr);
        REQUIRE(epoch > 0);

        // 2026-11-03 10:15:30 UTC:
        // Days to 2026-11-03 = 20760. 20760 * 86400 + 10*3600 + 15*60 + 30 = 1793700930
        REQUIRE(epoch == 1793700930);
    }

    SECTION("Fractional seconds (.123Z) in Google Drive RFC 3339 format") {
        std::string tsStr = "2026-11-03T10:15:30.123Z";
        std::time_t epoch = parseIso8601ToUnixTime(tsStr);
        // Subsegundos sao truncados para precisao de 1 segundo em time_t (padrao posix)
        REQUIRE(epoch == 1793700930);
    }

    SECTION("Explicit positive timezone offset (+02:00)") {
        // 10:15:30 +02:00 equivale a 08:15:30 UTC
        std::string tsStr = "2026-11-03T10:15:30+02:00";
        std::time_t epoch = parseIso8601ToUnixTime(tsStr);
        std::time_t expectedUtc = 1793700930 - (2 * 3600);
        REQUIRE(epoch == expectedUtc);
    }

    SECTION("Explicit negative timezone offset (-03:00 Brasilia / Buenos Aires)") {
        // 10:15:30 -03:00 equivale a 13:15:30 UTC
        std::string tsStr = "2026-11-03T10:15:30-03:00";
        std::time_t epoch = parseIso8601ToUnixTime(tsStr);
        std::time_t expectedUtc = 1793700930 + (3 * 3600);
        REQUIRE(epoch == expectedUtc);
    }

    SECTION("Subseconds with explicit negative offset (-03:00)") {
        std::string tsStr = "2026-11-03T10:15:30.456-03:00";
        std::time_t epoch = parseIso8601ToUnixTime(tsStr);
        std::time_t expectedUtc = 1793700930 + (3 * 3600);
        REQUIRE(epoch == expectedUtc);
    }

    SECTION("Leap year handling (2024-02-29)") {
        std::string leapStr = "2024-02-29T12:00:00Z";
        std::time_t epoch = parseIso8601ToUnixTime(leapStr);
        REQUIRE(epoch == 1709208000);
    }

    SECTION("Invalid and corrupt inputs") {
        REQUIRE(parseIso8601ToUnixTime("") == 0);
        REQUIRE(parseIso8601ToUnixTime("invalid-date-string") == 0);
        REQUIRE(parseIso8601ToUnixTime("1969-12-31T23:59:59Z") == 0); // Before Epoch
        REQUIRE(parseIso8601ToUnixTime("2026-13-01T10:00:00Z") == 0); // Invalid month 13
        REQUIRE(parseIso8601ToUnixTime("2026-05-32T10:00:00Z") == 0); // Invalid day 32
        REQUIRE(parseIso8601ToUnixTime("2026-05-10T25:00:00Z") == 0); // Invalid hour 25
    }
}

TEST_CASE("Timestamp Engine - RTC Clock Sanity Lock (MIN_SANE_RTC_TIMESTAMP)", "[sanity_rtc]") {
    SECTION("Reset battery / zeroed clock (1970) is rejected") {
        std::time_t epochZero = 0; // 1970-01-01
        REQUIRE_FALSE(isTimestampSane(epochZero));
    }

    SECTION("Year 2000 reset timestamp is rejected") {
        std::time_t y2k = 946684800; // 2000-01-01
        REQUIRE_FALSE(isTimestampSane(y2k));
    }

    SECTION("Year 2024 timestamp (< 2025 threshold) is rejected") {
        std::time_t late2024 = 1735689599; // 2024-12-31 23:59:59 UTC
        REQUIRE_FALSE(isTimestampSane(late2024));
    }

    SECTION("Boundary timestamp (2025-01-01 00:00:00 UTC) is accepted") {
        std::time_t threshold = MIN_SANE_RTC_TIMESTAMP;
        REQUIRE(isTimestampSane(threshold));
    }

    SECTION("Current / future valid timestamp (2026) is accepted") {
        std::time_t year2026 = 1793700930;
        REQUIRE(isTimestampSane(year2026));
    }
}
