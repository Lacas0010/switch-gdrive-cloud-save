#include "log.hpp"
#include "app_paths.hpp"
#include "title_resolver.hpp"
#include <algorithm>
#include <cstdio>
#include <ctime>
#include <mutex>
#include <sys/stat.h>

namespace Utils {

    static std::mutex s_logMutex;
    static constexpr const char* SYNC_LOG_NAME = "sync.log";
    static constexpr const char* RESTORE_LOG_NAME = "restore.log";

    void Logger::init() {
        AppPaths::ensure();
    }

    static std::string sanitizeLogText(std::string_view sv) {
        std::string clean;
        clean.reserve(sv.size());
        for (unsigned char c : sv) {
            if (c < 0x20U || c == 0x7FU) {
                if (clean.empty() || clean.back() != ' ') {
                    clean.push_back(' ');
                }
            } else {
                clean.push_back(static_cast<char>(c));
            }
        }
        return clean;
    }

    // Cada log ocupa no máximo o dobro do limite: o atual e um ".old"
    static void rotateIfLarge(const std::string& path) {
        struct stat st{};
        if (stat(path.c_str(), &st) != 0 || st.st_size < Logger::kMaxLogBytes) return;
        const std::string old = path + ".old";
        std::remove(old.c_str());
        std::rename(path.c_str(), old.c_str());
    }

    static void writeLogEntry(const char* fileName, std::string_view tag, uint64_t titleId, std::string_view message) {
        std::string safeTag = sanitizeLogText(tag);
        std::string safeMsg = sanitizeLogText(message);

        std::lock_guard<std::mutex> lock(s_logMutex);
        const std::string path = AppPaths::file(fileName);
        rotateIfLarge(path);
        FILE* fp = std::fopen(path.c_str(), "a");
        if (!fp) return;

        std::time_t now = std::time(nullptr);
        struct tm ti;
#if defined(_WIN32)
        gmtime_s(&ti, &now);
#else
        gmtime_r(&now, &ti);
#endif

        char timeBuf[96];
        const int year = std::clamp(ti.tm_year + 1900, 0, 9999);
        const int mon  = std::clamp(ti.tm_mon + 1, 1, 12);
        const int mday = std::clamp(ti.tm_mday, 1, 31);
        const int hour = std::clamp(ti.tm_hour, 0, 23);
        const int min  = std::clamp(ti.tm_min, 0, 59);
        const int sec  = std::clamp(ti.tm_sec, 0, 60);
        std::snprintf(timeBuf, sizeof(timeBuf), "%04d-%02d-%02d %02d:%02d:%02d UTC",
                      year, mon, mday, hour, min, sec);

        if (titleId > 0) {
            std::string titleLabel = sanitizeLogText(TitleResolver::instance().formatTitleForLog(titleId));
            std::fprintf(fp, "[%s] [%s] %s - %s\n",
                         timeBuf, safeTag.c_str(),
                         titleLabel.c_str(),
                         safeMsg.c_str());
        } else {
            std::fprintf(fp, "[%s] [%s] %s\n",
                         timeBuf, safeTag.c_str(),
                         safeMsg.c_str());
        }

        std::fclose(fp);
    }

    std::string Logger::formatTitleLogLine(std::string_view tag, uint64_t titleId, std::string_view message) {
        std::string out = "[";
        out.append(sanitizeLogText(tag));
        out.append("] ");
        if (titleId > 0) {
            out.append(sanitizeLogText(TitleResolver::instance().formatTitleForLog(titleId)));
            out.append(" - ");
        }
        out.append(sanitizeLogText(message));
        return out;
    }

    void Logger::log(std::string_view tag, std::string_view message) {
        writeLogEntry(SYNC_LOG_NAME, tag, 0, message);
    }

    void Logger::logSync(uint64_t titleId, std::string_view message) {
        writeLogEntry(SYNC_LOG_NAME, "SYNC", titleId, message);
    }

    void Logger::logRestore(uint64_t titleId, std::string_view message) {
        writeLogEntry(RESTORE_LOG_NAME, "RESTORE", titleId, message);
    }

} // namespace Utils
