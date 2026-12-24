#pragma once
#include "../common.hpp"
#include "../network/drive_client.hpp"
#include "../storage/save_manager.hpp"
#include "state_machine.hpp"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace Core {

    struct OperationSummary {
        bool finished = false;
        bool success = false;
        bool cancelled = false;
        int totalProcessed = 0;
        int successCount = 0;
        int skippedCount = 0; // Já estavam iguais
        int keptCount = 0;    // Save local preservado por não ser seguro sobrescrever
        int failCount = 0;
        std::vector<std::string> logMessages;
        std::string headline; // Mensagem mais importante: primeira falha, depois primeiro aviso
        std::vector<Storage::SaveKey> sizeDropBlocked; // Podem ser reenviados com confirmação do usuário
    };

    class SyncEngine {
    public:
        SyncEngine(Network::DriveClient& client, Storage::SaveManager& saveManager, StateMachine& stateMachine);
        ~SyncEngine();

        // Operações em segundo plano (não bloqueiam o loop da UI)
        bool startFullBackup();
        // force: envia mesmo sem alterações ou com queda brusca de tamanho
        bool startBackup(std::vector<Storage::SaveKey> keys, bool force = false);
        // Só sobrescreve saves cujo conteúdo local já está na nuvem; os demais são preservados
        bool startFullRestore();
        // historical: versão antiga escolhida pelo usuário, que não vira a referência de sincronização
        bool startSingleRestore(const Storage::SaveKey& target, const Network::DriveFileInfo& file, bool historical = false);
        bool startLocalRestore(const Storage::SaveKey& target, const std::string& zipPath);
        bool startTestConnection();
        void requestCancel();

        // Checagem de status assíncrono para o loop da UI
        bool isRunning() const noexcept { return m_isRunning.load(std::memory_order_acquire); }
        float getProgress() const noexcept { return m_progress.load(std::memory_order_relaxed); }
        std::string getCurrentGame();
        std::string getStatusDetail();
        OperationSummary getSummary();

        // Recolhe a thread de trabalho encerrada
        void poll();

        AccountUid getActiveUid() const;

    private:
        enum class Outcome { DONE, SKIPPED, KEPT, FAILED };

        bool begin(std::string game, std::string detail, std::function<void()> job);
        void finish();
        bool cancelled() const noexcept { return m_cancelRequested.load(std::memory_order_relaxed); }
        void setStatus(std::string game, std::string detail);
        void setDetail(std::string detail);
        void report(Outcome outcome, std::string message, bool always = false);
        AccountUid refreshActiveUid();

        void backupMany(std::vector<Storage::SaveKey> keys, bool all, bool force);
        void backupOne(const Storage::SaveKey& key, const Network::DriveFileInfo* remote, bool force, float from, float span);
        void restoreAll();
        void restoreOne(const Storage::SaveKey& key, const Network::DriveFileInfo& file, bool updateBase, float from, float span);
        void applyRestore(const Storage::SaveKey& key, const std::string& zipPath, const Network::DriveFileInfo* newBase);
        void markSynced(const Storage::SaveKey& key, const Network::DriveFileInfo& file);
        void collectOldSnapshots(u64 titleId, const std::string& owner, const std::string& rootFileId, const std::string& newSnapId);

        Network::DriveClient& m_client;
        Storage::SaveManager& m_saveManager;
        StateMachine& m_stateMachine;

        std::thread m_workerThread;
        std::atomic<bool> m_isRunning{false};
        std::atomic<bool> m_cancelRequested{false};
        std::atomic<float> m_progress{0.0f};

        mutable std::mutex m_statusMutex;
        std::string m_currentGame;
        std::string m_statusDetail;
        OperationSummary m_summary;
        AccountUid m_activeUid{};
    };

} // namespace Core
