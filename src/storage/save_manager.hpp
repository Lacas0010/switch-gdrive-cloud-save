#pragma once
#include "../common.hpp"
#include "save_fs.hpp"
#include "sync_manifest.hpp"
#include <atomic>
#include <string>
#include <string_view>
#include <vector>
#include <map>
#include <mutex>
#include <ctime>

namespace Storage {

    class ISpaceProvider;

    struct GameSaveInfo {
        u64 titleId = 0;
        AccountUid uid{};
        std::time_t lastBackup = 0; // Última sincronização deste perfil (0 = nunca)
        size_t sizeBytes = 0;
        bool isDeviceSave = false;

        SaveKey key() const { return {titleId, uid, isDeviceSave ? SaveKind::DEVICE : SaveKind::ACCOUNT}; }
    };

    // Retrato do conteúdo atual de um save local
    struct LocalSaveStats {
        bool exists = false;   // Falso só quando o save comprovadamente não existe
        bool readable = false;
        bool empty = false;    // Partição criada, mas sem nenhum arquivo
        uint64_t bytes = 0;
        bool hasCrc = false;
        u32 crc32 = 0;
        std::time_t modifiedTime = 0; // Data do último commit do save (0 = desconhecida)
    };

    struct TransactionalRestoreResult {
        bool success = false;
        bool saveDamaged = false; // A restauração falhou e o save original não pôde ser recuperado
        std::string errorMessage;
        std::string backupPath;   // Backup preventivo (vazio se não havia save)
        size_t restoredFilesCount = 0;
    };

    // Backup preventivo guardado no cartão SD antes de uma restauração
    struct LocalBackup {
        std::string path;
        std::time_t createdAt = 0;
        size_t sizeBytes = 0;
        bool ownerKnown = true; // Falso para arquivos de versões antigas, sem perfil no nome
    };

    class SaveManager {
    public:
        SaveManager() = default;

        // Obtém o perfil de usuário ativo no console
        static bool getActiveAccount(AccountUid& outUid);

        // Enumera todos os jogos com partição de save existente no console para o usuário
        std::vector<GameSaveInfo> listAvailableSaves(const AccountUid& uid);

        // Tamanho, CRC32 do conteúdo e data real do save, em uma única montagem somente leitura.
        // Se o save não recebeu novo commit desde a última consulta, reaproveita o resultado.
        LocalSaveStats getLocalSaveStats(const SaveKey& key, const std::atomic<bool>* cancelToken = nullptr);

        // Backups preventivos deste save, do mais novo para o mais antigo
        static std::vector<LocalBackup> listLocalBackups(const SaveKey& key);

        // Referência do último sync, separada por perfil (instância única no aplicativo)
        SyncManifest& manifest() noexcept { return m_manifest; }

        // Confere o ZIP, guarda um backup preventivo e troca o conteúdo do save.
        // Em qualquer falha ou cancelamento o save original é mantido ou recuperado.
        static TransactionalRestoreResult restoreSaveFromZip(
            const SaveKey& key,
            std::string_view zipPath,
            const std::atomic<bool>* cancelToken = nullptr,
            const ISpaceProvider* spaceProvider = nullptr // Substituído só nos testes
        );

    private:
        std::mutex m_mutex;
        SyncManifest m_manifest;

        struct CachedStats {
            u64 commitId = 0;
            std::time_t commitTime = 0;
            LocalSaveStats stats;
        };
        std::map<std::string, CachedStats> m_statsCache;
    };

} // namespace Storage
