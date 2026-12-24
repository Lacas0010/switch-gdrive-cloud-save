#include "catch.hpp"
#include "fake_save_fs.hpp"
#include "storage/zip_util.hpp"
#include <chrono>
#include <thread>

using namespace TestFs;
using Storage::SaveAccess;
using Storage::ScopedSave;

static constexpr u64 kGame = 0x0100000000010000ULL;
static constexpr u64 kOther = 0x01006F8002326000ULL;

TEST_CASE("SaveFs - Nunca monta save de outro perfil", "[savefs][profile]") {
    FakeSaveFs save("tests_tmp_savefs");
    const auto ana = account(kGame, 0xA);
    const auto bia = account(kGame, 0xB);
    save.add(bia, {{"p.sav", "PROGRESSO_DA_BIA"}});

    {
        ScopedSave ro(ana, SaveAccess::READ_ONLY);
        REQUIRE_FALSE(ro.isMounted());
        REQUIRE(ro.status() == Storage::SaveMountStatus::NOT_FOUND);
    }
    {
        ScopedSave rw(ana, SaveAccess::READ_WRITE);
        REQUIRE_FALSE(rw.isMounted());
    }
    REQUIRE(save.createCount == 0);

    // Restauração para Ana cria o save dela e não encosta no da Bia
    writeFile("tests_tmp_savefs/src/p.sav", "SAVE_DA_NUVEM");
    REQUIRE(Storage::ZipUtil::zipDirectory("tests_tmp_savefs/src", "tests_tmp_savefs/in.zip"));
    auto res = Storage::SaveManager::restoreSaveFromZip(ana, "tests_tmp_savefs/in.zip");
    REQUIRE(res.success);
    REQUIRE(save.createCount == 1);
    REQUIRE(save.content(ana, "p.sav") == "SAVE_DA_NUVEM");
    REQUIRE(save.content(bia, "p.sav") == "PROGRESSO_DA_BIA");
}

TEST_CASE("SaveFs - Falha de montagem nao cria particao", "[savefs][create]") {
    FakeSaveFs save("tests_tmp_savefs");
    const auto ana = account(kGame, 0xA);
    save.add(ana, {{"p.sav", "X"}});
    save.failMount = true; // Jogo aberto
    {
        ScopedSave rw(ana, SaveAccess::READ_WRITE_CREATE);
        REQUIRE_FALSE(rw.isMounted());
        REQUIRE(rw.status() == Storage::SaveMountStatus::FAILED);
    }
    REQUIRE(save.createCount == 0);

    save.failMount = false;
    const Storage::SaveKey invalid = account(0, 0xA);
    ScopedSave zero(invalid, SaveAccess::READ_WRITE_CREATE);
    REQUIRE_FALSE(zero.isMounted());
    REQUIRE(save.createCount == 0);
}

TEST_CASE("SaveFs - Somente leitura nao faz commit e escrita sem commit e descartada", "[savefs][commit]") {
    FakeSaveFs save("tests_tmp_savefs");
    const auto ana = account(kGame, 0xA);
    save.add(ana, {{"p.sav", "ORIGINAL"}});
    {
        ScopedSave ro(ana, SaveAccess::READ_ONLY);
        REQUIRE(ro.isMounted());
        REQUIRE_FALSE(ro.commit());
    }
    REQUIRE(save.commitCount == 0);
    {
        ScopedSave rw(ana, SaveAccess::READ_WRITE);
        writeFile(rw.root() + "p.sav", "ESTRAGADO");
        REQUIRE(rw.discardChanges());
        REQUIRE(readFile(rw.root() + "p.sav") == "ORIGINAL");
        writeFile(rw.root() + "p.sav", "ESTRAGADO");
    }
    REQUIRE(save.content(ana, "p.sav") == "ORIGINAL");
}

TEST_CASE("SaveFs - Duas threads nunca montam ao mesmo tempo", "[savefs][threads]") {
    FakeSaveFs save("tests_tmp_savefs");
    const auto a = account(kGame, 0xA);
    const auto b = account(kOther, 0xA);
    save.add(a, {{"p.sav", "JOGO_A"}});
    save.add(b, {{"p.sav", "JOGO_B"}});

    std::atomic<int> wrong{0};
    auto reader = [&](const Storage::SaveKey& key, const char* expected) {
        for (int i = 0; i < 25; ++i) {
            ScopedSave m(key, SaveAccess::READ_ONLY);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            if (readFile(m.root() + "p.sav") != expected) ++wrong;
        }
    };
    std::thread t1(reader, a, "JOGO_A");
    std::thread t2(reader, b, "JOGO_B");
    t1.join();
    t2.join();
    REQUIRE(wrong.load() == 0);
    REQUIRE_FALSE(save.overlapped.load());
}

TEST_CASE("SaveManager - Consulta usa data real, monta uma vez e reaproveita ate novo commit", "[savefs][stats]") {
    FakeSaveFs save("tests_tmp_savefs");
    const auto ana = account(kGame, 0xA);
    save.add(ana, {{"p.sav", "12345678"}, {"dir/q.sav", "1234"}}, 1800000000);

    Storage::SaveManager mgr;
    auto first = mgr.getLocalSaveStats(ana);
    REQUIRE(first.readable);
    REQUIRE(first.hasCrc);
    REQUIRE(first.bytes == 12U);
    REQUIRE(first.modifiedTime == 1800000000);
    REQUIRE(save.mountCount.load() == 1);
    REQUIRE(save.writeMountCount.load() == 0);

    auto again = mgr.getLocalSaveStats(ana);
    REQUIRE(again.crc32 == first.crc32);
    REQUIRE(save.mountCount.load() == 1);

    save.play(ana, "p.sav", "87654321", 1800000500);
    auto changed = mgr.getLocalSaveStats(ana);
    REQUIRE(changed.crc32 != first.crc32);
    REQUIRE(changed.modifiedTime == 1800000500);
    REQUIRE(save.mountCount.load() == 2);

    // Consulta cancelada não vira resultado válido em cache
    save.play(ana, "p.sav", "ABCDEFGH", 1800000900);
    std::atomic<bool> cancel{true};
    REQUIRE_FALSE(mgr.getLocalSaveStats(ana, &cancel).hasCrc);
    REQUIRE(mgr.getLocalSaveStats(ana).hasCrc);
}

TEST_CASE("SaveManager - Lista apenas saves do perfil ativo", "[savefs][list]") {
    FakeSaveFs save("tests_tmp_savefs");
    save.add(account(kGame, 0xA), {{"p", "1"}});
    save.add(account(kOther, 0xB), {{"p", "1"}});
    Storage::SaveManager mgr;
    auto list = mgr.listAvailableSaves(uid(0xA));
    REQUIRE(list.size() == 1U);
    REQUIRE(list[0].titleId == kGame);

    // O save do console aparece para qualquer perfil, identificado como tal
    save.add(device(kOther), {{"p", "1"}});
    for (u64 user : {0xAULL, 0xCULL}) {
        list = mgr.listAvailableSaves(uid(user));
        const auto dev = std::find_if(list.begin(), list.end(), [](const auto& g) { return g.isDeviceSave; });
        REQUIRE(dev != list.end());
        REQUIRE(Storage::ownerTag(dev->key()) == Storage::kDeviceOwner);
        REQUIRE(list.size() == (user == 0xAULL ? 2U : 1U));
    }
}
