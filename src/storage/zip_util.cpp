#include "zip_util.hpp"
#include "sha256.hpp"
#include "../utils/log.hpp"
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <zlib.h>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_SYS(p) _mkdir(p)
#else
#define MKDIR_SYS(p) mkdir(p, 0777)
#endif

namespace Storage {

namespace {
#pragma pack(push, 1)
    struct LocalHeader {
        uint32_t signature;       // 0x04034b50
        uint16_t version_needed;  // 20
        uint16_t flags;           // 0
        uint16_t method;          // 8 (Deflate)
        uint16_t mod_time;
        uint16_t mod_date;
        uint32_t crc32;
        uint32_t compressed_size;
        uint32_t uncompressed_size;
        uint16_t filename_len;
        uint16_t extra_len;
    };

    struct CentralHeader {
        uint32_t signature;       // 0x02014b50
        uint16_t version_made_by; // 20
        uint16_t version_needed;  // 20
        uint16_t flags;
        uint16_t method;
        uint16_t mod_time;
        uint16_t mod_date;
        uint32_t crc32;
        uint32_t compressed_size;
        uint32_t uncompressed_size;
        uint16_t filename_len;
        uint16_t extra_len;
        uint16_t comment_len;
        uint16_t disk_start;
        uint16_t internal_attr;
        uint32_t external_attr;
        uint32_t local_header_offset;
    };

    struct EndOfCentralDir {
        uint32_t signature;       // 0x06054b50
        uint16_t disk_num;
        uint16_t cd_start_disk;
        uint16_t records_on_disk;
        uint16_t total_records;
        uint32_t cd_size;
        uint32_t cd_offset;
        uint16_t comment_len;
    };
#pragma pack(pop)

    static_assert(offsetof(LocalHeader, compressed_size) == offsetof(LocalHeader, crc32) + sizeof(uint32_t),
                  "LocalHeader::compressed_size must immediately follow crc32");
    static_assert(offsetof(LocalHeader, uncompressed_size) == offsetof(LocalHeader, crc32) + 2U * sizeof(uint32_t),
                  "LocalHeader::uncompressed_size must immediately follow compressed_size");

    struct FileEntryMeta {
        std::string relPath;
        uint32_t crc32;
        uint32_t compressedSize;
        uint32_t uncompressedSize;
        uint32_t localOffset;
    };

    constexpr size_t STREAM_BUFFER_SIZE = 32 * 1024; // 32 KB blocks

    static void mkdirs(const std::string& path) {
        std::string cur;
        for (size_t i = 0; i < path.size(); ++i) {
            cur += path[i];
            if (path[i] == '/' || i == path.size() - 1) {
                MKDIR_SYS(cur.c_str());
            }
        }
    }
}

void ZipUtil::listFilesRecursive(
    std::string_view baseDir,
    std::string_view subDir,
    std::vector<std::string>& fileList
) {
    std::string fullDir(baseDir);
    if (!subDir.empty()) {
        if (!fullDir.empty() && fullDir.back() != '/') fullDir += '/';
        fullDir.append(subDir);
    }

    DIR* dir = opendir(fullDir.c_str());
    if (!dir) return;

    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
            continue;

        std::string entryRel = subDir.empty() ? entry->d_name : (std::string(subDir) + "/" + entry->d_name);
        std::string entryFull = fullDir + "/" + entry->d_name;

        struct stat st;
        if (stat(entryFull.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                listFilesRecursive(baseDir, entryRel, fileList);
            } else if (S_ISREG(st.st_mode)) {
                fileList.push_back(entryRel);
            }
        }
    }
    closedir(dir);
}

bool ZipUtil::cleanDirectory(std::string_view dirPath) {
    std::string base(dirPath);
    if (base.empty()) return false;
    if (base.back() != '/') base += '/';

    DIR* dir = opendir(base.c_str());
    if (!dir) return false;

    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
            continue;

        std::string fullPath = base + entry->d_name;
        struct stat st;
        if (stat(fullPath.c_str(), &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                cleanDirectory(fullPath);
                rmdir(fullPath.c_str());
            } else {
                std::remove(fullPath.c_str());
            }
        }
    }
    closedir(dir);
    return true;
}

bool ZipUtil::calculateFileCrc32(std::string_view filePath, u32& outCrc) {
    std::string pathStr(filePath);
    auto fp = Core::openFile(pathStr.c_str(), "rb");
    if (!fp) return false;

    std::vector<unsigned char> buffer(STREAM_BUFFER_SIZE);
    uLong crc = crc32(0L, Z_NULL, 0);

    size_t bytesRead = 0;
    while ((bytesRead = std::fread(buffer.data(), 1, STREAM_BUFFER_SIZE, fp.get())) > 0) {
        crc = crc32(crc, buffer.data(), static_cast<uInt>(bytesRead));
    }

    outCrc = static_cast<u32>(crc);
    return true;
}

