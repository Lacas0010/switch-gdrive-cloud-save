#include "zip_util.hpp"
#include "sha256.hpp"
#include "../utils/log.hpp"
#include <cstdio>
#include <cstring>
#include <cstddef>
#include <algorithm>
#include <functional>
#include <set>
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

    constexpr size_t STREAM_BUFFER_SIZE = 32 * 1024; // 32 KB blocks
    constexpr uint64_t kMaxZip32 = 0xFFFFFFFEULL;    // Limite do formato ZIP sem ZIP64
    constexpr size_t kMaxZipEntries = 0xFFFEU;

    bool isCancelled(const std::atomic<bool>* token) noexcept {
        return token && token->load(std::memory_order_relaxed);
    }

    void mkdirs(const std::string& path) {
        std::string cur;
        for (size_t i = 0; i < path.size(); ++i) {
            cur += path[i];
            if (path[i] == '/' || i == path.size() - 1) {
                MKDIR_SYS(cur.c_str());
            }
        }
    }

    uint64_t saveBlocks(uint64_t bytes) noexcept {
        return (bytes + ZipUtil::kSaveBlockBytes - 1U) / ZipUtil::kSaveBlockBytes;
    }

    struct ZipEntry {
        std::string name;
        uint16_t method = 0;
        uint32_t crc32 = 0;
        uint32_t compressedSize = 0;
        uint32_t uncompressedSize = 0;
        uint32_t localOffset = 0;

        bool isDirectory() const noexcept { return name.back() == '/'; }
    };

    // Leitor único de ZIP: inspeção, validação e extração passam pelas mesmas conferências
    class ZipReader {
    public:
        using Sink = std::function<bool(const unsigned char*, size_t)>;

        ZipReader() = default;
        ZipReader(const ZipReader&) = delete;
        ZipReader& operator=(const ZipReader&) = delete;
        ~ZipReader() {
            if (m_inflateReady) inflateEnd(&m_strm);
        }

        const std::vector<ZipEntry>& entries() const noexcept { return m_entries; }
        const std::string& error() const noexcept { return m_error; }

        // Lê o diretório central e valida TODAS as entradas antes de qualquer uso
        bool open(std::string_view path) {
            m_fp = Core::openFile(std::string(path).c_str(), "rb");
            if (!m_fp) return fail("Arquivo ZIP não encontrado.");
            if (std::fseek(m_fp.get(), 0, SEEK_END) != 0) return fail("Falha ao ler tamanho do arquivo ZIP.");
            const long fileSize = std::ftell(m_fp.get());
            if (fileSize <= 0) return fail("Arquivo ZIP vazio (0 bytes).");
            constexpr long kEocdSize = static_cast<long>(sizeof(EndOfCentralDir));
            if (fileSize < kEocdSize) return fail("Arquivo ZIP truncado (menor que o rodapé EOCD).");

            const long searchLen = std::min(fileSize, 65535L + kEocdSize);
            const long searchStart = fileSize - searchLen;
            std::vector<unsigned char> tail(static_cast<size_t>(searchLen));
            if (std::fseek(m_fp.get(), searchStart, SEEK_SET) != 0 ||
                std::fread(tail.data(), 1, tail.size(), m_fp.get()) != tail.size()) {
                return fail("Falha na leitura do rodapé PKZIP.");
            }
            EndOfCentralDir eocd{};
            long eocdOffset = -1;
            for (long i = searchLen - kEocdSize; i >= 0; --i) {
                std::memcpy(&eocd, &tail[static_cast<size_t>(i)], sizeof(eocd));
                if (eocd.signature == 0x06054b50U && i + kEocdSize + static_cast<long>(eocd.comment_len) <= searchLen) {
                    eocdOffset = searchStart + i;
                    break;
                }
            }
            if (eocdOffset < 0) return fail("Assinatura PKZIP EOCD ausente (arquivo corrompido).");
            if (static_cast<uint64_t>(eocd.cd_offset) + eocd.cd_size > static_cast<uint64_t>(eocdOffset)) {
                return fail("Offset do diretório central PKZIP inválido.");
            }
            m_dataEnd = eocd.cd_offset;

            if (std::fseek(m_fp.get(), static_cast<long>(eocd.cd_offset), SEEK_SET) != 0) return fail("Falha ao ler o diretório central PKZIP.");
            m_entries.reserve(eocd.total_records);
            std::set<std::string> seen;
            for (uint32_t i = 0; i < eocd.total_records; ++i) {
                CentralHeader ch{};
                if (std::fread(&ch, sizeof(ch), 1, m_fp.get()) != 1 || ch.signature != 0x02014b50U) {
                    return fail("Cabeçalho central PKZIP inválido ou corrompido.");
                }
                ZipEntry e;
                e.name.resize(ch.filename_len);
                if (ch.filename_len > 0 && std::fread(e.name.data(), 1, ch.filename_len, m_fp.get()) != ch.filename_len) {
                    return fail("Nome de arquivo truncado no diretório central PKZIP.");
                }
                const long skip = static_cast<long>(ch.extra_len) + static_cast<long>(ch.comment_len);
                if (skip > 0 && std::fseek(m_fp.get(), skip, SEEK_CUR) != 0) return fail("Diretório central PKZIP truncado.");
                if (!ZipUtil::isSafeArchiveEntryPath(e.name)) {
                    Utils::Logger::log("SECURITY", "ZIP bloqueado (Zip Slip / caminho inseguro): " + e.name);
                    return fail("Caminho inseguro detectado no arquivo ZIP (Zip Slip): " + e.name);
                }
                if (!seen.insert(e.name).second) return fail("Entrada duplicada no arquivo ZIP: " + e.name);
                if ((ch.flags & 1U) != 0U || (ch.method != 0U && ch.method != 8U)) {
                    return fail("Método de compressão ZIP não suportado em: " + e.name);
                }
                e.method = ch.method;
                e.crc32 = ch.crc32;
                e.compressedSize = ch.compressed_size;
                e.uncompressedSize = ch.uncompressed_size;
                e.localOffset = ch.local_header_offset;
                m_entries.push_back(std::move(e));
            }
            return true;
        }

        // Entrega o conteúdo em blocos de até 32 KB e confere tamanho e CRC32 no final
        bool read(const ZipEntry& e, const Sink& sink, const std::atomic<bool>* cancel) {
            LocalHeader lh{};
            if (static_cast<uint64_t>(e.localOffset) + sizeof(lh) > m_dataEnd) return fail("Cabeçalho local fora dos limites do arquivo: " + e.name);
            if (std::fseek(m_fp.get(), static_cast<long>(e.localOffset), SEEK_SET) != 0 ||
                std::fread(&lh, sizeof(lh), 1, m_fp.get()) != 1 || lh.signature != 0x04034b50U) {
                return fail("Cabeçalho local PKZIP corrompido para: " + e.name);
            }
            const uint64_t dataStart = static_cast<uint64_t>(e.localOffset) + sizeof(lh) + lh.filename_len + lh.extra_len;
            if (dataStart + e.compressedSize > m_dataEnd ||
                std::fseek(m_fp.get(), static_cast<long>(dataStart), SEEK_SET) != 0) {
                return fail("Dados fora dos limites do arquivo: " + e.name);
            }
            if (m_in.empty()) {
                m_in.resize(STREAM_BUFFER_SIZE);
                m_out.resize(STREAM_BUFFER_SIZE);
            }
            const bool deflated = e.method == 8U;
            if (deflated) {
                if (!m_inflateReady && inflateInit2(&m_strm, -MAX_WBITS) != Z_OK) return fail("Falha ao inicializar zlib inflate.");
                if (m_inflateReady) inflateReset(&m_strm);
                m_inflateReady = true;
            }

            uLong crc = crc32(0L, Z_NULL, 0);
            uint64_t decoded = 0;
            auto deliver = [&](const unsigned char* data, size_t n) {
                if (n == 0U) return true;
                decoded += n;
                if (decoded > e.uncompressedSize) return fail("Tamanho descomprimido divergente em: " + e.name);
                crc = crc32(crc, data, static_cast<uInt>(n));
                return !sink || sink(data, n) || fail("Falha ao gravar: " + e.name);
            };

            size_t remaining = e.compressedSize;
            int ret = Z_OK;
            while (remaining > 0 && ret != Z_STREAM_END) {
                if (isCancelled(cancel)) return fail("Operação cancelada.");
                const size_t n = std::fread(m_in.data(), 1, std::min(remaining, STREAM_BUFFER_SIZE), m_fp.get());
                if (n == 0) return fail("Arquivo ZIP truncado em: " + e.name);
                remaining -= n;
                if (!deflated) {
                    if (!deliver(m_in.data(), n)) return false;
                    continue;
                }
                m_strm.avail_in = static_cast<uInt>(n);
                m_strm.next_in = m_in.data();
                do {
                    m_strm.avail_out = static_cast<uInt>(STREAM_BUFFER_SIZE);
                    m_strm.next_out = m_out.data();
                    ret = inflate(&m_strm, Z_NO_FLUSH);
                    if (ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR) return fail("Dados Deflate corrompidos em: " + e.name);
                    if (!deliver(m_out.data(), STREAM_BUFFER_SIZE - m_strm.avail_out)) return false;
                } while (m_strm.avail_out == 0 && ret != Z_STREAM_END);
            }
            if (deflated && e.uncompressedSize > 0 && ret != Z_STREAM_END) return fail("Fluxo Deflate incompleto em: " + e.name);
            if (decoded != e.uncompressedSize) return fail("Tamanho descomprimido divergente em: " + e.name);
            if (static_cast<uint32_t>(crc) != e.crc32) return fail("Checksum CRC32 inválido em: " + e.name);
            return true;
        }

    private:
        bool fail(std::string message) {
            if (m_error.empty()) m_error = std::move(message); // O primeiro erro é a causa
            return false;
        }

        Core::UniqueFile m_fp;
        uint64_t m_dataEnd = 0;
        std::vector<ZipEntry> m_entries;
        std::vector<unsigned char> m_in;
        std::vector<unsigned char> m_out;
        z_stream m_strm{};
        bool m_inflateReady = false;
        std::string m_error;
    };
}

