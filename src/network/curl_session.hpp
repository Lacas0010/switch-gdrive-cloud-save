#pragma once
#include "../common.hpp"
#include <mutex>

namespace Network {

#ifdef HAS_LIBCURL_HEADER
    class CurlSharePool {
    public:
        static CurlSharePool& instance();

        CURLSH* getHandle() const noexcept { return m_share.get(); }

        CurlSharePool(const CurlSharePool&) = delete;
        CurlSharePool& operator=(const CurlSharePool&) = delete;

    private:
        CurlSharePool();
        ~CurlSharePool() = default;

        static void lockCallback(CURL* handle, curl_lock_data data, curl_lock_access access, void* userptr);
        static void unlockCallback(CURL* handle, curl_lock_data data, void* userptr);

        std::mutex m_dnsMutex;
        std::mutex m_sslMutex;
        std::mutex m_connectMutex;
        Core::UniqueCurlShare m_share;
    };

    void applyReusableCurlDefaults(CURL* curl);
#endif

} // namespace Network
