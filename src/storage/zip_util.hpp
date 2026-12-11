#pragma once
#include "../common.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <atomic>
#include <functional>

namespace Storage {

    class ZipUtil {
    public:
        // Callback para relatar progresso da compactação e permitir cancelamento gracioso
        using ProgressCallback = std::function<void(std::string_view currentFile, float progress)>;

        // Compacta recursivamente o conteudo de sourceDir para outZipPath
        static bool zipDirectory(
            std::string_view sourceDir,
            std::string_view outZipPath,
            const std::atomic<bool>* cancelToken = nullptr,
            ProgressCallback onProgress = nullptr
        );

        // Descompacta um arquivo ZIP para targetDir com validação estrita anti-Zip Slip
        static bool unzipToDirectory(
            std::string_view zipPath,
            std::string_view targetDir,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Valida caminho de entrada de arquivo PKZIP contra path traversal (Zip Slip)
        static bool isSafeArchiveEntryPath(std::string_view entryName) noexcept;

        // Resolve e verifica contenção estrita do caminho de extração dentro de targetDir
        static bool resolveSafeExtractPath(
            std::string_view targetDir,
            std::string_view entryName,
            std::string& outSafePath
        );

        // Apaga recursivamente todos os arquivos e subpastas dentro de dirPath
        static bool cleanDirectory(std::string_view dirPath);

        // Lista arquivos recursivamente
        static void listFilesRecursive(
            std::string_view baseDir,
            std::string_view subDir,
            std::vector<std::string>& fileList
        );

        // Calcula CRC32 do arquivo em blocos de 32 KB
        static bool calculateFileCrc32(std::string_view filePath, u32& outCrc);

        // Inspeciona o diretório central de um ZIP para somar tamanho descomprimido sem extrair
        static bool inspectZipUncompressedSize(
            std::string_view zipPath,
            uint64_t& outUncompressedBytes,
            uint64_t& outFileCount
        );

        // Calcula SHA-256 e CRC32 de um diretório em passe único de streaming (buffer 64 KB)
        static bool calculateDirectoryDigest(
            std::string_view dirPath,
            std::string& outSha256Hex,
            u32& outCrc,
            uint64_t& outTotalBytes,
            uint64_t& outFileCount,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Calcula CRC32 determinístico de um diretório em streaming (buffer 64 KB, caminhos ordenados)
        static bool calculateDirectoryCrc32(
            std::string_view dirPath,
            u32& outCrc,
            uint64_t& outTotalBytes,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Calcula SHA-256 determinístico do conteúdo real de um diretório (independente de timestamps/ZIP)
        static bool calculateDirectorySha256(
            std::string_view dirPath,
            std::string& outSha256Hex,
            uint64_t& outTotalBytes,
            uint64_t& outFileCount,
            const std::atomic<bool>* cancelToken = nullptr
        );

        // Valida cabeçalhos PKZIP, streams Deflate/Store, CRCs e conteúdo não-vazio sem extrair para disco
        static bool verifyZipIntegrity(
            std::string_view zipPath,
            uint64_t* outUncompressedBytes = nullptr,
            uint64_t* outFileCount = nullptr,
            std::string* outError = nullptr,
            const std::atomic<bool>* cancelToken = nullptr
        );

        static std::string formatCrc32Hex(u32 crc);
        static bool parseCrc32Hex(std::string_view hexStr, u32& outCrc) noexcept;
    };

} // namespace Storage
