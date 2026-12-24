#include "catch.hpp"
#include "fake_save_fs.hpp"
#include "switch_test_hooks.hpp"
#include "core/safety_guards.hpp"
#include "storage/space_guard.hpp"
#include "storage/save_manager.hpp"
#include "storage/zip_util.hpp"
#include <string>
#include <vector>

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

TEST_CASE("SaveManager - Falta de espaco aborta sem tocar no save", "[safety][restore]") {
    using namespace TestFs;
    FakeSaveFs save("tests_tmp_safety");
    const auto key = account(0x0100F2C0115B6000ULL, 0xA);
    save.add(key, {{"original.sav", "INTACT_USER_PROGRESS_V1"}});
    writeFile("tests_tmp_safety/src/slot1.sav", std::string(12000, 'A'));
    writeFile("tests_tmp_safety/src/sub/meta.dat", std::string(8000, 'B'));
    const std::string zip = "tests_tmp_safety/in.zip";
    REQUIRE(Storage::ZipUtil::zipDirectory("tests_tmp_safety/src", zip));

    Storage::ZipUtil::ZipInfo info;
    REQUIRE(Storage::ZipUtil::inspectZip(zip, info));
    REQUIRE(info.files == 2ULL);
    REQUIRE(info.bytes == 20000ULL);

    const FakeSpaceProvider crampedSave(128ULL * 1024ULL * 1024ULL, 1024ULL);
    auto res = Storage::SaveManager::restoreSaveFromZip(key, zip, nullptr, &crampedSave);
    REQUIRE_FALSE(res.success);
    REQUIRE(res.errorMessage.find("save:/") != std::string::npos);
    REQUIRE(save.commitCount == 0);

    const FakeSpaceProvider crampedSd(1024ULL, 64ULL * 1024ULL * 1024ULL);
    res = Storage::SaveManager::restoreSaveFromZip(key, zip, nullptr, &crampedSd);
    REQUIRE_FALSE(res.success);
    REQUIRE(res.errorMessage.find("sdmc:/") != std::string::npos);
    REQUIRE(save.content(key, "original.sav") == "INTACT_USER_PROGRESS_V1");

    const FakeSpaceProvider plenty(256ULL * 1024ULL * 1024ULL, 64ULL * 1024ULL * 1024ULL);
    res = Storage::SaveManager::restoreSaveFromZip(key, zip, nullptr, &plenty);
    REQUIRE(res.success);
    REQUIRE(res.restoredFilesCount == 2U);
    REQUIRE(save.content(key, "slot1.sav") == std::string(12000, 'A'));
    REQUIRE(save.content(key, "sub/meta.dat") == std::string(8000, 'B'));
    REQUIRE(save.content(key, "original.sav").empty());
}