bool ZipUtil::inspectZipUncompressedSize(
    std::string_view zipPath,
    uint64_t& outUncompressedBytes,
    uint64_t& outFileCount
) {
    outUncompressedBytes = 0;
    outFileCount = 0;

    std::string zipPathStr(zipPath);
    auto fp = Core::openFile(zipPathStr.c_str(), "rb");
    if (!fp) return false;

    if (std::fseek(fp.get(), 0, SEEK_END) != 0) return false;
    long fileSize = std::ftell(fp.get());
    if (fileSize < static_cast<long>(sizeof(EndOfCentralDir))) {
        return false;
    }

    long searchLen = std::min(fileSize, 65536L + static_cast<long>(sizeof(EndOfCentralDir)));
    long searchStart = fileSize - searchLen;
    if (std::fseek(fp.get(), searchStart, SEEK_SET) != 0) return false;

    std::vector<unsigned char> searchBuf(static_cast<size_t>(searchLen));
    if (std::fread(searchBuf.data(), 1, static_cast<size_t>(searchLen), fp.get()) != static_cast<size_t>(searchLen)) {
        return false;
    }

    long eocdOffset = -1;
    for (long i = searchLen - static_cast<long>(sizeof(EndOfCentralDir)); i >= 0; --i) {
        uint32_t sig = 0;
        std::memcpy(&sig, &searchBuf[static_cast<size_t>(i)], sizeof(uint32_t));
        if (sig == 0x06054b50U) {
            eocdOffset = searchStart + i;
            break;
        }
    }
    if (eocdOffset < 0) return false;

    if (std::fseek(fp.get(), eocdOffset, SEEK_SET) != 0) return false;
    EndOfCentralDir eocd{};
    if (std::fread(&eocd, sizeof(EndOfCentralDir), 1, fp.get()) != 1) {
        return false;
    }

    if (static_cast<uint64_t>(eocd.cd_offset) + static_cast<uint64_t>(eocd.cd_size) > static_cast<uint64_t>(fileSize)) {
        return false;
    }

    if (std::fseek(fp.get(), static_cast<long>(eocd.cd_offset), SEEK_SET) != 0) return false;
    for (uint16_t i = 0; i < eocd.total_records; ++i) {
        CentralHeader ch{};
        if (std::fread(&ch, sizeof(CentralHeader), 1, fp.get()) != 1 || ch.signature != 0x02014b50U) {
            return false;
        }
        long skipBytes = static_cast<long>(ch.filename_len) + static_cast<long>(ch.extra_len) + static_cast<long>(ch.comment_len);
        if (skipBytes > 0 && std::fseek(fp.get(), skipBytes, SEEK_CUR) != 0) {
            return false;
        }
        outUncompressedBytes += static_cast<uint64_t>(ch.uncompressed_size);
        ++outFileCount;
    }

    return true;
}

