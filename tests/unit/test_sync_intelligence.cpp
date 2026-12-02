#include "catch.hpp"
#include "core/sync_intelligence.hpp"
#include "network/drive_client.hpp"
#include "storage/sync_manifest.hpp"
#include "storage/zip_util.hpp"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_SI(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR_SI(p) mkdir(p, 0777)
#endif

namespace {

    void writeStrFile(const std::string& path, const std::string& content) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        REQUIRE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
    }

} // namespace

TEST_CASE("ZipUtil - CRC32 Deterministico de Diretorio em Streaming", "[sync][crc32dir]") {
    std::string dir = "tests_tmp_sync_crc";
    Storage::ZipUtil::cleanDirectory(dir);
    MKDIR_SI(dir.c_str());
    MKDIR_SI((dir + "/sub").c_str());

    writeStrFile(dir + "/main.sav", "HERO_LEVEL_99_GOLD_5000");
    writeStrFile(dir + "/sub/meta.bin", "CHAPTER_04");

    u32 crc1 = 0, crc2 = 0;
    uint64_t bytes1 = 0, bytes2 = 0;
    REQUIRE(Storage::ZipUtil::calculateDirectoryCrc32(dir, crc1, bytes1));
    REQUIRE(Storage::ZipUtil::calculateDirectoryCrc32(dir, crc2, bytes2));
    REQUIRE(crc1 == crc2);
    REQUIRE(bytes1 == bytes2);
    REQUIRE(bytes1 == 33ULL);

    SECTION("Alteracao de 1 byte muda CRC32") {
        writeStrFile(dir + "/main.sav", "HERO_LEVEL_99_GOLD_5001");
        u32 crcMod = 0;
        uint64_t bytesMod = 0;
        REQUIRE(Storage::ZipUtil::calculateDirectoryCrc32(dir, crcMod, bytesMod));
        REQUIRE(crcMod != crc1);
        REQUIRE(bytesMod == bytes1);
    }

    SECTION("Renomear subarquivo com mesmo conteudo muda CRC32") {
        std::remove((dir + "/sub/meta.bin").c_str());
        writeStrFile(dir + "/sub/meta_renamed.bin", "CHAPTER_04");
        u32 crcRenamed = 0;
        uint64_t bytesRenamed = 0;
        REQUIRE(Storage::ZipUtil::calculateDirectoryCrc32(dir, crcRenamed, bytesRenamed));
        REQUIRE(crcRenamed != crc1);
    }

    Storage::ZipUtil::cleanDirectory(dir);
}

TEST_CASE("SyncManifest - Persistencia Atomica e Recuperacao de Corrupcao", "[sync][manifest]") {
    std::string dir = "tests_tmp_sync_manifest";
    Storage::ZipUtil::cleanDirectory(dir);
    MKDIR_SI(dir.c_str());
    std::string manifestPath = dir + "/manifest.json";

    SECTION("Upsert persiste e recarrega exatamente por perfil e title_id") {
        Storage::SyncManifest m(manifestPath);
        Storage::ManifestEntry e1;
        e1.profileUid = "A4F1092B000000000000000000000001";
        e1.titleId = 0x0100F2C0115B6000ULL;
        e1.lastSyncedCrc32 = 0xDEADBEEFU;
        e1.hasCrc = true;
        e1.lastSyncedDriveId = "drive_file_123";
        e1.lastSyncedModifiedTime = 1796150000;
        e1.lastUncompressedSize = 409600ULL;
        m.upsertEntry(e1);

        Storage::SyncManifest reloaded(manifestPath);
        Storage::ManifestEntry loaded;
        REQUIRE(reloaded.getEntry("a4f1092b000000000000000000000001", 0x0100F2C0115B6000ULL, loaded));
        REQUIRE(loaded.hasCrc);
        REQUIRE(loaded.lastSyncedCrc32 == 0xDEADBEEFU);
        REQUIRE(loaded.lastSyncedDriveId == "drive_file_123");
        REQUIRE(loaded.lastSyncedModifiedTime == 1796150000);
        REQUIRE(loaded.lastUncompressedSize == 409600ULL);
    }

    SECTION("JSON corrompido ou ausente nao quebra inicializacao") {
        writeStrFile(manifestPath, "{corrupt_not_json");
        Storage::SyncManifest corrupted(manifestPath);
        REQUIRE(corrupted.entryCount() == 0);

        Storage::SyncManifest missing(dir + "/does_not_exist.json");
        REQUIRE(missing.entryCount() == 0);
    }

    Storage::ZipUtil::cleanDirectory(dir);
}

