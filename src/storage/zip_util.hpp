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
        // Estimativa do journal do Horizon OS: blocos de 16 KB mais metadados por arquivo
        static constexpr uint64_t kSaveBlockBytes = 16ULL * 1024ULL;
        static constexpr uint64_t kSaveFileOverheadBytes = 32ULL * 1024ULL;

        struct ZipInfo {
            uint64_t files = 0;
            uint64_t directories = 0;
            uint64_t bytes = 0;        // Total descomprimido
            uint64_t journalBytes = 0; // Journal necessário para extrair tudo em um único commit
        };

        // Commits intermediários para conteúdo maior que o journal do save
        struct CommitPlan {
            uint64_t maxBytes = 0;
            std::function<bool()> commit;
        };

        // Compacta sourceDir (com as pastas vazias). Falha se qualquer arquivo não puder ser lido.
        static bool zipDirectory(
            std::string_view sourceDir,
            std::string_view outZipPath,
            const std::atomic<bool>* cancelToken = nullptr,
            std::string* outError = nullptr
        );

        // Extrai um ZIP conferindo caminho, tamanho e CRC32 de cada arquivo, inclusive depois de gravado
        static bool unzipToDirectory(
            std::string_view zipPath,
            std::string_view targetDir,
            const std::atomic<bool>* cancelToken = nullptr,
            const CommitPlan* plan = nullptr,
            std::string* outError = nullptr
        );

        // Valida caminho de entrada de arquivo PKZIP contra path traversal (Zip Slip)
        static bool isSafeArchiveEntryPath(std::string_view entryName) noexcept;

        // Resolve e verifica contenção estrita do caminho de extração dentro de targetDir
        static bool resolveSafeExtractPath(
            std::string_view targetDir,
            std::string_view entryName,
            std::string& outSafePath
        );

        // Apaga tudo dentro de dirPath; false se algo não pôde ser apagado
        static bool cleanDirectory(std::string_view dirPath);

        // Lista arquivos recursivamente; false se alguma pasta ou arquivo não pôde ser lido.
        // emptyDirs (opcional) recebe as pastas sem conteúdo, que precisam constar no ZIP.
        static bool listFilesRecursive(
            std::string_view baseDir,
            std::string_view subDir,
            std::vector<std::string>& fileList,
            std::vector<std::string>* emptyDirs = nullptr
        );

        // Calcula CRC32 do arquivo em blocos de 32 KB
        static bool calculateFileCrc32(std::string_view filePath, u32& outCrc, uint64_t* outBytes = nullptr);

        // Lê só o diretório central: quantidades e tamanhos sem descomprimir nada
        static bool inspectZip(std::string_view zipPath, ZipInfo& out, std::string* outError = nullptr);

        // Calcula SHA-256 e CRC32 de um diretório em passe único de streaming (buffer 64 KB).
        // Se falhar com outFileCount > 0, havia arquivos, mas nem todos puderam ser lidos.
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
            const std::atomic<bool>* cancelToken = nullptr,
            bool allowEmpty = false
        );

        static std::string formatCrc32Hex(u32 crc);
        static bool parseCrc32Hex(std::string_view hexStr, u32& outCrc) noexcept;
    };

} // namespace Storage