bool ZipUtil::zipDirectory(
    std::string_view sourceDir,
    std::string_view outZipPath,
    const std::atomic<bool>* cancelToken,
    ProgressCallback onProgress
) {
    std::vector<std::string> fileList;
    listFilesRecursive(sourceDir, "", fileList);

    if (fileList.empty()) {
        return false;
    }

    std::string outZipStr(outZipPath);
    auto outZip = Core::openFile(outZipStr.c_str(), "wb");
    if (!outZip) return false;

    bool completed = false;
    auto outZipCleanup = Core::makeScopeGuard([&]() {
        if (!completed) {
            outZip.reset();
            std::remove(outZipStr.c_str());
        }
    });

    std::vector<unsigned char> inBuffer(STREAM_BUFFER_SIZE);
    std::vector<unsigned char> outBuffer(STREAM_BUFFER_SIZE);
    std::vector<FileEntryMeta> entries;
    entries.reserve(fileList.size());

    const size_t totalFiles = fileList.size();

    for (size_t fIdx = 0; fIdx < totalFiles; ++fIdx) {
        if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
            return false;
        }

        const auto& relPath = fileList[fIdx];
        if (onProgress) {
            onProgress(relPath, static_cast<float>(fIdx) / static_cast<float>(totalFiles));
        }

        std::string fullPath(sourceDir);
        if (!fullPath.empty() && fullPath.back() != '/') fullPath += '/';
        fullPath += relPath;

        auto inFile = Core::openFile(fullPath.c_str(), "rb");
        if (!inFile) continue;

        long rawLocalOffset = std::ftell(outZip.get());
        if (rawLocalOffset < 0) return false;
        uint32_t localOffset = static_cast<uint32_t>(rawLocalOffset);

        LocalHeader lh{};
        lh.signature = 0x04034b50;
        lh.version_needed = 20;
        lh.flags = 0;
        lh.method = 8; // Deflate
        lh.filename_len = static_cast<uint16_t>(relPath.size());
        lh.extra_len = 0;

        if (std::fwrite(&lh, sizeof(LocalHeader), 1, outZip.get()) != 1) return false;
        if (!relPath.empty() && std::fwrite(relPath.data(), 1, relPath.size(), outZip.get()) != relPath.size()) {
            return false;
        }

        long rawCompStart = std::ftell(outZip.get());
        if (rawCompStart < 0) return false;
        uint32_t compressedStart = static_cast<uint32_t>(rawCompStart);

        z_stream strm{};
        if (deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
            return false;
        }
        auto deflateGuard = Core::makeScopeGuard([&strm]() {
            deflateEnd(&strm);
        });

        uLong crcVal = crc32(0L, Z_NULL, 0);
        uint32_t uncompressedSize = 0;

        while (true) {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                return false;
            }

            size_t bytesRead = std::fread(inBuffer.data(), 1, STREAM_BUFFER_SIZE, inFile.get());
            if (std::ferror(inFile.get())) {
                return false;
            }
            if (bytesRead > 0) {
                crcVal = crc32(crcVal, inBuffer.data(), static_cast<uInt>(bytesRead));
                uncompressedSize += static_cast<uint32_t>(bytesRead);
            }

            strm.avail_in = static_cast<uInt>(bytesRead);
            strm.next_in = inBuffer.data();
            int flush = (bytesRead < STREAM_BUFFER_SIZE) ? Z_FINISH : Z_NO_FLUSH;

            int ret = Z_OK;
            do {
                strm.avail_out = static_cast<uInt>(STREAM_BUFFER_SIZE);
                strm.next_out = outBuffer.data();
                ret = deflate(&strm, flush);
                size_t have = STREAM_BUFFER_SIZE - strm.avail_out;
                if (have > 0) {
                    if (std::fwrite(outBuffer.data(), 1, have, outZip.get()) != have) {
                        return false;
                    }
                }
            } while (strm.avail_out == 0 && ret != Z_STREAM_END);

            if (flush == Z_FINISH || ret == Z_STREAM_END) {
                break;
            }
        }

        deflateGuard.dismiss();
        deflateEnd(&strm);
        inFile.reset();

        long rawCompEnd = std::ftell(outZip.get());
        if (rawCompEnd < rawCompStart) return false;
        uint32_t compressedEnd = static_cast<uint32_t>(rawCompEnd);
        uint32_t compressedSize = compressedEnd - compressedStart;

        const uint32_t patchedMeta[3] = {
            static_cast<uint32_t>(crcVal),
            compressedSize,
            uncompressedSize
        };
        if (std::fseek(outZip.get(), static_cast<long>(localOffset + offsetof(LocalHeader, crc32)), SEEK_SET) != 0) {
            return false;
        }
        if (std::fwrite(patchedMeta, sizeof(uint32_t), 3U, outZip.get()) != 3U) {
            return false;
        }
        if (std::fseek(outZip.get(), static_cast<long>(compressedEnd), SEEK_SET) != 0) {
            return false;
        }

        FileEntryMeta meta;
        meta.relPath = relPath;
        meta.crc32 = static_cast<uint32_t>(crcVal);
        meta.compressedSize = compressedSize;
        meta.uncompressedSize = uncompressedSize;
        meta.localOffset = localOffset;
        entries.push_back(std::move(meta));
    }

    long rawCdOffset = std::ftell(outZip.get());
    if (rawCdOffset < 0) return false;
    uint32_t cdOffset = static_cast<uint32_t>(rawCdOffset);

    for (const auto& meta : entries) {
        CentralHeader ch{};
        ch.signature = 0x02014b50;
        ch.version_made_by = 20;
        ch.version_needed = 20;
        ch.flags = 0;
        ch.method = 8;
        ch.crc32 = meta.crc32;
        ch.compressed_size = meta.compressedSize;
        ch.uncompressed_size = meta.uncompressedSize;
        ch.filename_len = static_cast<uint16_t>(meta.relPath.size());
        ch.local_header_offset = meta.localOffset;

        if (std::fwrite(&ch, sizeof(CentralHeader), 1, outZip.get()) != 1) return false;
        if (!meta.relPath.empty() &&
            std::fwrite(meta.relPath.data(), 1, meta.relPath.size(), outZip.get()) != meta.relPath.size()) {
            return false;
        }
    }

    long rawCdEnd = std::ftell(outZip.get());
    if (rawCdEnd < rawCdOffset) return false;
    uint32_t cdEnd = static_cast<uint32_t>(rawCdEnd);
    uint32_t cdSize = cdEnd - cdOffset;

    EndOfCentralDir eocd{};
    eocd.signature = 0x06054b50;
    eocd.records_on_disk = static_cast<uint16_t>(entries.size());
    eocd.total_records = static_cast<uint16_t>(entries.size());
    eocd.cd_size = cdSize;
    eocd.cd_offset = cdOffset;

    if (std::fwrite(&eocd, sizeof(EndOfCentralDir), 1, outZip.get()) != 1) return false;
    if (std::fflush(outZip.get()) != 0 || std::ferror(outZip.get())) return false;

    completed = true;
    return true;
}

bool ZipUtil::isSafeArchiveEntryPath(std::string_view entryName) noexcept {
    if (entryName.empty()) {
        return false;
    }
    if (entryName.front() == '/') {
        return false;
    }

    for (unsigned char ch : entryName) {
        if (ch < 0x20U || ch == '\\' || ch == ':') {
            return false;
        }
    }

    // Remove no máximo uma barra final legítima para entradas de diretório
    std::string_view trimmed = entryName;
    if (trimmed.back() == '/') {
        trimmed.remove_suffix(1U);
        if (trimmed.empty()) {
            return false;
        }
    }

    size_t segmentCount = 0;
    size_t pos = 0;
    while (pos <= trimmed.size()) {
        size_t slash = trimmed.find('/', pos);
        std::string_view seg = (slash == std::string_view::npos)
            ? trimmed.substr(pos)
            : trimmed.substr(pos, slash - pos);

        // Rejeita barras duplas, barras finais extras, "." e ".."
        if (seg.empty() || seg == "." || seg == "..") {
            return false;
        }
        ++segmentCount;

        if (slash == std::string_view::npos) {
            break;
        }
        pos = slash + 1U;
        if (pos == trimmed.size()) {
            return false;
        }
    }

    return segmentCount > 0U;
}

