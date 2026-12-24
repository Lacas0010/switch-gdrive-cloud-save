#pragma once

/*
 * Header mínimo compatível com ABI da zlib1.dll (1.3.2) para compilação de
 * testes unitários em host Windows quando <zlib.h> não está nos includes do sistema.
 */
#define ZLIB_VERSION "1.3.2"
#define ZLIB_VERNUM 0x1320

#define Z_NULL 0
#define Z_NO_FLUSH 0
#define Z_FINISH 4

#define Z_OK 0
#define Z_STREAM_END 1
#define Z_NEED_DICT 2
#define Z_ERRNO (-1)
#define Z_STREAM_ERROR (-2)
#define Z_DATA_ERROR (-3)
#define Z_MEM_ERROR (-4)
#define Z_BUF_ERROR (-5)
#define Z_VERSION_ERROR (-6)

#define Z_DEFAULT_COMPRESSION (-1)
#define Z_DEFAULT_STRATEGY 0
#define Z_DEFLATED 8
#define MAX_WBITS 15

#ifdef __cplusplus
extern "C" {
#endif

typedef unsigned char Bytef;
typedef unsigned int uInt;
typedef unsigned long uLong;
typedef void* voidpf;

typedef voidpf (*alloc_func)(voidpf opaque, uInt items, uInt size);
typedef void (*free_func)(voidpf opaque, voidpf address);

struct internal_state;

typedef struct z_stream_s {
    const Bytef* next_in;
    uInt avail_in;
    uLong total_in;

    Bytef* next_out;
    uInt avail_out;
    uLong total_out;

    const char* msg;
    struct internal_state* state;

    alloc_func zalloc;
    free_func zfree;
    voidpf opaque;

    int data_type;
    uLong adler;
    uLong reserved;
} z_stream;

typedef z_stream* z_streamp;

__declspec(dllimport) uLong __cdecl crc32(uLong crc, const Bytef* buf, uInt len);
__declspec(dllimport) int __cdecl deflateInit2_(
    z_streamp strm,
    int level,
    int method,
    int windowBits,
    int memLevel,
    int strategy,
    const char* version,
    int stream_size
);
__declspec(dllimport) int __cdecl deflate(z_streamp strm, int flush);
__declspec(dllimport) int __cdecl deflateEnd(z_streamp strm);

__declspec(dllimport) int __cdecl inflateInit2_(
    z_streamp strm,
    int windowBits,
    const char* version,
    int stream_size
);
__declspec(dllimport) int __cdecl inflate(z_streamp strm, int flush);
__declspec(dllimport) int __cdecl inflateEnd(z_streamp strm);
__declspec(dllimport) int __cdecl inflateReset(z_streamp strm);
__declspec(dllimport) int __cdecl deflateReset(z_streamp strm);

#define deflateInit2(strm, level, method, windowBits, memLevel, strategy) \
    deflateInit2_((strm), (level), (method), (windowBits), (memLevel), (strategy), \
                  ZLIB_VERSION, (int)sizeof(z_stream))

#define inflateInit2(strm, windowBits) \
    inflateInit2_((strm), (windowBits), ZLIB_VERSION, (int)sizeof(z_stream))

#ifdef __cplusplus
}
#endif