bool ZipUtil::listFilesRecursive(
    std::string_view baseDir,
    std::string_view subDir,
    std::vector<std::string>& fileList,
    std::vector<std::string>* emptyDirs
) {
    std::string fullDir(baseDir);
    if (!subDir.empty()) {
        if (!fullDir.empty() && fullDir.back() != '/') fullDir += '/';
        fullDir.append(subDir);
    }

    DIR* dir = opendir(fullDir.c_str());
    if (!dir) return false;
    auto dirGuard = Core::makeScopeGuard([dir]() { closedir(dir); });

    bool ok = true;
    bool hasEntries = false;
    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
            continue;

        hasEntries = true;
        std::string entryRel = subDir.empty() ? entry->d_name : (std::string(subDir) + "/" + entry->d_name);
        std::string entryFull = fullDir + "/" + entry->d_name;

        struct stat st{};
        if (stat(entryFull.c_str(), &st) != 0) {
            ok = false;
        } else if (S_ISDIR(st.st_mode)) {
            ok = listFilesRecursive(baseDir, entryRel, fileList, emptyDirs) && ok;
        } else if (S_ISREG(st.st_mode)) {
            fileList.push_back(entryRel);
        }
    }
    if (!hasEntries && emptyDirs && !subDir.empty()) emptyDirs->emplace_back(subDir);
    return ok;
}