bool ZipUtil::resolveSafeExtractPath(
    std::string_view targetDir,
    std::string_view entryName,
    std::string& outSafePath
) {
    outSafePath.clear();
    if (!isSafeArchiveEntryPath(entryName)) {
        return false;
    }

    std::string normalizedBase(targetDir);
    for (char& ch : normalizedBase) {
        if (ch == '\\') {
            ch = '/';
        }
    }
    if (normalizedBase.empty()) {
        normalizedBase = "./";
    }
    while (normalizedBase.size() > 1U &&
           normalizedBase.back() == '/' &&
           normalizedBase[normalizedBase.size() - 2U] == '/') {
        // Preserva "save:/" ou "C:/", removendo apenas barras finais redundantes
        if (normalizedBase.size() >= 3U && normalizedBase[normalizedBase.size() - 3U] == ':') {
            break;
        }
        normalizedBase.pop_back();
    }
    if (normalizedBase.back() != '/') {
        normalizedBase.push_back('/');
    }

    std::string candidate = normalizedBase;
    candidate.append(entryName.data(), entryName.size());

    // Contenção estrita por prefixo terminando em '/' (evita colisão "/dest" vs "/dest_evil")
    if (candidate.size() <= normalizedBase.size() ||
        candidate.compare(0U, normalizedBase.size(), normalizedBase) != 0) {
        return false;
    }

    std::string_view relPart(candidate.data() + normalizedBase.size(), candidate.size() - normalizedBase.size());
    if (relPart.find('\\') != std::string_view::npos || relPart.find(':') != std::string_view::npos) {
        return false;
    }

    outSafePath = std::move(candidate);
    return true;
}

