#pragma once
// Conta a memória que o app pede. O servidor simulado guarda os arquivos na RAM e fica fora da conta.
#include <atomic>
#include <cstddef>

namespace TestMem {
    inline std::atomic<size_t> current{0};
    inline std::atomic<size_t> peak{0};
    inline thread_local int paused = 0;

    struct Pause {
        Pause() { ++paused; }
        ~Pause() { --paused; }
    };

    inline size_t startPeak() {
        const size_t now = current.load();
        peak.store(now);
        return now;
    }
} // namespace TestMem
