#pragma once
#include "../common.hpp"
#include <mutex>

namespace Core {

    class AutoSleepGuard {
    public:
        using SleepCallback = void (*)(bool disabled);

        AutoSleepGuard() noexcept;
        ~AutoSleepGuard() noexcept;

        AutoSleepGuard(const AutoSleepGuard&) = delete;
        AutoSleepGuard& operator=(const AutoSleepGuard&) = delete;
        AutoSleepGuard(AutoSleepGuard&&) = delete;
        AutoSleepGuard& operator=(AutoSleepGuard&&) = delete;

        static int getActiveCount() noexcept;
        static void setSleepCallback(SleepCallback cb) noexcept;

    private:
        static std::mutex s_mutex;
        static int s_activeCount;
        static SleepCallback s_callback;
    };

} // namespace Core