bool ZipUtil::cleanDirectory(std::string_view dirPath) {
    std::string base(dirPath);
    if (base.empty()) return false;
    if (base.back() != '/') base += '/';

    // Lê os nomes antes de apagar: remover durante a leitura pode pular entradas
    std::vector<std::string> names;
    {
        DIR* dir = opendir(base.c_str());
        if (!dir) return false;
        auto dirGuard = Core::makeScopeGuard([dir]() { closedir(dir); });
        struct dirent* entry = nullptr;
        while ((entry = readdir(dir)) != nullptr) {
            if (std::strcmp(entry->d_name, ".") != 0 && std::strcmp(entry->d_name, "..") != 0) names.emplace_back(entry->d_name);
        }
    }

    bool ok = true;
    for (const auto& name : names) {
        const std::string fullPath = base + name;
        struct stat st{};
        if (stat(fullPath.c_str(), &st) != 0) {
            ok = false;
        } else if (S_ISDIR(st.st_mode)) {
            ok = cleanDirectory(fullPath) && rmdir(fullPath.c_str()) == 0 && ok;
        } else {
            ok = std::remove(fullPath.c_str()) == 0 && ok;
        }
    }
    return ok;
}

bool ZipUtil::calculateFileCrc32(std::string_view filePath, u32& outCrc, uint64_t* outBytes) {
    auto fp = Core::openFile(std::string(filePath).c_str(), "rb");
    if (!fp) return false;

    std::vector<unsigned char> buffer(STREAM_BUFFER_SIZE);
    uLong crc = crc32(0L, Z_NULL, 0);
    uint64_t total = 0;
    size_t bytesRead = 0;
    while ((bytesRead = std::fread(buffer.data(), 1, STREAM_BUFFER_SIZE, fp.get())) > 0) {
        crc = crc32(crc, buffer.data(), static_cast<uInt>(bytesRead));
        total += bytesRead;
    }
    if (std::ferror(fp.get())) return false;

    outCrc = static_cast<u32>(crc);
    if (outBytes) *outBytes = total;
    return true;
}