bool ZipUtil::unzipToDirectory(
    std::string_view zipPath,
    std::string_view targetDir,
    const std::atomic<bool>* cancelToken
) {
    std::string zipPathStr(zipPath);
    auto fp = Core::openFile(zipPathStr.c_str(), "rb");
    if (!fp) return false;

    if (std::fseek(fp.get(), 0, SEEK_END) != 0) return false;
    long fileSize = std::ftell(fp.get());
    if (fileSize < static_cast<long>(sizeof(EndOfCentralDir))) {
        return false;
    }

    long searchLen = std::min(fileSize, 65536L + static_cast<long>(sizeof(EndOfCentralDir)));
    long searchStart = fileSize - searchLen;
    if (std::fseek(fp.get(), searchStart, SEEK_SET) != 0) return false;

    std::vector<unsigned char> searchBuf(static_cast<size_t>(searchLen));
    if (std::fread(searchBuf.data(), 1, static_cast<size_t>(searchLen), fp.get()) != static_cast<size_t>(searchLen)) {
        return false;
    }

    long eocdOffset = -1;
    for (long i = searchLen - static_cast<long>(sizeof(EndOfCentralDir)); i >= 0; --i) {
        uint32_t sig = 0;
        std::memcpy(&sig, &searchBuf[static_cast<size_t>(i)], sizeof(uint32_t));
        if (sig == 0x06054b50U) {
            eocdOffset = searchStart + i;
            break;
        }
    }

    if (eocdOffset < 0) {
        return false;
    }

    if (std::fseek(fp.get(), eocdOffset, SEEK_SET) != 0) return false;
    EndOfCentralDir eocd{};
    if (std::fread(&eocd, sizeof(EndOfCentralDir), 1, fp.get()) != 1) {
        return false;
    }
    if (static_cast<uint64_t>(eocd.cd_offset) >= static_cast<uint64_t>(fileSize)) {
        return false;
    }

    // Passo 1 (Pré-validação fail-closed): valida TODAS as entradas antes de criar pastas ou abrir arquivos
    if (std::fseek(fp.get(), static_cast<long>(eocd.cd_offset), SEEK_SET) != 0) return false;
    for (uint16_t i = 0; i < eocd.total_records; ++i) {
        if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
            return false;
        }
        CentralHeader ch{};
        if (std::fread(&ch, sizeof(CentralHeader), 1, fp.get()) != 1 || ch.signature != 0x02014b50U) {
            return false;
        }
        std::string filename(ch.filename_len, '\0');
        if (ch.filename_len > 0 && std::fread(filename.data(), 1, ch.filename_len, fp.get()) != ch.filename_len) {
            return false;
        }
        if (ch.extra_len > 0 && std::fseek(fp.get(), ch.extra_len, SEEK_CUR) != 0) {
            return false;
        }
        if (ch.comment_len > 0 && std::fseek(fp.get(), ch.comment_len, SEEK_CUR) != 0) {
            return false;
        }

        std::string safeCheck;
        if (!resolveSafeExtractPath(targetDir, filename, safeCheck)) {
            Utils::Logger::log("SECURITY", "Extração ZIP bloqueada (Zip Slip / caminho inseguro): " + filename);
            return false;
        }
    }

    // Passo 2: Extração segura em disco com limpeza automática de parciais se falhar ou cancelar
    if (std::fseek(fp.get(), static_cast<long>(eocd.cd_offset), SEEK_SET) != 0) return false;
    std::vector<unsigned char> inBuffer(STREAM_BUFFER_SIZE);
    std::vector<unsigned char> outBuffer(STREAM_BUFFER_SIZE);
    std::vector<std::string> createdFiles;
    Core::UniqueFile outFp;
    bool completed = false;

    auto extractCleanupGuard = Core::makeScopeGuard([&]() {
        if (!completed) {
            outFp.reset();
            for (const auto& f : createdFiles) {
                std::remove(f.c_str());
            }
        }
    });

    for (uint16_t i = 0; i < eocd.total_records; ++i) {
        if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
            return false;
        }

        CentralHeader ch{};
        if (std::fread(&ch, sizeof(CentralHeader), 1, fp.get()) != 1 || ch.signature != 0x02014b50U) {
            return false;
        }

        std::string filename(ch.filename_len, '\0');
        if (ch.filename_len > 0 && std::fread(filename.data(), 1, ch.filename_len, fp.get()) != ch.filename_len) {
            return false;
        }

        if (ch.extra_len > 0 && std::fseek(fp.get(), ch.extra_len, SEEK_CUR) != 0) return false;
        if (ch.comment_len > 0 && std::fseek(fp.get(), ch.comment_len, SEEK_CUR) != 0) return false;

        long nextCdPos = std::ftell(fp.get());
        if (nextCdPos < 0) return false;

        std::string fullOut;
        if (!resolveSafeExtractPath(targetDir, filename, fullOut)) {
            Utils::Logger::log("SECURITY", "Extração ZIP bloqueada (Zip Slip / caminho inseguro): " + filename);
            return false;
        }

        if (filename.back() == '/') {
            mkdirs(fullOut);
            if (std::fseek(fp.get(), nextCdPos, SEEK_SET) != 0) return false;
            continue;
        }

        size_t lastSlash = fullOut.rfind('/');
        if (lastSlash != std::string::npos) {
            mkdirs(fullOut.substr(0, lastSlash));
        }

        if (static_cast<uint64_t>(ch.local_header_offset) + sizeof(LocalHeader) > static_cast<uint64_t>(fileSize)) {
            return false;
        }
        if (std::fseek(fp.get(), static_cast<long>(ch.local_header_offset), SEEK_SET) != 0) return false;
        LocalHeader lh{};
        if (std::fread(&lh, sizeof(LocalHeader), 1, fp.get()) != 1 || lh.signature != 0x04034b50U) {
            return false;
        }

        if (std::fseek(fp.get(), static_cast<long>(lh.filename_len) + static_cast<long>(lh.extra_len), SEEK_CUR) != 0) {
            return false;
        }

        outFp = Core::openFile(fullOut.c_str(), "wb");
        if (!outFp) {
            return false;
        }
        createdFiles.push_back(fullOut);

        if (ch.method == 0) { // Store
            size_t remaining = ch.uncompressed_size;
            while (remaining > 0) {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                    return false;
                }
                size_t toRead = std::min(remaining, STREAM_BUFFER_SIZE);
                size_t r = std::fread(inBuffer.data(), 1, toRead, fp.get());
                if (r == 0) {
                    return false;
                }
                if (std::fwrite(inBuffer.data(), 1, r, outFp.get()) != r) {
                    return false;
                }
                remaining -= r;
            }
        } else if (ch.method == 8) { // Deflate
            z_stream strm{};
            if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) {
                return false;
            }
            auto inflateGuard = Core::makeScopeGuard([&strm]() {
                inflateEnd(&strm);
            });

            size_t remainingComp = ch.compressed_size;
            int ret = Z_OK;
            while (remainingComp > 0 && ret != Z_STREAM_END) {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                    return false;
                }
                size_t toRead = std::min(remainingComp, STREAM_BUFFER_SIZE);
                size_t r = std::fread(inBuffer.data(), 1, toRead, fp.get());
                if (r == 0) {
                    return false;
                }
                remainingComp -= r;

                strm.avail_in = static_cast<uInt>(r);
                strm.next_in = inBuffer.data();

                do {
                    strm.avail_out = static_cast<uInt>(STREAM_BUFFER_SIZE);
                    strm.next_out = outBuffer.data();
                    ret = inflate(&strm, Z_NO_FLUSH);
                    if (ret == Z_STREAM_ERROR || ret == Z_NEED_DICT || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR) {
                        return false;
                    }
                    size_t have = STREAM_BUFFER_SIZE - strm.avail_out;
                    if (have > 0) {
                        if (std::fwrite(outBuffer.data(), 1, have, outFp.get()) != have) {
                            return false;
                        }
                    }
                } while (strm.avail_out == 0 && ret != Z_STREAM_END);
            }

            if (ch.uncompressed_size > 0 && ret != Z_STREAM_END) {
                return false;
            }
        } else {
            return false;
        }

        if (std::fflush(outFp.get()) != 0 || std::ferror(outFp.get())) {
            return false;
        }
        outFp.reset();
        if (std::fseek(fp.get(), nextCdPos, SEEK_SET) != 0) return false;
    }

    completed = true;
    return true;
}

