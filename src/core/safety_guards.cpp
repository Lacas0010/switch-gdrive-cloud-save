#include "safety_guards.hpp"

namespace Core {

    std::mutex AutoSleepGuard::s_mutex;
    int AutoSleepGuard::s_activeCount = 0;
    AutoSleepGuard::SleepCallback AutoSleepGuard::s_callback = nullptr;

    AutoSleepGuard::AutoSleepGuard() noexcept {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_activeCount == 0) {
#ifdef __SWITCH__
            appletSetAutoSleepDisabled(true);
#else
            if (s_callback) {
                s_callback(true);
            }
#endif
        }
        ++s_activeCount;
    }

    AutoSleepGuard::~AutoSleepGuard() noexcept {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_activeCount > 0) {
            --s_activeCount;
            if (s_activeCount == 0) {
#ifdef __SWITCH__
                appletSetAutoSleepDisabled(false);
#else
                if (s_callback) {
                    s_callback(false);
                }
#endif
            }
        }
    }

    int AutoSleepGuard::getActiveCount() noexcept {
        std::lock_guard<std::mutex> lock(s_mutex);
        return s_activeCount;
    }

    void AutoSleepGuard::setSleepCallback(SleepCallback cb) noexcept {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_callback = cb;
    }

} // namespace Core
