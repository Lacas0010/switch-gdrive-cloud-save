#include "curl_session.hpp"
#include <sys/stat.h>

namespace Network {

#ifdef HAS_LIBCURL_HEADER
    namespace {
        constexpr const char* kCaPrimary = "sdmc:/config/gdrive-sync/cacert.pem";
        constexpr const char* kCaSecondary = "sdmc:/switch/cacert.pem";

        bool hasRegularFile(const char* path) noexcept {
            struct stat st{};
            return (stat(path, &st) == 0 && st.st_size > 0);
        }
    } // namespace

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

    void applyReusableCurlDefaults(CURL* curl) {
        if (!curl) return;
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

        if (hasRegularFile(kCaPrimary)) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, kCaPrimary);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        } else if (hasRegularFile(kCaSecondary)) {
            curl_easy_setopt(curl, CURLOPT_CAINFO, kCaSecondary);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        } else {
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
        }
    }
#endif

} // namespace Network