std::string ZipUtil::formatCrc32Hex(u32 crc) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%08X", static_cast<unsigned int>(crc));
    return std::string(buf);
}

bool ZipUtil::parseCrc32Hex(std::string_view hexStr, u32& outCrc) noexcept {
    while (!hexStr.empty() && (hexStr.front() == ' ' || hexStr.front() == '\t')) {
        hexStr.remove_prefix(1);
    }
    while (!hexStr.empty() && (hexStr.back() == ' ' || hexStr.back() == '\t')) {
        hexStr.remove_suffix(1);
    }
    if (hexStr.size() >= 2 && hexStr[0] == '0' && (hexStr[1] == 'x' || hexStr[1] == 'X')) {
        hexStr.remove_prefix(2);
    }
    if (hexStr.empty() || hexStr.size() > 8) return false;

    uint32_t val = 0;
    for (char c : hexStr) {
        val <<= 4;
        if (c >= '0' && c <= '9') val |= static_cast<uint32_t>(c - '0');
        else if (c >= 'a' && c <= 'f') val |= static_cast<uint32_t>(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') val |= static_cast<uint32_t>(c - 'A' + 10);
        else return false;
    }
    outCrc = val;
    return true;
}

namespace {
    bool computeDirectoryDigestsImpl(
        std::string_view dirPath,
        std::string* outSha256Hex,
        u32* outCrc,
        uint64_t& outTotalBytes,
        uint64_t& outFileCount,
        const std::atomic<bool>* cancelToken
    ) {
        if (outSha256Hex) outSha256Hex->clear();
        if (outCrc) *outCrc = 0;
        outTotalBytes = 0;
        outFileCount = 0;

        std::vector<std::string> files;
        ZipUtil::listFilesRecursive(dirPath, "", files);
        if (files.empty()) {
            return false;
        }

        struct NormalizedEntry {
            std::string normalized;
            std::string original;
        };
        std::vector<NormalizedEntry> entries;
        entries.reserve(files.size());
        for (const auto& f : files) {
            std::string norm = f;
            for (char& ch : norm) {
                if (ch == '\\') ch = '/';
            }
            entries.push_back({std::move(norm), f});
        }
        std::sort(entries.begin(), entries.end(), [](const NormalizedEntry& a, const NormalizedEntry& b) {
            return a.normalized < b.normalized;
        });

        constexpr size_t kDigestBufferSize = 64U * 1024U;
        std::vector<unsigned char> buffer(kDigestBufferSize);
        Sha256 sha;
        uLong runningCrc = crc32(0L, Z_NULL, 0);

        std::string base(dirPath);
        if (!base.empty() && base.back() != '/' && base.back() != '\\') {
            base.push_back('/');
        }

        for (const auto& item : entries) {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                return false;
            }

            std::string fullPath = base + item.original;
            struct stat st{};
            if (outSha256Hex != nullptr && stat(fullPath.c_str(), &st) != 0) {
                return false;
            }

            auto fp = Core::openFile(fullPath.c_str(), "rb");
            if (!fp) {
                return false;
            }

            const unsigned char nul = 0U;
            if (outCrc) {
                runningCrc = crc32(
                    runningCrc,
                    reinterpret_cast<const unsigned char*>(item.normalized.data()),
                    static_cast<uInt>(item.normalized.size())
                );
                runningCrc = crc32(runningCrc, &nul, 1);
            }
            if (outSha256Hex) {
                sha.update("FILE\0", 5U);
                sha.updateString(item.normalized);
                sha.update(&nul, 1U);
                std::string sizeTag = std::to_string(static_cast<unsigned long long>(st.st_size));
                sha.updateString(sizeTag);
                sha.update(&nul, 1U);
            }

            size_t bytesRead = 0;
            while ((bytesRead = std::fread(buffer.data(), 1, kDigestBufferSize, fp.get())) > 0) {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                    return false;
                }
                if (outCrc) {
                    runningCrc = crc32(runningCrc, buffer.data(), static_cast<uInt>(bytesRead));
                }
                if (outSha256Hex) {
                    sha.update(buffer.data(), bytesRead);
                }
                outTotalBytes += static_cast<uint64_t>(bytesRead);
            }
            if (std::ferror(fp.get())) {
                return false;
            }

            if (outCrc) {
                runningCrc = crc32(runningCrc, &nul, 1);
            }
            if (outSha256Hex) {
                const unsigned char nl = '\n';
                sha.update(&nl, 1U);
            }
            ++outFileCount;
        }

        if (outCrc) {
            *outCrc = static_cast<u32>(runningCrc);
        }
        if (outSha256Hex) {
            *outSha256Hex = sha.finalizeHex();
            return (outFileCount > 0 && outSha256Hex->size() == 64U);
        }
        return outFileCount > 0;
    }
} // namespace

