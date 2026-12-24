#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <utility>

namespace Utils {

    // Cache com limite de itens: ao encher, descarta o usado há mais tempo.
    // A referência devolvida vale até outras Max - 1 chaves diferentes serem usadas.
    template <typename Key, typename Value, size_t Max>
    class LruCache {
        static_assert(Max > 1U);

    public:
        Value* find(const Key& key) {
            auto it = m_items.find(key);
            if (it == m_items.end()) return nullptr;
            it->second.lastUse = ++m_clock;
            return &it->second.value;
        }

        Value& insert(const Key& key, Value value) {
            if (m_items.size() >= Max && m_items.count(key) == 0U) {
                auto oldest = m_items.begin();
                for (auto it = m_items.begin(); it != m_items.end(); ++it) {
                    if (it->second.lastUse < oldest->second.lastUse) oldest = it;
                }
                m_items.erase(oldest);
            }
            Item& item = m_items[key];
            item.value = std::move(value);
            item.lastUse = ++m_clock;
            return item.value;
        }

        void clear() { m_items.clear(); }
        size_t size() const noexcept { return m_items.size(); }

    private:
        struct Item {
            Value value{};
            uint64_t lastUse = 0;
        };
        std::unordered_map<Key, Item> m_items;
        uint64_t m_clock = 0;
    };

} // namespace Utils