bool ZipUtil::inspectZip(std::string_view zipPath, ZipInfo& out, std::string* outError) {
    out = ZipInfo{};
    ZipReader reader;
    if (!reader.open(zipPath)) {
        if (outError) *outError = reader.error();
        return false;
    }
    for (const auto& e : reader.entries()) {
        if (e.isDirectory()) {
            ++out.directories;
            out.journalBytes += kSaveFileOverheadBytes;
            continue;
        }
        ++out.files;
        out.bytes += e.uncompressedSize;
        out.journalBytes += saveBlocks(e.uncompressedSize) * kSaveBlockBytes + kSaveFileOverheadBytes;
    }
    return true;
}

bool ZipUtil::zipDirectory(
    std::string_view sourceDir,
    std::string_view outZipPath,
    const std::atomic<bool>* cancelToken,
    std::string* outError
) {
    auto fail = [outError](std::string message) {
        if (outError) *outError = std::move(message);
        return false;
    };

    std::vector<std::string> names;
    std::vector<std::string> emptyDirs;
    if (!listFilesRecursive(sourceDir, "", names, &emptyDirs)) return fail("Não foi possível listar todos os arquivos do save.");
    const size_t fileCount = names.size();
    for (const auto& dir : emptyDirs) names.push_back(dir + "/");
    if (names.empty()) return fail("Save sem arquivos.");
    if (names.size() > kMaxZipEntries) return fail("Save com arquivos demais para um ZIP.");

    const std::string outZipStr(outZipPath);
    auto outZip = Core::openFile(outZipStr.c_str(), "wb");
    if (!outZip) return fail("Não foi possível criar o arquivo no cartão SD.");

    bool completed = false;
    z_stream strm{};
    bool deflateReady = false;
    auto cleanup = Core::makeScopeGuard([&]() {
        if (deflateReady) deflateEnd(&strm);
        if (!completed) {
            outZip.reset();
            std::remove(outZipStr.c_str());
        }
    });

    const std::string kWriteError = "Falha ao gravar no cartão SD.";
    std::vector<unsigned char> inBuffer(STREAM_BUFFER_SIZE);
    std::vector<unsigned char> outBuffer(STREAM_BUFFER_SIZE);
    std::vector<ZipEntry> entries;
    entries.reserve(names.size());
    uint64_t offset = 0;
    auto put = [&](const void* data, size_t n) {
        offset += n;
        return n == 0U || std::fwrite(data, 1, n, outZip.get()) == n;
    };

    std::string base(sourceDir);
    if (!base.empty() && base.back() != '/') base += '/';

    for (size_t i = 0; i < names.size(); ++i) {
        if (isCancelled(cancelToken)) return fail("Operação cancelada.");
        const bool isFile = i < fileCount;
        ZipEntry meta;
        meta.name = std::move(names[i]);
        meta.method = isFile ? 8U : 0U;
        if (offset > kMaxZip32 || meta.name.size() > 0xFFFFU) return fail("Save grande demais para um ZIP.");
        meta.localOffset = static_cast<uint32_t>(offset);

        // Um arquivo que não abre invalida o backup inteiro: nunca é pulado em silêncio
        Core::UniqueFile inFile;
        if (isFile) {
            inFile = Core::openFile((base + meta.name).c_str(), "rb");
            if (!inFile) return fail("Não foi possível ler: " + meta.name);
        }

        LocalHeader lh{};
        lh.signature = 0x04034b50;
        lh.version_needed = 20;
        lh.method = meta.method;
        lh.filename_len = static_cast<uint16_t>(meta.name.size());
        if (!put(&lh, sizeof(lh)) || !put(meta.name.data(), meta.name.size())) return fail(kWriteError);

        if (isFile) {
            if (!deflateReady) {
                if (deflateInit2(&strm, Z_DEFAULT_COMPRESSION, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK) {
                    return fail("Memória insuficiente para compactar.");
                }
                deflateReady = true;
            } else {
                deflateReset(&strm);
            }

            const uint64_t dataStart = offset;
            uLong crc = crc32(0L, Z_NULL, 0);
            uint64_t total = 0;
            int ret = Z_OK;
            while (ret != Z_STREAM_END) {
                if (isCancelled(cancelToken)) return fail("Operação cancelada.");
                const size_t n = std::fread(inBuffer.data(), 1, STREAM_BUFFER_SIZE, inFile.get());
                if (std::ferror(inFile.get())) return fail("Não foi possível ler: " + meta.name);
                crc = crc32(crc, inBuffer.data(), static_cast<uInt>(n));
                total += n;
                strm.avail_in = static_cast<uInt>(n);
                strm.next_in = inBuffer.data();
                const int flush = (n < STREAM_BUFFER_SIZE) ? Z_FINISH : Z_NO_FLUSH;
                do {
                    strm.avail_out = static_cast<uInt>(STREAM_BUFFER_SIZE);
                    strm.next_out = outBuffer.data();
                    ret = deflate(&strm, flush);
                    if (ret == Z_STREAM_ERROR) return fail("Falha na compactação de: " + meta.name);
                    if (!put(outBuffer.data(), STREAM_BUFFER_SIZE - strm.avail_out)) return fail(kWriteError);
                } while (strm.avail_out == 0 && ret != Z_STREAM_END);
            }
            if (total > kMaxZip32 || offset > kMaxZip32) return fail("Save grande demais para um ZIP.");

            meta.crc32 = static_cast<uint32_t>(crc);
            meta.compressedSize = static_cast<uint32_t>(offset - dataStart);
            meta.uncompressedSize = static_cast<uint32_t>(total);
            const uint32_t patched[3] = {meta.crc32, meta.compressedSize, meta.uncompressedSize};
            if (std::fseek(outZip.get(), static_cast<long>(meta.localOffset + offsetof(LocalHeader, crc32)), SEEK_SET) != 0 ||
                std::fwrite(patched, sizeof(uint32_t), 3U, outZip.get()) != 3U ||
                std::fseek(outZip.get(), static_cast<long>(offset), SEEK_SET) != 0) {
                return fail(kWriteError);
            }
        }
        entries.push_back(std::move(meta));
    }

    const uint64_t cdOffset = offset;
    for (const auto& meta : entries) {
        CentralHeader ch{};
        ch.signature = 0x02014b50;
        ch.version_made_by = 20;
        ch.version_needed = 20;
        ch.method = meta.method;
        ch.crc32 = meta.crc32;
        ch.compressed_size = meta.compressedSize;
        ch.uncompressed_size = meta.uncompressedSize;
        ch.filename_len = static_cast<uint16_t>(meta.name.size());
        ch.external_attr = meta.isDirectory() ? 0x10U : 0U;
        ch.local_header_offset = meta.localOffset;
        if (!put(&ch, sizeof(ch)) || !put(meta.name.data(), meta.name.size())) return fail(kWriteError);
    }
    if (offset > kMaxZip32) return fail("Save grande demais para um ZIP.");

    EndOfCentralDir eocd{};
    eocd.signature = 0x06054b50;
    eocd.records_on_disk = static_cast<uint16_t>(entries.size());
    eocd.total_records = static_cast<uint16_t>(entries.size());
    eocd.cd_size = static_cast<uint32_t>(offset - cdOffset);
    eocd.cd_offset = static_cast<uint32_t>(cdOffset);
    if (!put(&eocd, sizeof(eocd)) || std::fclose(outZip.release()) != 0) return fail(kWriteError);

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
    const std::atomic<bool>* cancelToken,
    const CommitPlan* plan,
    std::string* outError
) {
    ZipReader reader;
    auto fail = [&](const std::string& message) {
        if (outError) *outError = message;
        return false;
    };
    // Todas as entradas são validadas aqui, antes de criar qualquer pasta ou arquivo
    if (!reader.open(zipPath)) return fail(reader.error());

    std::vector<std::string> createdFiles;
    Core::UniqueFile outFp;
    bool completed = false;
    auto cleanup = Core::makeScopeGuard([&]() {
        if (completed) return;
        outFp.reset();
        for (const auto& f : createdFiles) std::remove(f.c_str());
    });
    auto closeOutput = [&outFp]() { return std::fclose(outFp.release()) == 0; };

    uint64_t pending = 0; // Journal ocupado desde o último commit
    auto needsCommit = [&](uint64_t extra) { return plan && pending > 0U && pending + extra > plan->maxBytes; };

    std::string lastDir;
    for (const auto& e : reader.entries()) {
        if (isCancelled(cancelToken)) return fail("Operação cancelada.");

        std::string fullOut;
        if (!resolveSafeExtractPath(targetDir, e.name, fullOut)) return fail("Caminho inseguro no arquivo ZIP: " + e.name);

        if (needsCommit(kSaveFileOverheadBytes)) {
            if (!plan->commit()) return fail("Falha ao gravar o save no console.");
            pending = 0;
        }
        pending += kSaveFileOverheadBytes;

        if (e.isDirectory()) {
            mkdirs(fullOut);
            struct stat st{};
            if (stat(fullOut.substr(0, fullOut.size() - 1U).c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return fail("Falha ao criar a pasta: " + e.name);
            continue;
        }
        const std::string dir = fullOut.substr(0, fullOut.rfind('/'));
        if (dir != lastDir) {
            mkdirs(dir);
            lastDir = dir;
        }

        outFp = Core::openFile(fullOut.c_str(), "wb");
        if (!outFp) return fail("Falha ao criar o arquivo: " + e.name);
        createdFiles.push_back(fullOut);

        uint64_t written = 0;
        auto sink = [&](const unsigned char* data, size_t n) {
            uint64_t cost = (saveBlocks(written + n) - saveBlocks(written)) * kSaveBlockBytes;
            if (needsCommit(cost)) {
                // O sistema só aceita commit sem arquivos abertos para escrita
                if (!closeOutput() || !plan->commit()) return false;
                outFp = Core::openFile(fullOut.c_str(), "ab");
                if (!outFp) return false;
                pending = kSaveFileOverheadBytes + kSaveBlockBytes; // O bloco parcial é regravado
            }
            pending += cost;
            written += n;
            return std::fwrite(data, 1, n, outFp.get()) == n;
        };
        if (!reader.read(e, sink, cancelToken)) return fail(reader.error());
        if (!closeOutput()) return fail("Falha ao gravar: " + e.name);

        // Relê o que ficou gravado: o CRC acima só garante o que saiu do ZIP
        u32 crc = 0;
        uint64_t size = 0;
        if (!calculateFileCrc32(fullOut, crc, &size) || size != e.uncompressedSize || crc != e.crc32) {
            return fail("Arquivo gravado não confere com o backup: " + e.name);
        }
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
        const bool listed = ZipUtil::listFilesRecursive(dirPath, "", files);
        if (!listed) {
            // Sem a lista completa não existe resumo confiável
            outFileCount = std::max<uint64_t>(1U, files.size());
            return false;
        }
        if (files.empty()) {
            return false;
        }
        // Em caso de falha, informa que havia arquivos (diferente de um save vazio)
        outFileCount = files.size();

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
    const std::atomic<bool>* cancelToken,
    bool allowEmpty
) {
    uint64_t bytes = 0;
    uint64_t files = 0;
    if (outUncompressedBytes) *outUncompressedBytes = 0;
    if (outFileCount) *outFileCount = 0;
    if (outError) outError->clear();
    auto fail = [outError](const std::string& message) {
        if (outError) *outError = message;
        return false;
    };

    ZipReader reader;
    if (!reader.open(zipPath)) return fail(reader.error());
    for (const auto& e : reader.entries()) {
        if (e.isDirectory()) continue;
        if (!reader.read(e, nullptr, cancelToken)) return fail(reader.error());
        bytes += e.uncompressedSize;
        ++files;
    }
    if (!allowEmpty && bytes == 0) return fail("Pacote ZIP sem conteúdo válido de save (0 bytes descomprimidos).");

    if (outUncompressedBytes) *outUncompressedBytes = bytes;
    if (outFileCount) *outFileCount = files;
    return true;
}

} // namespace Storage
