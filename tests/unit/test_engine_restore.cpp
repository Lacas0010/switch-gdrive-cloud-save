#include "app_fixture.hpp"
#include "catch.hpp"
#include "utils/time_util.hpp"

using namespace TestFs;

namespace {
    const std::string kMine = Storage::formatUid(activeUid());

    struct World {
        FakeSaveFs save{"tests_tmp_engine"};
        FakeDrive drive;
        World() { writeConfig(); }
        std::string root() { return drive.folder("Switch Saves"); }
        std::string rootName(u64 tid) { return Network::DriveClient::rootFileName(tid, kMine); }
    };
} // namespace

TEST_CASE("Restaurar Todos - preserva progresso local que nao esta na nuvem", "[engine][restore]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "HORA_10"}});
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 1);

    // Jogou depois do backup; o relógio do save é irrelevante para a decisão
    w.save.play(mine(kZelda), "p.sav", "HORA_12", 100);
    w.drive.find(w.rootName(kZelda))->modified += 1000000;
    auto s = app.restoreAll();
    REQUIRE(s.keptCount == 1);
    REQUIRE(s.successCount == 0);
    REQUIRE(s.failCount == 0);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "HORA_12");
    REQUIRE(w.save.writeMountCount.load() == 0);
}

TEST_CASE("Restaurar Todos - atualiza save identico ao ultimo sync e preserva conflito", "[engine][restore]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "HORA_10"}});
    w.save.add(mine(kMario), {{"p.sav", "FASE_1"}});
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 2);

    // Outro aparelho envia versões novas dos dois; o Mario também mudou aqui
    for (u64 tid : {kZelda, kMario}) {
        w.drive.byId(w.drive.find(w.rootName(tid))->id)->trashed = true;
        cloudSave(w.drive, w.rootName(tid), w.root(), {{"p.sav", "NOVO_DA_NUVEM"}});
    }
    w.save.play(mine(kMario), "p.sav", "FASE_2", 9999999);

    auto s = app.restoreAll();
    REQUIRE(s.successCount == 1);
    REQUIRE(s.keptCount == 1);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "NOVO_DA_NUVEM");
    REQUIRE(w.save.content(mine(kMario), "p.sav") == "FASE_2");

    // Repetir não baixa nem grava de novo
    const size_t downloads = w.drive.requests("alt=media");
    s = app.restoreAll();
    REQUIRE(s.skippedCount == 1);
    REQUIRE(w.drive.requests("alt=media") == downloads);
}

TEST_CASE("Restaurar Todos - sem referencia de sync nao sobrescreve", "[engine][restore]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "LOCAL"}}, 10);
    cloudSave(w.drive, w.rootName(kZelda), w.root(), {{"p.sav", "NUVEM"}});
    App app(w.drive);
    auto s = app.restoreAll();
    REQUIRE(s.keptCount == 1);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "LOCAL");
}

TEST_CASE("Restaurar Todos - cria save ausente e preenche save vazio", "[engine][restore]") {
    World w;
    w.save.add(mine(kMario), {});
    cloudSave(w.drive, w.rootName(kZelda), w.root(), {{"p.sav", "Z"}});
    cloudSave(w.drive, w.rootName(kMario), w.root(), {{"p.sav", "M"}});
    App app(w.drive);
    auto s = app.restoreAll();
    REQUIRE(s.successCount == 2);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "Z");
    REQUIRE(w.save.content(mine(kMario), "p.sav") == "M");
}

TEST_CASE("Restaurar Todos - ignora pastas e arquivos que nao sao save", "[engine][restore]") {
    World w;
    const std::string root = w.root();
    w.drive.folder("0100000000010000", root);
    w.drive.add("notas.txt", root, "oi");
    w.drive.add("save_xyz.zip", root, "oi");
    App app(w.drive);
    auto s = app.restoreAll();
    REQUIRE(s.success);
    REQUIRE(s.totalProcessed == 0);
    REQUIRE(w.drive.requests("alt=media") == 0U);
}

TEST_CASE("Restaurar Todos - falha de rede ou pagina perdida aparece como erro", "[engine][restore]") {
    World w;
    for (u64 i = 0; i < 5; ++i) cloudSave(w.drive, w.rootName(kMario + (i << 16U)), w.root(), {{"p", "1"}});
    w.drive.pageSize = 2;
    App app(w.drive);
    w.drive.fault = [](const Network::HttpRequest& r) { return r.url.find("pageToken=") != std::string::npos ? 403 : 0; };
    auto s = app.restoreAll();
    REQUIRE_FALSE(s.success);
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("Google Drive") != std::string::npos);
    REQUIRE(w.save.slots.empty()); // A primeira página não é tratada como lista completa

    w.drive.fault = [](const Network::HttpRequest&) { return -1; };
    s = app.restoreAll();
    REQUIRE(s.failCount == 1);

    w.drive.fault = nullptr;
    REQUIRE(app.restoreAll().successCount == 5);
}

