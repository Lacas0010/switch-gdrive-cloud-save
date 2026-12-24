#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace Utils {

    class Logger {
    public:
        static constexpr long kMaxLogBytes = 256L * 1024L;

        static void init();
        static void log(std::string_view tag, std::string_view message);
        static void logSync(uint64_t titleId, std::string_view message);
        static void logRestore(uint64_t titleId, std::string_view message);
        static std::string formatTitleLogLine(std::string_view tag, uint64_t titleId, std::string_view message);
    };

} // namespace Utils
