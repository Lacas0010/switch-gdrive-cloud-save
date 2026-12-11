#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace Storage {

    /**
     * Implementação FIPS 180-4 SHA-256 em streaming para deduplicação determinística de saves.
     */
    class Sha256 {
    public:
        Sha256() noexcept;

        void reset() noexcept;
        void update(const void* data, size_t len) noexcept;
        void updateString(std::string_view sv) noexcept;

        std::array<uint8_t, 32> finalize() noexcept;
        std::string finalizeHex();

        static std::string hashBytesHex(const void* data, size_t len);
        static bool isValidSha256Hex(std::string_view hex) noexcept;
        static std::string normalizeHexLower(std::string_view hex);

    private:
        void transform(const uint8_t block[64]) noexcept;

        uint32_t m_state[8]{};
        uint8_t m_buffer[64]{};
        size_t m_bufferLen = 0;
        uint64_t m_totalBytes = 0;
    };

} // namespace Storage
