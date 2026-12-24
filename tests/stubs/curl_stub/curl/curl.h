#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CURL CURL;
typedef struct CURLSH CURLSH;
typedef long long curl_off_t;

typedef enum {
    CURLE_OK = 0,
    CURLE_COULDNT_RESOLVE_HOST = 6,
    CURLE_COULDNT_CONNECT = 7,
    CURLE_HTTP_RETURNED_ERROR = 22,
    CURLE_OPERATION_TIMEDOUT = 28,
    CURLE_ABORTED_BY_CALLBACK = 42,
    CURLE_UNKNOWN_OPTION = 48,
    CURLE_SSL_CACERT_BADFILE = 77
} CURLcode;

typedef enum {
    CURLSHE_OK = 0
} CURLSHcode;

typedef enum {
    CURL_LOCK_DATA_NONE = 0,
    CURL_LOCK_DATA_SHARE,
    CURL_LOCK_DATA_COOKIE,
    CURL_LOCK_DATA_DNS,
    CURL_LOCK_DATA_SSL_SESSION,
    CURL_LOCK_DATA_CONNECT,
    CURL_LOCK_DATA_PSL,
    CURL_LOCK_DATA_LAST
} curl_lock_data;

typedef enum {
    CURL_LOCK_ACCESS_NONE = 0,
    CURL_LOCK_ACCESS_SHARED = 1,
    CURL_LOCK_ACCESS_SINGLE = 2
} curl_lock_access;

typedef enum {
    CURLOPT_URL = 10002,
    CURLOPT_WRITEDATA = 10001,
    CURLOPT_WRITEFUNCTION = 20011,
    CURLOPT_READDATA = 10009,
    CURLOPT_SEEKDATA = 10168,
    CURLOPT_SEEKFUNCTION = 20167,
    CURLOPT_READFUNCTION = 20012,
    CURLOPT_HEADERDATA = 10029,
    CURLOPT_HEADERFUNCTION = 20079,
    CURLOPT_HTTPHEADER = 10023,
    CURLOPT_POSTFIELDS = 10015,
    CURLOPT_POSTFIELDSIZE = 60,
    CURLOPT_POSTFIELDSIZE_LARGE = 30120,
    CURLOPT_CUSTOMREQUEST = 10036,
    CURLOPT_POST = 47,
    CURLOPT_UPLOAD = 46,
    CURLOPT_INFILESIZE_LARGE = 30115,
    CURLOPT_NOSIGNAL = 99,
    CURLOPT_CONNECTTIMEOUT = 78,
    CURLOPT_LOW_SPEED_LIMIT = 19,
    CURLOPT_LOW_SPEED_TIME = 20,
    CURLOPT_TIMEOUT = 13,
    CURLOPT_SSL_VERIFYPEER = 64,
    CURLOPT_SSL_VERIFYHOST = 81,
    CURLOPT_CAINFO = 10065,
    CURLOPT_USERAGENT = 10018,
    CURLOPT_FOLLOWLOCATION = 52,
    CURLOPT_MAXREDIRS = 68,
    CURLOPT_XFERINFOFUNCTION = 20219,
    CURLOPT_XFERINFODATA = 10057,
    CURLOPT_NOPROGRESS = 43,
    CURLOPT_FAILONERROR = 45,
    CURLOPT_SHARE = 10100,
    CURLOPT_TCP_KEEPALIVE = 213,
    CURLOPT_TCP_KEEPIDLE = 214,
    CURLOPT_TCP_KEEPINTVL = 215
} CURLoption;

typedef enum {
    CURLINFO_RESPONSE_CODE = 0x200002
} CURLINFO;

typedef enum {
    CURLSHOPT_SHARE = 1,
    CURLSHOPT_UNSHARE = 2,
    CURLSHOPT_LOCKFUNC = 3,
    CURLSHOPT_UNLOCKFUNC = 4,
    CURLSHOPT_USERDATA = 5
} CURLSHoption;

struct curl_slist {
    char* data;
    struct curl_slist* next;
};

#ifndef CURL_GLOBAL_DEFAULT
#define CURL_GLOBAL_DEFAULT 3L
#endif
#ifndef CURL_SEEKFUNC_OK
#define CURL_SEEKFUNC_OK 0
#define CURL_SEEKFUNC_CANTSEEK 2
#endif

#ifndef CURL_READFUNC_ABORT
#define CURL_READFUNC_ABORT ((size_t)0x10000000)
#endif

static inline CURLcode curl_global_init(long flags) { (void)flags; return CURLE_OK; }
static inline void curl_global_cleanup(void) {}
static inline CURL* curl_easy_init(void) { return NULL; }
static inline void curl_easy_reset(CURL* handle) { (void)handle; }
static inline void curl_easy_cleanup(CURL* handle) { (void)handle; }
static inline CURLcode curl_easy_perform(CURL* handle) { (void)handle; return CURLE_COULDNT_CONNECT; }
static inline const char* curl_easy_strerror(CURLcode code) { (void)code; return "curl stub"; }
static inline char* curl_easy_escape(CURL* handle, const char* str, int len) {
    (void)handle;
    (void)str;
    (void)len;
    return NULL;
}
static inline void curl_free(void* p) { (void)p; }

static inline CURLcode curl_easy_setopt(CURL* handle, CURLoption opt, ...) {
    (void)handle;
    (void)opt;
    return CURLE_OK;
}
static inline CURLcode curl_easy_getinfo(CURL* handle, CURLINFO info, ...) {
    (void)handle;
    (void)info;
    return CURLE_OK;
}

static inline CURLSH* curl_share_init(void) { return NULL; }
static inline void curl_share_cleanup(CURLSH* sh) { (void)sh; }
static inline CURLSHcode curl_share_setopt(CURLSH* sh, CURLSHoption opt, ...) {
    (void)sh;
    (void)opt;
    return CURLSHE_OK;
}

static inline struct curl_slist* curl_slist_append(struct curl_slist* list, const char* s) {
    (void)s;
    return list;
}
static inline void curl_slist_free_all(struct curl_slist* list) { (void)list; }

#ifdef __cplusplus
}
#endif
