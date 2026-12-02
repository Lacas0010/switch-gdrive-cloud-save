#include "catch.hpp"
#include "switch_test_hooks.hpp"
#include "core/safety_guards.hpp"
#include "storage/space_guard.hpp"
#include "storage/save_manager.hpp"
#include "storage/zip_util.hpp"
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_SG(p) _mkdir(p)
#else
#include <unistd.h>
#define MKDIR_SG(p) mkdir(p, 0777)
#endif

namespace {

    class FakeSpaceProvider final : public Storage::ISpaceProvider {
    public:
        FakeSpaceProvider(uint64_t sdmcFree, uint64_t saveFree, bool sdmcOk = true, bool saveOk = true)
            : m_sdmcFree(sdmcFree), m_saveFree(saveFree), m_sdmcOk(sdmcOk), m_saveOk(saveOk) {}

        bool getSdmcFreeSpace(uint64_t& outFreeBytes) const override {
            outFreeBytes = m_sdmcFree;
            return m_sdmcOk;
        }

        bool getMountedSaveFreeSpace(uint64_t& outFreeBytes) const override {
            outFreeBytes = m_saveFree;
            return m_saveOk;
        }

    private:
        uint64_t m_sdmcFree;
        uint64_t m_saveFree;
        bool m_sdmcOk;
        bool m_saveOk;
    };

    void writeTestFile(const std::string& path, const std::string& content) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        REQUIRE(out.is_open());
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.close();
    }

    std::string readTestFile(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in.is_open()) return "";
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    int triggerEarlyReturnWithSleepGuard() {
        Core::AutoSleepGuard guard;
        REQUIRE(Core::AutoSleepGuard::getActiveCount() == 1);
        return -1;
    }

} // namespace

TEST_CASE("AutoSleepGuard - Bloqueio RAII Aninhado e Retorno Antecipado", "[safety][sleep]") {
    auto& rec = TestHooks::AutoSleepTestRecorder::instance();
    rec.reset();
    Core::AutoSleepGuard::setSleepCallback(&TestHooks::AutoSleepTestRecorder::record);

    SECTION("Escopo simples desabilita na entrada e reabilita na saida") {
        rec.reset();
        {
            Core::AutoSleepGuard g1;
            REQUIRE(Core::AutoSleepGuard::getActiveCount() == 1);
            REQUIRE(rec.currentlyDisabled);
            REQUIRE(rec.callCount == 1);
        }
        REQUIRE(Core::AutoSleepGuard::getActiveCount() == 0);
        REQUIRE_FALSE(rec.currentlyDisabled);
        REQUIRE(rec.callCount == 2);
        REQUIRE(rec.transitions.size() == 2);
        REQUIRE(rec.transitions[0] == true);
        REQUIRE(rec.transitions[1] == false);
    }

    SECTION("Escopos aninhados mantem auto-sleep desligado ate ultimo guard sair") {
        rec.reset();
        {
            Core::AutoSleepGuard outer;
            REQUIRE(Core::AutoSleepGuard::getActiveCount() == 1);
            REQUIRE(rec.callCount == 1);
            {
                Core::AutoSleepGuard middle;
                REQUIRE(Core::AutoSleepGuard::getActiveCount() == 2);
                REQUIRE(rec.callCount == 1);
                {
                    Core::AutoSleepGuard inner;
                    REQUIRE(Core::AutoSleepGuard::getActiveCount() == 3);
                    REQUIRE(rec.callCount == 1);
                }
                REQUIRE(Core::AutoSleepGuard::getActiveCount() == 2);
                REQUIRE(rec.currentlyDisabled);
                REQUIRE(rec.callCount == 1);
            }
            REQUIRE(Core::AutoSleepGuard::getActiveCount() == 1);
            REQUIRE(rec.currentlyDisabled);
            REQUIRE(rec.callCount == 1);
        }
        REQUIRE(Core::AutoSleepGuard::getActiveCount() == 0);
        REQUIRE_FALSE(rec.currentlyDisabled);
        REQUIRE(rec.callCount == 2);
    }

    SECTION("Retorno antecipado em erro sempre libera o bloqueio") {
        rec.reset();
        int rc = triggerEarlyReturnWithSleepGuard();
        REQUIRE(rc == -1);
        REQUIRE(Core::AutoSleepGuard::getActiveCount() == 0);
        REQUIRE_FALSE(rec.currentlyDisabled);
    }

    Core::AutoSleepGuard::setSleepCallback(nullptr);
}

