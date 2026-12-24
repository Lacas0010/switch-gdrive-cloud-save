#pragma once
#include <atomic>

namespace Core {

    enum class Screen {
        MAIN,
        GAME_SELECT,
        RESTORE_SELECT,
        SETTINGS,
        OAUTH_MODAL,
        OPERATION_PROGRESS,
        HELP_MODAL,
        UPDATE_MODAL
    };

    enum class EngineState {
        IDLE,
        PROCESSING,
        COMPLETED_SUCCESS,
        COMPLETED_ERROR,
        CANCELLED
    };

    class StateMachine {
    public:
        StateMachine()
            : m_currentScreen(Screen::MAIN),
              m_engineState(EngineState::IDLE) {}

        Screen getScreen() const noexcept { return m_currentScreen.load(std::memory_order_relaxed); }
        void setScreen(Screen screen) noexcept { m_currentScreen.store(screen, std::memory_order_relaxed); }

        EngineState getEngineState() const noexcept { return m_engineState.load(std::memory_order_relaxed); }
        void setEngineState(EngineState state) noexcept { m_engineState.store(state, std::memory_order_relaxed); }

    private:
        std::atomic<Screen> m_currentScreen;
        std::atomic<EngineState> m_engineState;
    };

} // namespace Core
