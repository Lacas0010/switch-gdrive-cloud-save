#pragma once

#ifndef APP_VERSION_STR
#define APP_VERSION_STR "0.5.1"
#endif

#ifdef __SWITCH__
#include <switch.h>
#else
#include <cstdint>
#include <cstring>
#include <string>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef uint32_t Result;

#define R_SUCCEEDED(res) ((res) == 0)
#define R_FAILED(res)    ((res) != 0)

struct AccountUid {
    u64 uid[2];
    bool operator==(const AccountUid& o) const { return uid[0] == o.uid[0] && uid[1] == o.uid[1]; }
    bool operator!=(const AccountUid& o) const { return !(*this == o); }
};
#endif

#include <cstring>
#include <memory>
#include <functional>
#include <string>
#include <string_view>
#if __has_include(<curl/curl.h>)
#include <curl/curl.h>
#define HAS_LIBCURL_HEADER 1
#endif

namespace Core {

    inline constexpr const char* kAppVersion = APP_VERSION_STR;
    inline constexpr const char* kAppVersionTag = "v" APP_VERSION_STR;

    // RAII para ponteiros FILE*
    struct FileCloser {
        void operator()(FILE* fp) const noexcept {
            if (fp) {
                std::fclose(fp);
            }
        }
    };
    using UniqueFile = std::unique_ptr<FILE, FileCloser>;

    inline UniqueFile openFile(const char* path, const char* mode) {
        return UniqueFile(std::fopen(path, mode));
    }

#ifdef HAS_LIBCURL_HEADER
    // RAII para instâncias CURL* da libcurl
    struct CurlEasyDeleter {
        void operator()(CURL* handle) const noexcept {
            if (handle) {
                curl_easy_cleanup(handle);
            }
        }
    };
    using UniqueCurl = std::unique_ptr<CURL, CurlEasyDeleter>;

    // RAII para listas de cabeçalhos curl_slist*
    struct CurlSlistDeleter {
        void operator()(curl_slist* list) const noexcept {
            if (list) {
                curl_slist_free_all(list);
            }
        }
    };
    using UniqueCurlSlist = std::unique_ptr<curl_slist, CurlSlistDeleter>;

    // RAII para CURLSH* (cache compartilhado de sessões TLS e DNS)
    struct CurlShareDeleter {
        void operator()(CURLSH* share) const noexcept {
            if (share) {
                curl_share_cleanup(share);
            }
        }
    };
    using UniqueCurlShare = std::unique_ptr<CURLSH, CurlShareDeleter>;
#endif

    // RAII generico para saida antecipada segura (Scope Exit Guard)
    template <typename F>
    class ScopeGuard {
    public:
        explicit ScopeGuard(F&& func) : m_func(std::forward<F>(func)), m_active(true) {}
        ~ScopeGuard() {
            if (m_active) {
                m_func();
            }
        }

        ScopeGuard(const ScopeGuard&) = delete;
        ScopeGuard& operator=(const ScopeGuard&) = delete;
        ScopeGuard(ScopeGuard&& other) noexcept : m_func(std::move(other.m_func)), m_active(other.m_active) {
            other.m_active = false;
        }

    private:
        F m_func;
        bool m_active;
    };

    template <typename F>
    inline ScopeGuard<F> makeScopeGuard(F&& func) {
        return ScopeGuard<F>(std::forward<F>(func));
    }

} // namespace Core