TEST_CASE("DriveClient - Parser JSON com Brace-Depth para appProperties Aninhado", "[sync][json]") {
    std::string json =
        "{\n"
        "  \"files\": [\n"
        "    {\n"
        "      \"id\": \"fid_totk\",\n"
        "      \"name\": \"save_0100F2C0115B6000.zip\",\n"
        "      \"modifiedTime\": \"2026-12-01T15:30:00Z\",\n"
        "      \"size\": \"524288\",\n"
        "      \"appProperties\": {\n"
        "        \"crc32\": \"CAFEBABE\",\n"
        "        \"uncompressed_size\": \"1048576\",\n"
        "        \"source_device\": \"NintendoSwitch\"\n"
        "      }\n"
        "    },\n"
        "    {\n"
        "      \"id\": \"fid_legacy\",\n"
        "      \"name\": \"save_0100000000010000.zip\",\n"
        "      \"modifiedTime\": \"2026-11-20T10:00:00Z\",\n"
        "      \"size\": \"12345\"\n"
        "    }\n"
        "  ]\n"
        "}";

    auto files = Network::DriveClient::parseDriveFilesListResponse(json);
    REQUIRE(files.size() == 2);

    REQUIRE(files[0].id == "fid_totk");
    REQUIRE(files[0].titleId == 0x0100F2C0115B6000ULL);
    REQUIRE(files[0].size == 524288U);
    REQUIRE(files[0].hasAppCrc32);
    REQUIRE(files[0].appCrc32 == 0xCAFEBABEU);
    REQUIRE(files[0].appUncompressedSize == 1048576ULL);
    REQUIRE(files[0].appSourceDevice == "NintendoSwitch");

    REQUIRE(files[1].id == "fid_legacy");
    REQUIRE(files[1].titleId == 0x0100000000010000ULL);
    REQUIRE_FALSE(files[1].hasAppCrc32);
}

TEST_CASE("SyncIntelligence - Matriz 5 Estados, Skip e Garbage Collection", "[sync][matrix][gc]") {
    SECTION("Matriz completa de conflitos e fallback legado") {
        Core::SyncStateInput in;

        // 1. Novo no console
        in.hasLocalSave = false;
        REQUIRE(Core::evaluateConflictStatus(in) == Core::SyncConflictStatus::NEW_FOR_CONSOLE);

        // 2. Sincronizado (local == remote)
        in.hasLocalSave = true;
        in.hasLocalCrc = true;
        in.localCrc = 0x11111111U;
        in.hasRemoteCrc = true;
        in.remoteCrc = 0x11111111U;
        in.hasLastSyncedCrc = true;
        in.lastSyncedCrc = 0x11111111U;
        REQUIRE(Core::evaluateConflictStatus(in) == Core::SyncConflictStatus::IN_SYNC);

        // 3. Apenas nuvem mudou
        in.localCrc = 0x11111111U;
        in.remoteCrc = 0x22222222U;
        REQUIRE(Core::evaluateConflictStatus(in) == Core::SyncConflictStatus::CLOUD_NEWER);

        // 4. Apenas local mudou
        in.localCrc = 0x33333333U;
        in.remoteCrc = 0x11111111U;
        REQUIRE(Core::evaluateConflictStatus(in) == Core::SyncConflictStatus::LOCAL_NEWER);

        // 5. Conflito divergente (ambos mudaram desde ultimo sync)
        in.localCrc = 0xAAAAAAAAU;
        in.remoteCrc = 0xBBBBBBBBU;
        in.lastSyncedCrc = 0x11111111U;
        REQUIRE(Core::evaluateConflictStatus(in) == Core::SyncConflictStatus::DIVERGENT_CONFLICT);

        // 6. Fallback legado sem appProperties.crc32
        Core::SyncStateInput legacy;
        legacy.hasLocalSave = true;
        legacy.hasLocalCrc = false;
        legacy.hasRemoteCrc = false;
        legacy.localModifiedTime = 1796100000;
        legacy.remoteModifiedTime = 1796200000;
        REQUIRE(Core::evaluateConflictStatus(legacy) == Core::SyncConflictStatus::CLOUD_NEWER);
    }

    SECTION("Skip no Backup Completo exige CRC igual e arquivo presente no Drive") {
        Storage::ManifestEntry m;
        m.hasCrc = true;
        m.lastSyncedCrc32 = 0x12345678U;

        REQUIRE(Core::shouldSkipUnchangedBackup(true, 0x12345678U, true, m, true));
        REQUIRE_FALSE(Core::shouldSkipUnchangedBackup(true, 0x87654321U, true, m, true));
        REQUIRE_FALSE(Core::shouldSkipUnchangedBackup(true, 0x12345678U, false, m, true));
        REQUIRE_FALSE(Core::shouldSkipUnchangedBackup(true, 0x12345678U, true, m, false));
    }

    SECTION("Garbage Collection respeita max_snapshots e protege raiz e recem-criado") {
        std::vector<Network::DriveSnapshotVersion> snaps;
        for (int i = 1; i <= 7; ++i) {
            Network::DriveSnapshotVersion v;
            v.fileId = "snap_" + std::to_string(i);
            v.fileName = "0100F2C0115B6000_ACC_" + std::to_string(1796000000 + i * 100) + "_AAAAAAAA.zip";
            v.timestampUtc = 1796000000 + i * 100;
            snaps.push_back(v);
        }
        // Também injeta um arquivo raiz acidentalmente na lista para provar proteção
        Network::DriveSnapshotVersion rootAccidental;
        rootAccidental.fileId = "root_id_1";
        rootAccidental.fileName = "save_0100F2C0115B6000.zip";
        rootAccidental.timestampUtc = 1795000000;
        snaps.push_back(rootAccidental);

        // Mantém 5 -> deve deletar apenas os 2 mais antigos (snap_1 e snap_2), nunca root nem snap_7
        auto del5 = Core::selectSnapshotsToDelete(snaps, 5, "root_id_1", "snap_7");
        REQUIRE(del5.size() == 2);
        REQUIRE(del5[0] == "snap_2");
        REQUIRE(del5[1] == "snap_1");

        // max_snapshots = 0 -> ilimitado (nunca deleta)
        auto del0 = Core::selectSnapshotsToDelete(snaps, 0, "root_id_1", "snap_7");
        REQUIRE(del0.empty());
    }
}