TEST_CASE("SpaceGuard - Orcamento de Espaco e Conteiners Fixos", "[safety][space]") {
    SECTION("SDMC lotado falha com mensagem clara") {
        Storage::RestoreSpaceBudgetInput in{};
        in.sdmcFreeBytes = 2ULL * 1024ULL * 1024ULL; // 2 MB livres
        in.saveFreeBytes = 32ULL * 1024ULL * 1024ULL;
        in.rollbackBackupBytes = 1ULL * 1024ULL * 1024ULL;
        in.tempZipBytes = 1ULL * 1024ULL * 1024ULL;
        in.requiredUncompressedBytes = 1ULL * 1024ULL * 1024ULL;
        in.currentReplaceableSaveBytes = 512ULL * 1024ULL;
        in.sdmcSafetyMarginBytes = 4ULL * 1024ULL * 1024ULL; // Exige 6 MB total

        auto res = Storage::evaluateRestoreSpaceBudget(in);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.errorMessage.find("sdmc:/") != std::string::npos);
        REQUIRE(res.errorMessage.find("MB") != std::string::npos);
    }

    SECTION("Conteiner fixo save:/ quase cheio aprova quando save substituivel libera espaco suficiente") {
        Storage::RestoreSpaceBudgetInput in{};
        in.sdmcFreeBytes = 64ULL * 1024ULL * 1024ULL;
        in.saveFreeBytes = 512ULL * 1024ULL; // Apenas 512 KB livres restantes
        in.currentReplaceableSaveBytes = 3ULL * 1024ULL * 1024ULL; // 3 MB que serao limpos antes de extrair
        in.requiredUncompressedBytes = 3ULL * 1024ULL * 1024ULL + 128ULL * 1024ULL; // ~3.125 MB
        in.saveSafetyMarginBytes = 256ULL * 1024ULL; // Exige 3.375 MB; disponivel efetivo = 3.5 MB

        auto res = Storage::evaluateRestoreSpaceBudget(in);
        REQUIRE(res.ok);
        REQUIRE(res.errorMessage.empty());
    }

    SECTION("save:/ genuinamente insuficiente aborta antes de apagar arquivos locais") {
        Storage::RestoreSpaceBudgetInput in{};
        in.sdmcFreeBytes = 64ULL * 1024ULL * 1024ULL;
        in.saveFreeBytes = 128ULL * 1024ULL;
        in.currentReplaceableSaveBytes = 1ULL * 1024ULL * 1024ULL;
        in.requiredUncompressedBytes = 4ULL * 1024ULL * 1024ULL;
        in.saveSafetyMarginBytes = 256ULL * 1024ULL;

        auto res = Storage::evaluateRestoreSpaceBudget(in);
        REQUIRE_FALSE(res.ok);
        REQUIRE(res.errorMessage.find("save:/") != std::string::npos);
    }
}

TEST_CASE("ZipUtil & SaveManager - Inspecao PKZIP e Aborto Nao-Destrutivo", "[safety][restore]") {
    std::string root = "tests_tmp_safety";
    Storage::ZipUtil::cleanDirectory(root);
    MKDIR_SG(root.c_str());

    std::string srcCloudDir = root + "/cloud_src";
    std::string saveDir = root + "/save_target";
    std::string backupDir = root + "/backups";
    MKDIR_SG(srcCloudDir.c_str());
    MKDIR_SG((srcCloudDir + "/sub").c_str());
    MKDIR_SG(saveDir.c_str());
    MKDIR_SG(backupDir.c_str());

    std::string payloadA(12000, 'A');
    std::string payloadB(8000, 'B');
    writeTestFile(srcCloudDir + "/slot1.sav", payloadA);
    writeTestFile(srcCloudDir + "/sub/meta.dat", payloadB);

    std::string incomingZip = root + "/incoming.zip";
    REQUIRE(Storage::ZipUtil::zipDirectory(srcCloudDir, incomingZip));

    SECTION("inspectZipUncompressedSize soma exatamente o tamanho descomprimido de múltiplos arquivos") {
        uint64_t totalUncomp = 0;
        uint64_t fileCount = 0;
        REQUIRE(Storage::ZipUtil::inspectZipUncompressedSize(incomingZip, totalUncomp, fileCount));
        REQUIRE(fileCount == 2ULL);
        REQUIRE(totalUncomp == 20000ULL);
    }

    SECTION("SaveManager::restoreSaveToDirectory aborta sem tocar no save original quando falta espaco") {
        writeTestFile(saveDir + "/original.sav", "INTACT_USER_PROGRESS_V1");

        // save:/ com apenas 1 KB livre e ~23 bytes substituiveis -> menor que 20000 + 256 KB
        FakeSpaceProvider crampedSave(128ULL * 1024ULL * 1024ULL, 1024ULL);
        auto res = Storage::SaveManager::restoreSaveToDirectory(
            0x0100F2C0115B6000ULL,
            incomingZip,
            saveDir,
            backupDir,
            &crampedSave
        );

        REQUIRE_FALSE(res.success);
        REQUIRE(res.errorMessage.find("save:/") != std::string::npos);
        // Prova que nenhum arquivo em saveDir foi apagado ou alterado
        REQUIRE(readTestFile(saveDir + "/original.sav") == "INTACT_USER_PROGRESS_V1");
        REQUIRE(readTestFile(saveDir + "/slot1.sav").empty());
    }

    SECTION("SaveManager::restoreSaveToDirectory restaura quando ha espaco suficiente") {
        writeTestFile(saveDir + "/original.sav", "OLD_PROGRESS");

        FakeSpaceProvider plentySpace(256ULL * 1024ULL * 1024ULL, 64ULL * 1024ULL * 1024ULL);
        auto res = Storage::SaveManager::restoreSaveToDirectory(
            0x0100F2C0115B6000ULL,
            incomingZip,
            saveDir,
            backupDir,
            &plentySpace
        );

        REQUIRE(res.success);
        REQUIRE(res.restoredFilesCount == 2);
        REQUIRE(readTestFile(saveDir + "/slot1.sav") == payloadA);
        REQUIRE(readTestFile(saveDir + "/sub/meta.dat") == payloadB);
        REQUIRE(readTestFile(saveDir + "/original.sav").empty());
    }

    Storage::ZipUtil::cleanDirectory(root);
}
