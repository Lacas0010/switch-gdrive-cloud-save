#pragma once
#include "../common.hpp"
#include <cstdint>
#include <ctime>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace Storage {

    enum class SaveKind : u8 {
        ACCOUNT, // Save de um perfil
        DEVICE   // Save único do console (ex.: Animal Crossing)
    };

    // Identidade completa de um save: nunca é trocada por outra em caso de falha
    struct SaveKey {
        u64 titleId = 0;
        AccountUid uid{};
        SaveKind kind = SaveKind::ACCOUNT;
    };

    // Dono de um save na nuvem, no manifesto e nos backups: UID do perfil ou kDeviceOwner
    inline constexpr std::string_view kDeviceOwner = "DEVICE";
    std::string formatUid(const AccountUid& uid);
    std::string ownerTag(const SaveKey& key);

    struct SaveRef {
        SaveKey key;
        u64 saveId = 0;
        uint64_t sizeBytes = 0;
    };

    struct SaveProperties {
        std::time_t lastCommitTime = 0; // Momento em que o jogo (ou o app) gravou o save pela última vez
        u64 commitId = 0;
        uint64_t journalBytes = 0;      // Máximo gravável entre dois commits (0 = desconhecido)
    };

    enum class SaveMountStatus {
        OK,
        NOT_FOUND, // O save não existe para esta identidade
        FAILED     // Jogo aberto, permissão ou outra falha
    };

    // Acesso ao sistema de saves. O aplicativo usa a implementação do Horizon OS;
    // os testes instalam uma implementação em diretórios.
    class ISaveFileSystem {
    public:
        virtual ~ISaveFileSystem() = default;

        virtual bool enumerate(std::vector<SaveRef>& out) = 0;
        virtual bool readProperties(const SaveKey& key, SaveProperties& out) = 0;
        virtual SaveMountStatus mount(const SaveKey& key, bool readOnly, u32& outError) = 0;
        virtual bool create(const SaveKey& key, u32& outError) = 0;
        virtual bool commit() = 0;
        virtual void unmount() = 0;
        virtual std::string rootPath() const = 0;
        virtual bool freeSpace(uint64_t& outBytes) const = 0;
    };

    ISaveFileSystem& saveFileSystem();
    // nullptr volta à implementação padrão
    void setSaveFileSystem(ISaveFileSystem* fs) noexcept;

    enum class SaveAccess {
        READ_ONLY,
        READ_WRITE,
        READ_WRITE_CREATE // Cria a partição somente quando ela comprovadamente não existe
    };

    // Montagem RAII e exclusiva: só um save fica montado por vez em todo o processo.
    // Desmontar sem commit() descarta tudo que foi gravado.
    class ScopedSave {
    public:
        ScopedSave(const SaveKey& key, SaveAccess access);
        ~ScopedSave();

        bool isMounted() const noexcept { return m_status == SaveMountStatus::OK; }
        SaveMountStatus status() const noexcept { return m_status; }
        u32 lastError() const noexcept { return m_error; }
        std::string root() const;

        bool commit();
        // Descarta alterações sem commit e monta novamente o último estado gravado
        bool discardChanges();

        ScopedSave(const ScopedSave&) = delete;
        ScopedSave& operator=(const ScopedSave&) = delete;

    private:
        std::unique_lock<std::mutex> m_lock;
        SaveKey m_key;
        bool m_readOnly;
        SaveMountStatus m_status;
        u32 m_error;
    };

} // namespace Storage
