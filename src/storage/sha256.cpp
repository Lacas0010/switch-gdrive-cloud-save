#include "sha256.hpp"
#include <cstring>

namespace Storage {

    namespace {
        constexpr uint32_t kRoundConstants[64] = {
            0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
            0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
            0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
            0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
            0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
            0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
            0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
            0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
            0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
            0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
            0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
            0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
            0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
            0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
            0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
            0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U
        };

        constexpr uint32_t rotr(uint32_t x, uint32_t n) noexcept {
            return (x >> n) | (x << (32U - n));
        }

        constexpr char hexDigitLower(uint8_t nibble) noexcept {
            return (nibble < 10U)
                ? static_cast<char>('0' + nibble)
                : static_cast<char>('a' + (nibble - 10U));
        }
    } // namespace

    Sha256::Sha256() noexcept {
        reset();
    }

    void Sha256::reset() noexcept {
        m_state[0] = 0x6a09e667U;
        m_state[1] = 0xbb67ae85U;
        m_state[2] = 0x3c6ef372U;
        m_state[3] = 0xa54ff53aU;
        m_state[4] = 0x510e527fU;
        m_state[5] = 0x9b05688cU;
        m_state[6] = 0x1f83d9abU;
        m_state[7] = 0x5be0cd19U;
        std::memset(m_buffer, 0, sizeof(m_buffer));
        m_bufferLen = 0;
        m_totalBytes = 0;
    }

    void Sha256::transform(const uint8_t block[64]) noexcept {
        uint32_t w[64]{};
        for (size_t i = 0; i < 16; ++i) {
            size_t idx = i * 4U;
            w[i] = (static_cast<uint32_t>(block[idx]) << 24) |
                   (static_cast<uint32_t>(block[idx + 1U]) << 16) |
                   (static_cast<uint32_t>(block[idx + 2U]) << 8) |
                   static_cast<uint32_t>(block[idx + 3U]);
        }
        for (size_t i = 16; i < 64; ++i) {
            uint32_t s0 = rotr(w[i - 15U], 7U) ^ rotr(w[i - 15U], 18U) ^ (w[i - 15U] >> 3U);
            uint32_t s1 = rotr(w[i - 2U], 17U) ^ rotr(w[i - 2U], 19U) ^ (w[i - 2U] >> 10U);
            w[i] = w[i - 16U] + s0 + w[i - 7U] + s1;
        }

        uint32_t a = m_state[0];
        uint32_t b = m_state[1];
        uint32_t c = m_state[2];
        uint32_t d = m_state[3];
        uint32_t e = m_state[4];
        uint32_t f = m_state[5];
        uint32_t g = m_state[6];
        uint32_t h = m_state[7];

        for (size_t i = 0; i < 64; ++i) {
            uint32_t S1 = rotr(e, 6U) ^ rotr(e, 11U) ^ rotr(e, 25U);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t temp1 = h + S1 + ch + kRoundConstants[i] + w[i];
            uint32_t S0 = rotr(a, 2U) ^ rotr(a, 13U) ^ rotr(a, 22U);
            uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t temp2 = S0 + maj;

            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }

        m_state[0] += a;
        m_state[1] += b;
        m_state[2] += c;
        m_state[3] += d;
        m_state[4] += e;
        m_state[5] += f;
        m_state[6] += g;
        m_state[7] += h;
    }

    void Sha256::update(const void* data, size_t len) noexcept {
        if (!data || len == 0) return;
        const auto* bytes = static_cast<const uint8_t*>(data);
        m_totalBytes += static_cast<uint64_t>(len);

        size_t offset = 0;
        if (m_bufferLen > 0) {
            size_t copyLen = 64U - m_bufferLen;
            if (len < copyLen) {
                std::memcpy(m_buffer + m_bufferLen, bytes, len);
                m_bufferLen += len;
                return;
            }
            std::memcpy(m_buffer + m_bufferLen, bytes, copyLen);
            transform(m_buffer);
            m_bufferLen = 0;
            offset += copyLen;
        }

        while (offset + 64U <= len) {
            transform(bytes + offset);
            offset += 64U;
        }

        size_t rem = len - offset;
        if (rem > 0) {
            std::memcpy(m_buffer, bytes + offset, rem);
            m_bufferLen = rem;
        }
    }

    void Sha256::updateString(std::string_view sv) noexcept {
        update(sv.data(), sv.size());
    }

    std::array<uint8_t, 32> Sha256::finalize() noexcept {
        uint64_t totalBits = m_totalBytes * 8ULL;

        uint8_t pad = 0x80U;
        update(&pad, 1U);
        m_totalBytes -= 1ULL; // Restaurar contabilização real se reutilizado

        uint8_t zero = 0x00U;
        while (m_bufferLen != 56U) {
            if (m_bufferLen > 56U) {
                while (m_bufferLen < 64U) {
                    m_buffer[m_bufferLen++] = zero;
                }
                transform(m_buffer);
                m_bufferLen = 0U;
            } else {
                while (m_bufferLen < 56U) {
                    m_buffer[m_bufferLen++] = zero;
                }
            }
        }

        for (size_t i = 0; i < 8; ++i) {
            m_buffer[56U + i] = static_cast<uint8_t>((totalBits >> ((7U - i) * 8U)) & 0xFFU);
        }
        transform(m_buffer);

        std::array<uint8_t, 32> digest{};
        for (size_t i = 0; i < 8; ++i) {
            digest[i * 4U]     = static_cast<uint8_t>((m_state[i] >> 24) & 0xFFU);
            digest[i * 4U + 1] = static_cast<uint8_t>((m_state[i] >> 16) & 0xFFU);
            digest[i * 4U + 2] = static_cast<uint8_t>((m_state[i] >> 8) & 0xFFU);
            digest[i * 4U + 3] = static_cast<uint8_t>(m_state[i] & 0xFFU);
        }

        reset();
        return digest;
    }

    std::string Sha256::finalizeHex() {
        auto digest = finalize();
        std::string hex;
        hex.reserve(64U);
        for (uint8_t b : digest) {
            hex.push_back(hexDigitLower(static_cast<uint8_t>((b >> 4) & 0x0FU)));
            hex.push_back(hexDigitLower(static_cast<uint8_t>(b & 0x0FU)));
        }
        return hex;
    }

    std::string Sha256::hashBytesHex(const void* data, size_t len) {
        Sha256 ctx;
        ctx.update(data, len);
        return ctx.finalizeHex();
    }

    bool Sha256::isValidSha256Hex(std::string_view hex) noexcept {
        if (hex.size() != 64U) return false;
        for (char c : hex) {
            bool isHex = (c >= '0' && c <= '9') ||
                         (c >= 'a' && c <= 'f') ||
                         (c >= 'A' && c <= 'F');
            if (!isHex) return false;
        }
        return true;
    }

    std::string Sha256::normalizeHexLower(std::string_view hex) {
        std::string out;
        out.reserve(hex.size());
        for (char c : hex) {
            if (c >= 'A' && c <= 'F') {
                out.push_back(static_cast<char>(c - 'A' + 'a'));
            } else {
                out.push_back(c);
            }
        }
        return out;
    }

} // namespace Storage