bool ZipUtil::calculateDirectoryDigest(
    std::string_view dirPath,
    std::string& outSha256Hex,
    u32& outCrc,
    uint64_t& outTotalBytes,
    uint64_t& outFileCount,
    const std::atomic<bool>* cancelToken
) {
    return computeDirectoryDigestsImpl(
        dirPath,
        &outSha256Hex,
        &outCrc,
        outTotalBytes,
        outFileCount,
        cancelToken
    );
}

bool ZipUtil::calculateDirectoryCrc32(
    std::string_view dirPath,
    u32& outCrc,
    uint64_t& outTotalBytes,
    const std::atomic<bool>* cancelToken
) {
    uint64_t fileCount = 0;
    return computeDirectoryDigestsImpl(
        dirPath,
        nullptr,
        &outCrc,
        outTotalBytes,
        fileCount,
        cancelToken
    );
}

bool ZipUtil::calculateDirectorySha256(
    std::string_view dirPath,
    std::string& outSha256Hex,
    uint64_t& outTotalBytes,
    uint64_t& outFileCount,
    const std::atomic<bool>* cancelToken
) {
    return computeDirectoryDigestsImpl(
        dirPath,
        &outSha256Hex,
        nullptr,
        outTotalBytes,
        outFileCount,
        cancelToken
    );
}

