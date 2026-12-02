#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace TestHooks {

    struct AutoSleepTestRecorder {
        int callCount = 0;
        bool currentlyDisabled = false;
        std::vector<bool> transitions;

        static AutoSleepTestRecorder& instance() {
            static AutoSleepTestRecorder inst;
            return inst;
        }

        void reset() {
            callCount = 0;
            currentlyDisabled = false;
            transitions.clear();
        }

        static void record(bool disabled) {
            auto& self = instance();
            ++self.callCount;
            self.currentlyDisabled = disabled;
            self.transitions.push_back(disabled);
        }
    };

} // namespace TestHooks
