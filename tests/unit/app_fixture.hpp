#pragma once
// Um "console" completo: saves simulados + Drive simulado + classes reais do aplicativo.
#include "core/state_machine.hpp"
#include "core/sync_intelligence.hpp"
#include "core/sync_engine.hpp"
#include "fake_drive.hpp"
#include "fake_save_fs.hpp"
#include "storage/zip_util.hpp"
#include <chrono>
#include <thread>

namespace TestFs {

    inline constexpr u64 kZelda = 0x01007EF00011E000ULL;
    inline constexpr u64 kMario = 0x0100000000010000ULL;
    inline constexpr u64 kIsland = 0x01006F8002326000ULL;

    // Perfil ativo devolvido por getActiveAccount() fora do console
    inline AccountUid activeUid() {
        AccountUid u{};
        Storage::SaveManager::getActiveAccount(u);
        return u;
    }
    inline Storage::SaveKey mine(u64 title) { return {title, activeUid(), Storage::SaveKind::ACCOUNT}; }

    inline void writeConfig(const std::string& extra = "") {
        writeFile(Utils::AppPaths::file("config.json"),
                  "{\"folder_name\": \"Switch Saves\", \"client_id\": \"cid\", \"client_secret\": \"sec\", "
                  "\"refresh_token\": \"ref\"" + extra + "}");
    }

    struct App {
        FakeDrive& drive;
        Core::StateMachine state;
        Network::DriveClient client;
        Storage::SaveManager saves;
        Core::SyncEngine engine;

        explicit App(FakeDrive& d)
            : drive(d), client(std::make_unique<FakeDriveTransport>(d)), engine(client, saves, state) {}

        Core::OperationSummary wait() {
            for (int i = 0; i < 20000 && engine.isRunning(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(1));
            engine.poll();
            return engine.getSummary();
        }
        Core::OperationSummary backupAll() { engine.startFullBackup(); return wait(); }
        Core::OperationSummary backup(const Storage::SaveKey& k, bool force = false) { engine.startBackup({k}, force); return wait(); }
        Core::OperationSummary restoreAll() { engine.startFullRestore(); return wait(); }
    };

    // ZIP + propriedades de um save, como outro console teria enviado
    inline FakeDrive::File& cloudSave(FakeDrive& drive, const std::string& name, const std::string& parentId,
                                      const std::map<std::string, std::string>& files, bool withDigest = true) {
        const fs::path dir = fs::path(Utils::AppPaths::baseDirRef()) / "cloud_src";
        std::error_code ec;
        fs::remove_all(dir, ec);
        for (const auto& [n, data] : files) writeFile(dir / n, data);
        const std::string zip = (fs::path(Utils::AppPaths::baseDirRef()) / "cloud.zip").generic_string();
        Storage::ZipUtil::zipDirectory(dir.generic_string(), zip);
        std::string sha;
        u32 crc = 0;
        uint64_t bytes = 0, count = 0;
        Storage::ZipUtil::calculateDirectoryDigest(dir.generic_string(), sha, crc, bytes, count);
        const std::string props = withDigest ? "{\"crc32\": \"" + Storage::ZipUtil::formatCrc32Hex(crc) + "\", \"sha256\": \"" + sha +
                                                   "\", \"uncompressed_size\": \"" + std::to_string(bytes) + "\"}"
                                             : "{}";
        return drive.add(name, parentId, readFile(zip), props);
    }

} // namespace TestFs