bool ZipUtil::verifyZipIntegrity(
    std::string_view zipPath,
    uint64_t* outUncompressedBytes,
    uint64_t* outFileCount,
    std::string* outError,
    const std::atomic<bool>* cancelToken
) {
    if (outUncompressedBytes) *outUncompressedBytes = 0;
    if (outFileCount) *outFileCount = 0;
    if (outError) outError->clear();

    std::string zipPathStr(zipPath);
    auto fp = Core::openFile(zipPathStr.c_str(), "rb");
    if (!fp) {
        if (outError) *outError = "Arquivo ZIP não encontrado para validação de integridade.";
        return false;
    }

    if (std::fseek(fp.get(), 0, SEEK_END) != 0) {
        if (outError) *outError = "Falha ao ler tamanho do arquivo ZIP.";
        return false;
    }
    long fileSize = std::ftell(fp.get());
    if (fileSize <= 0) {
        if (outError) *outError = "Arquivo ZIP vazio (0 bytes).";
        return false;
    }
    if (fileSize < static_cast<long>(sizeof(EndOfCentralDir))) {
        if (outError) *outError = "Arquivo ZIP truncado (menor que o rodapé EOCD).";
        return false;
    }

    long searchLen = std::min(fileSize, 65536L + static_cast<long>(sizeof(EndOfCentralDir)));
    long searchStart = fileSize - searchLen;
    std::fseek(fp.get(), searchStart, SEEK_SET);

    std::vector<unsigned char> searchBuf(static_cast<size_t>(searchLen));
    if (std::fread(searchBuf.data(), 1, static_cast<size_t>(searchLen), fp.get()) != static_cast<size_t>(searchLen)) {
        if (outError) *outError = "Falha na leitura do rodapé PKZIP.";
        return false;
    }

    long eocdOffset = -1;
    for (long i = searchLen - static_cast<long>(sizeof(EndOfCentralDir)); i >= 0; --i) {
        uint32_t sig = 0;
        std::memcpy(&sig, &searchBuf[static_cast<size_t>(i)], sizeof(uint32_t));
        if (sig == 0x06054b50U) {
            eocdOffset = searchStart + i;
            break;
        }
    }

    if (eocdOffset < 0) {
        if (outError) *outError = "Assinatura PKZIP EOCD ausente (arquivo corrompido).";
        return false;
    }

    std::fseek(fp.get(), eocdOffset, SEEK_SET);
    EndOfCentralDir eocd{};
    if (std::fread(&eocd, sizeof(EndOfCentralDir), 1, fp.get()) != 1) {
        if (outError) *outError = "Falha ao ler cabeçalho EOCD do ZIP.";
        return false;
    }

    if (eocd.total_records == 0) {
        if (outError) *outError = "Arquivo ZIP sem entradas de save (0 arquivos).";
        return false;
    }
    if (static_cast<uint64_t>(eocd.cd_offset) >= static_cast<uint64_t>(fileSize)) {
        if (outError) *outError = "Offset do diretório central PKZIP inválido.";
        return false;
    }

    std::fseek(fp.get(), static_cast<long>(eocd.cd_offset), SEEK_SET);
    std::vector<unsigned char> inBuffer(STREAM_BUFFER_SIZE);
    std::vector<unsigned char> outBuffer(STREAM_BUFFER_SIZE);

    uint64_t totalUncomp = 0;
    uint64_t regularFiles = 0;

    for (uint16_t i = 0; i < eocd.total_records; ++i) {
        if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
            if (outError) *outError = "Validação de integridade cancelada.";
            return false;
        }

        CentralHeader ch{};
        if (std::fread(&ch, sizeof(CentralHeader), 1, fp.get()) != 1 || ch.signature != 0x02014b50U) {
            if (outError) *outError = "Cabeçalho central PKZIP inválido ou corrompido.";
            return false;
        }

        std::string filename(ch.filename_len, '\0');
        if (ch.filename_len > 0 && std::fread(filename.data(), 1, ch.filename_len, fp.get()) != ch.filename_len) {
            if (outError) *outError = "Nome de arquivo truncado no diretório central PKZIP.";
            return false;
        }
        if (!isSafeArchiveEntryPath(filename)) {
            if (outError) *outError = "Caminho inseguro detectado no arquivo ZIP (Zip Slip): " + filename;
            return false;
        }

        if (ch.extra_len > 0) std::fseek(fp.get(), ch.extra_len, SEEK_CUR);
        if (ch.comment_len > 0) std::fseek(fp.get(), ch.comment_len, SEEK_CUR);

        long nextCdPos = std::ftell(fp.get());
        if (!filename.empty() && filename.back() == '/') {
            std::fseek(fp.get(), nextCdPos, SEEK_SET);
            continue;
        }

        if (static_cast<uint64_t>(ch.local_header_offset) + sizeof(LocalHeader) > static_cast<uint64_t>(fileSize)) {
            if (outError) *outError = "Cabeçalho local fora dos limites do arquivo: " + filename;
            return false;
        }

        std::fseek(fp.get(), static_cast<long>(ch.local_header_offset), SEEK_SET);
        LocalHeader lh{};
        if (std::fread(&lh, sizeof(LocalHeader), 1, fp.get()) != 1 || lh.signature != 0x04034b50U) {
            if (outError) *outError = "Cabeçalho local PKZIP corrompido para: " + filename;
            return false;
        }
        std::fseek(fp.get(), lh.filename_len + lh.extra_len, SEEK_CUR);

        uLong computedCrc = crc32(0L, Z_NULL, 0);
        uint64_t decodedBytes = 0;

        if (ch.method == 0) {
            size_t remaining = ch.compressed_size;
            while (remaining > 0) {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                    if (outError) *outError = "Validação de integridade cancelada.";
                    return false;
                }
                size_t toRead = std::min(remaining, STREAM_BUFFER_SIZE);
                size_t r = std::fread(inBuffer.data(), 1, toRead, fp.get());
                if (r == 0) {
                    if (outError) *outError = "Fluxo Store truncado em: " + filename;
                    return false;
                }
                computedCrc = crc32(computedCrc, inBuffer.data(), static_cast<uInt>(r));
                decodedBytes += static_cast<uint64_t>(r);
                remaining -= r;
            }
        } else if (ch.method == 8) {
            z_stream strm{};
            if (inflateInit2(&strm, -MAX_WBITS) != Z_OK) {
                if (outError) *outError = "Falha ao inicializar zlib inflate.";
                return false;
            }
            auto inflateGuard = Core::makeScopeGuard([&strm]() {
                inflateEnd(&strm);
            });

            size_t remainingComp = ch.compressed_size;
            int ret = Z_OK;
            while (remainingComp > 0 && ret != Z_STREAM_END) {
                if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                    if (outError) *outError = "Validação de integridade cancelada.";
                    return false;
                }
                size_t toRead = std::min(remainingComp, STREAM_BUFFER_SIZE);
                size_t r = std::fread(inBuffer.data(), 1, toRead, fp.get());
                if (r == 0) {
                    if (outError) *outError = "Fluxo Deflate truncado em: " + filename;
                    return false;
                }
                remainingComp -= r;

                strm.avail_in = static_cast<uInt>(r);
                strm.next_in = inBuffer.data();

                do {
                    strm.avail_out = static_cast<uInt>(STREAM_BUFFER_SIZE);
                    strm.next_out = outBuffer.data();
                    ret = inflate(&strm, Z_NO_FLUSH);
                    if (ret == Z_STREAM_ERROR || ret == Z_NEED_DICT || ret == Z_DATA_ERROR || ret == Z_MEM_ERROR) {
                        if (outError) *outError = "Dados Deflate corrompidos em: " + filename;
                        return false;
                    }
                    size_t have = STREAM_BUFFER_SIZE - strm.avail_out;
                    if (have > 0) {
                        computedCrc = crc32(computedCrc, outBuffer.data(), static_cast<uInt>(have));
                        decodedBytes += static_cast<uint64_t>(have);
                    }
                } while (strm.avail_out == 0 && ret != Z_STREAM_END);
            }

            if (ch.uncompressed_size > 0 && ret != Z_STREAM_END) {
                if (outError) *outError = "Fluxo Deflate incompleto em: " + filename;
                return false;
            }
        } else {
            if (outError) *outError = "Método de compressão ZIP não suportado em: " + filename;
            return false;
        }

        if (decodedBytes != static_cast<uint64_t>(ch.uncompressed_size)) {
            if (outError) *outError = "Tamanho descomprimido divergente em: " + filename;
            return false;
        }
        if (static_cast<uint32_t>(computedCrc) != ch.crc32) {
            if (outError) *outError = "Checksum CRC32 inválido em: " + filename;
            return false;
        }

        totalUncomp += decodedBytes;
        ++regularFiles;
        std::fseek(fp.get(), nextCdPos, SEEK_SET);
    }

    if (regularFiles == 0 || totalUncomp == 0) {
        if (outError) *outError = "Pacote ZIP sem conteúdo válido de save (0 bytes descomprimidos).";
        return false;
    }

    if (outUncompressedBytes) *outUncompressedBytes = totalUncomp;
    if (outFileCount) *outFileCount = regularFiles;
    return true;
}

} // namespace Storage
