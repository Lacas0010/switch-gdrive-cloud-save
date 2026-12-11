#include "curl_session.hpp"
#include "../utils/log.hpp"
#include <sys/stat.h>

namespace Network {

    namespace {
        constexpr const char* kCaSdPrimary = "sdmc:/config/gdrive-sync/cacert.pem";
        constexpr const char* kCaSdAppDir = "sdmc:/switch/gdrive-sync/cacert.pem";
        constexpr const char* kCaSdShared = "sdmc:/switch/cacert.pem";
        constexpr const char* kCaRomfsEmbedded = "romfs:/cacert.pem";

        bool hasRegularFile(const char* path) noexcept {
            if (!path || path[0] == '\0') return false;
            struct stat st{};
            return (stat(path, &st) == 0 && st.st_size > 0);
        }
    } // namespace

    std::vector<std::string> defaultCaBundleSearchPaths() {
        return {
            kCaSdPrimary,
            kCaSdAppDir,
            kCaSdShared,
            kCaRomfsEmbedded
        };
    }

    TlsConfigResult resolveTlsConfig(
        const std::vector<std::string>& candidatePaths,
        bool requireExplicitBundle
    ) {
        TlsConfigResult res;
        res.verifyPeer = true;
        res.verifyHost = 2L;

        for (const auto& candidate : candidatePaths) {
            if (hasRegularFile(candidate.c_str())) {
                res.ok = true;
                res.caBundlePath = candidate;
                return res;
            }
        }

        if (requireExplicitBundle) {
            res.ok = false;
            res.errorMessage =
                "Nenhum bundle CA confiável (cacert.pem) encontrado em sdmc:/ ou romfs:/; "
                "conexão TLS abortada em modo fail-closed.";
            return res;
        }

        // Desktop/host mantém validação TLS estrita usando a store de CAs do sistema
        res.ok = true;
        res.usesSystemStore = true;
        return res;
    }

    bool applyTlsPolicy(
        const TlsConfigResult& tls,
        const TlsOptionSink& sink,
        std::string* outError
    ) {
        if (sink.setVerifyPeer) {
            sink.setVerifyPeer(1L);
        }
        if (sink.setVerifyHost) {
            sink.setVerifyHost(2L);
        }

        if (!tls.ok) {
            if (outError) {
                *outError = tls.errorMessage.empty()
                    ? "Configuração TLS fail-closed rejeitada: bundle CA ausente."
                    : tls.errorMessage;
            }
            return false;
        }

        if (!tls.caBundlePath.empty() && sink.setCaInfo) {
            sink.setCaInfo(tls.caBundlePath.c_str());
        }
        if (outError) {
            outError->clear();
        }
        return true;
    }

#ifdef HAS_LIBCURL_HEADER
    CurlSharePool& CurlSharePool::instance() {
        static CurlSharePool pool;
        return pool;
    }

    CurlSharePool::CurlSharePool() : m_share(curl_share_init()) {
        if (m_share) {
            curl_share_setopt(m_share.get(), CURLSHOPT_USERDATA, this);
            curl_share_setopt(m_share.get(), CURLSHOPT_LOCKFUNC, lockCallback);
            curl_share_setopt(m_share.get(), CURLSHOPT_UNLOCKFUNC, unlockCallback);
            curl_share_setopt(m_share.get(), CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
            curl_share_setopt(m_share.get(), CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        }
    }

    void CurlSharePool::lockCallback(CURL*, curl_lock_data data, curl_lock_access, void* userptr) {
        auto* self = static_cast<CurlSharePool*>(userptr);
        if (!self) return;
        if (data == CURL_LOCK_DATA_DNS) {
            self->m_dnsMutex.lock();
        } else if (data == CURL_LOCK_DATA_SSL_SESSION) {
            self->m_sslMutex.lock();
        } else {
            self->m_connectMutex.lock();
        }
    }

    void CurlSharePool::unlockCallback(CURL*, curl_lock_data data, void* userptr) {
        auto* self = static_cast<CurlSharePool*>(userptr);
        if (!self) return;
        if (data == CURL_LOCK_DATA_DNS) {
            self->m_dnsMutex.unlock();
        } else if (data == CURL_LOCK_DATA_SSL_SESSION) {
            self->m_sslMutex.unlock();
        } else {
            self->m_connectMutex.unlock();
        }
    }

    bool applyReusableCurlDefaults(CURL* curl, std::string* outError) {
        if (!curl) {
            if (outError) *outError = "Handle CURL nulo ao configurar TLS.";
            return false;
        }

        if (CURLSH* share = CurlSharePool::instance().getHandle()) {
            curl_easy_setopt(curl, CURLOPT_SHARE, share);
        }
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPIDLE, 30L);
        curl_easy_setopt(curl, CURLOPT_TCP_KEEPINTVL, 15L);

#ifdef __SWITCH__
        constexpr bool kRequireExplicitBundle = true;
#else
        constexpr bool kRequireExplicitBundle = false;
#endif
        const TlsConfigResult tls = resolveTlsConfig(defaultCaBundleSearchPaths(), kRequireExplicitBundle);

        TlsOptionSink sink;
        sink.setCaInfo = [curl](const char* caPath) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, caPath);
        };
        sink.setVerifyPeer = [curl](long v) {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, v);
        };
        sink.setVerifyHost = [curl](long v) {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, v);
        };

        std::string tlsErr;
        if (!applyTlsPolicy(tls, sink, &tlsErr)) {
            Utils::Logger::log("TLS", tlsErr);
            if (outError) *outError = std::move(tlsErr);
            return false;
        }

        if (outError) outError->clear();
        return true;
    }
#endif

} // namespace Network