TEST_CASE("Restaurar Todos - save local ilegivel nao e sobrescrito", "[engine][restore]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "LOCAL"}});
    App app(w.drive);
    app.backupAll();
    w.drive.byId(w.drive.find(w.rootName(kZelda))->id)->trashed = true;
    cloudSave(w.drive, w.rootName(kZelda), w.root(), {{"p.sav", "NOVO"}});
    w.save.play(mine(kZelda), "p.sav", "LOCAL2", 77);
    w.save.failMount = true; // Jogo aberto
    auto s = app.restoreAll();
    REQUIRE(s.failCount == 1);
    REQUIRE(w.save.createCount == 0);
    w.save.failMount = false;
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "LOCAL2");
}

TEST_CASE("Restaurar Todos - relogio descalibrado bloqueia; datas do save nao", "[engine][restore]") {
    World w;
    w.save.add(mine(kMario), {{"p.sav", "M"}}, 5); // Save com data de 1970 não atrapalha
    cloudSave(w.drive, w.rootName(kZelda), w.root(), {{"p.sav", "Z"}});
    App app(w.drive);
    Utils::TimeUtil::fixedNowRef() = 1000000;
    auto s = app.restoreAll();
    Utils::TimeUtil::fixedNowRef() = 0;
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("Relógio") != std::string::npos);
    REQUIRE(w.save.slots.size() == 1U);
    REQUIRE(app.restoreAll().successCount == 1);
}

TEST_CASE("Decisao em lote - tabela completa", "[engine][decision]") {
    using D = Core::BulkRestoreDecision;
    Core::BulkRestoreInput in;
    REQUIRE(Core::decideBulkRestore(in) == D::RESTORE); // Sem save local
    in.localExists = true;
    REQUIRE(Core::decideBulkRestore(in) == D::UNREADABLE);
    in.localEmpty = true;
    REQUIRE(Core::decideBulkRestore(in) == D::RESTORE);
    in.localEmpty = false;
    in.hasLocalCrc = true;
    in.localCrc = 1;
    REQUIRE(Core::decideBulkRestore(in) == D::KEEP_LOCAL); // Arquivo remoto antigo, sem CRC
    in.hasRemoteCrc = true;
    in.remoteCrc = 2;
    REQUIRE(Core::decideBulkRestore(in) == D::KEEP_LOCAL); // Nunca sincronizado
    in.hasLastSyncedCrc = true;
    in.lastSyncedCrc = 1;
    REQUIRE(Core::decideBulkRestore(in) == D::RESTORE); // Só a nuvem mudou
    in.lastSyncedCrc = 2;
    REQUIRE(Core::decideBulkRestore(in) == D::KEEP_LOCAL); // Só o local mudou
    in.lastSyncedCrc = 3;
    REQUIRE(Core::decideBulkRestore(in) == D::KEEP_LOCAL); // Os dois mudaram
    in.remoteCrc = 1;
    REQUIRE(Core::decideBulkRestore(in) == D::IN_SYNC);
}

TEST_CASE("Restauracao cancelada - some do resumo, a menos que o save tenha sido danificado", "[engine][restore][cancel]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "ORIGINAL"}}).journalBytes = 256U * 1024U;
    std::string big(1024U * 1024U, 'x');
    writeFile("tests_tmp_engine/src/p.sav", big);
    REQUIRE(Storage::ZipUtil::zipDirectory("tests_tmp_engine/src", "tests_tmp_engine/l.zip"));
    App app(w.drive);
    w.save.onCommit = [&](int) { app.engine.requestCancel(); };
    REQUIRE(app.engine.startLocalRestore(mine(kZelda), "tests_tmp_engine/l.zip"));
    auto s = app.wait();
    REQUIRE(s.cancelled);
    REQUIRE(s.failCount == 0);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "ORIGINAL");

    w.save.failCommitAfter = w.save.commitCount + 1; // A recuperação também falha
    REQUIRE(app.engine.startLocalRestore(mine(kZelda), "tests_tmp_engine/l.zip"));
    s = app.wait();
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("ATENÇÃO") != std::string::npos);
}
