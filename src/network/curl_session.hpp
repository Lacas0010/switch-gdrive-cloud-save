#pragma once
#include "../common.hpp"
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace Network {

    struct TlsConfigResult {
        bool ok = false;
        bool verifyPeer = true;
        long verifyHost = 2L;
        std::string caBundlePath;
        bool usesSystemStore = false;
        std::string errorMessage;
    };

    struct TlsOptionSink {
        std::function<void(const char*)> setCaInfo;
        std::function<void(long)> setVerifyPeer;
        std::function<void(long)> setVerifyHost;
    };

    std::vector<std::string> defaultCaBundleSearchPaths();

    TlsConfigResult resolveTlsConfig(
        const std::vector<std::string>& candidatePaths,
        bool requireExplicitBundle
    );

    bool applyTlsPolicy(
        const TlsConfigResult& tls,
        const TlsOptionSink& sink,
        std::string* outError = nullptr
    );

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

    bool applyReusableCurlDefaults(CURL* curl, std::string* outError = nullptr);
#endif

} // namespace Network
