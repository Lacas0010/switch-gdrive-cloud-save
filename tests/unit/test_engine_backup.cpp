#include "app_fixture.hpp"
#include "catch.hpp"

using namespace TestFs;

namespace {
    const std::string kDir = "tests_tmp_engine";
    const std::string kMe = Storage::formatUid(activeUid());

    struct World {
        FakeSaveFs save{kDir};
        FakeDrive drive;
        explicit World(const std::string& extraConfig = "") { writeConfig(extraConfig); }
        std::string rootName(u64 tid) { return Network::DriveClient::rootFileName(tid, kMe); }
        std::vector<FakeDrive::File*> history(u64 tid, const std::string& owner = kMe) {
            return drive.children(drive.folder(owner, drive.folder(rootName(tid).substr(5U, 16U), drive.folder("Switch Saves"))));
        }
    };

    bool has(const Network::HttpRequest& r, const char* needle) { return r.url.find(needle) != std::string::npos; }

    std::string noise(size_t n) {
        std::string s(n, '\0');
        unsigned x = 12345U;
        for (char& c : s) {
            x = x * 1664525U + 1013904223U;
            c = static_cast<char>(x >> 24U);
        }
        return s;
    }

    bool entryOf(App& app, u64 tid, Storage::ManifestEntry& e) { return app.saves.manifest().getEntry(kMe, tid, e); }
} // namespace

TEST_CASE("Backup - envia uma vez, historico copiado no servidor e segundo backup pulado", "[engine][backup]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "HORA_1"}, {"s/q.sav", "Q"}});
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 1);
    const FakeDrive::File root = *w.drive.find(w.rootName(kZelda));
    REQUIRE(w.drive.uploadedBytes == root.content.size());
    REQUIRE(w.history(kZelda).size() == 1U);
    REQUIRE(w.history(kZelda)[0]->content == root.content);
    REQUIRE(w.history(kZelda)[0]->props == root.props);
    REQUIRE(w.history(kZelda)[0]->name.compare(0U, 50U, "01007EF00011E000_" + kMe + "_") == 0);

    REQUIRE(app.backupAll().skippedCount == 1);
    REQUIRE(w.drive.uploadedBytes == root.content.size());

    // Progresso novo atualiza o MESMO arquivo e acrescenta uma versão
    w.save.play(mine(kZelda), "p.sav", "HORA_2", 2000);
    REQUIRE(app.backupAll().successCount == 1);
    REQUIRE(w.drive.find(w.rootName(kZelda))->id == root.id);
    REQUIRE(w.history(kZelda).size() == 2U);
}

TEST_CASE("Backup - toda resposta de erro no envio e falha e nao muda a referencia local", "[engine][backup][http]") {
    for (int status : {400, 403, 404, 413, 500, 503, -1}) {
        World w(", \"max_snapshots\": 1, \"max_weekly_snapshots\": 0");
        w.save.add(mine(kZelda), {{"p.sav", "HORA_1"}});
        App app(w.drive);
        REQUIRE(app.backupAll().successCount == 1);
        Storage::ManifestEntry before;
        REQUIRE(entryOf(app, kZelda, before));
        const std::string cloud = w.drive.find(w.rootName(kZelda))->content;

        w.save.play(mine(kZelda), "p.sav", "HORA_2", 2000);
        w.drive.fault = [status](const Network::HttpRequest& r) { return has(r, "/upload/") ? status : 0; };
        const auto s = app.backupAll();
        REQUIRE_FALSE(s.success);
        REQUIRE(s.failCount == 1);
        REQUIRE(s.successCount == 0);
        REQUIRE(s.headline.find(status > 0 ? std::to_string(status) : "rede") != std::string::npos);
        Storage::ManifestEntry after;
        REQUIRE(entryOf(app, kZelda, after));
        REQUIRE(after.lastSyncedSha256 == before.lastSyncedSha256);
        REQUIRE(after.lastSyncedModifiedTime == before.lastSyncedModifiedTime);
        REQUIRE(w.drive.find(w.rootName(kZelda))->content == cloud);
        REQUIRE(w.history(kZelda).size() == 1U); // Nenhuma versão antiga foi removida

        w.drive.fault = nullptr;
        REQUIRE(app.backupAll().successCount == 1);
        REQUIRE(w.drive.countNamed(w.rootName(kZelda)) == 1U);
    }
}

TEST_CASE("Backup - historico que falha e avisado e refeito no proximo backup", "[engine][backup][history]") {
    World w(", \"max_snapshots\": 1, \"max_weekly_snapshots\": 0");
    w.save.add(mine(kZelda), {{"p.sav", "HORA_1"}});
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 1);
    const std::string oldSnapshot = w.history(kZelda)[0]->id;
    const std::string folderId = w.history(kZelda)[0]->parent;
    for (const char* ts : {"1700000000", "1700000001"}) {
        w.drive.add("01007EF00011E000_" + kMe + "_" + ts + "_0000AAAA.zip", folderId, "x");
    }

    w.save.play(mine(kZelda), "p.sav", "HORA_2", 2000);
    // A cópia e o reenvio do histórico falham; a atualização (PATCH) do principal funciona
    w.drive.fault = [](const Network::HttpRequest& r) { return r.method == "POST" && (has(r, "/copy") || has(r, "/upload/")) ? 403 : 0; };
    auto s = app.backupAll();
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("histórico") != std::string::npos);
    Storage::ManifestEntry e;
    REQUIRE(entryOf(app, kZelda, e));
    REQUIRE(e.historyPending);
    REQUIRE(w.history(kZelda).size() == 3U); // Limpeza não roda depois de falha

    // Pendência sobrevive a fechar o app e não é pulada como "sem alterações"
    w.drive.fault = nullptr;
    App reopened(w.drive);
    s = reopened.backupAll();
    REQUIRE(s.successCount == 1);
    REQUIRE(entryOf(reopened, kZelda, e));
    REQUIRE_FALSE(e.historyPending);
    REQUIRE(w.history(kZelda).size() == 1U);
    REQUIRE(w.history(kZelda)[0]->id != oldSnapshot); // Agora sim a antiga saiu
    REQUIRE(reopened.backupAll().skippedCount == 1);
}

TEST_CASE("Backup - copia recusada pelo servidor usa reenvio", "[engine][backup][history]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "HORA_1"}});
    App app(w.drive);
    w.drive.fault = [](const Network::HttpRequest& r) { return has(r, "/copy") ? 403 : 0; };
    REQUIRE(app.backupAll().successCount == 1);
    REQUIRE(w.history(kZelda).size() == 1U);
    REQUIRE(w.history(kZelda)[0]->content == w.drive.find(w.rootName(kZelda))->content);
}

TEST_CASE("Backup - falha de consulta ou resposta perdida nunca duplica arquivo nem pasta", "[engine][backup][duplicates]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "HORA_1"}});
    {
        App app(w.drive);
        REQUIRE(app.backupAll().successCount == 1);
    }
    for (int status : {403, 500, -1}) {
        for (int skip = 0; skip < 6; ++skip) {
            // A N-ésima consulta falha, seja pasta, subpasta ou arquivo
            w.save.play(mine(kZelda), "p.sav", "V" + std::to_string(status) + std::to_string(skip), 3000 + skip);
            const size_t total = w.drive.files.size();
            int seen = 0;
            w.drive.fault = [&](const Network::HttpRequest& r) {
                return r.method == "GET" && seen++ >= skip ? status : 0;
            };
            App app(w.drive);
            const auto s = app.backupAll();
            if (s.failCount == 1) REQUIRE(w.drive.files.size() == total);
            w.drive.fault = nullptr;
            REQUIRE(w.drive.countNamed("Switch Saves") == 1U);
            REQUIRE(w.drive.countNamed(w.rootName(kZelda)) == 1U);
            REQUIRE(w.drive.countNamed(kMe) == 1U);
            if (w.drive.files.size() != total) break; // Todas as consultas passaram
        }
    }

    // Primeiro envio de outro jogo: o servidor grava, mas a resposta se perde
    w.save.add(mine(kMario), {{"p.sav", "M"}});
    w.drive.loseResponse = [](const Network::HttpRequest& r) { return has(r, "/upload/"); };
    App app(w.drive);
    REQUIRE(app.backup(mine(kMario)).failCount == 1);
    w.drive.loseResponse = nullptr;
    REQUIRE(app.backup(mine(kMario)).failCount == 0);
    REQUIRE(w.drive.countNamed(w.rootName(kMario)) == 1U);
}

TEST_CASE("Backup - pasta renomeada pelo usuario continua sendo usada, mesmo com erro na consulta", "[engine][backup][duplicates]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "HORA_1"}});
    {
        App app(w.drive);
        REQUIRE(app.backupAll().successCount == 1);
    }
    FakeDrive::File* folder = w.drive.find("Switch Saves");
    folder->name = "Meus Saves";
    const std::string byId = "/files/" + folder->id;
    const size_t total = w.drive.files.size();
    w.save.play(mine(kZelda), "p.sav", "HORA_2", 2000);
    for (int status : {403, 500, -1}) {
        w.drive.fault = [&](const Network::HttpRequest& r) { return has(r, byId.c_str()) ? status : 0; };
        App app(w.drive);
        REQUIRE(app.backupAll().failCount == 1);
        REQUIRE(w.drive.files.size() == total); // Nenhuma pasta "Switch Saves" nova
    }
    w.drive.fault = nullptr;
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 1);
    REQUIRE(w.drive.countNamed("Switch Saves") == 0U);
}

TEST_CASE("Backup - um jogo com erro nao impede os outros", "[engine][backup]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "Z"}});
    w.save.add(mine(kMario), {{"p.sav", "M"}});
    App app(w.drive);
    int uploads = 0;
    w.drive.fault = [&](const Network::HttpRequest& r) { return has(r, "/upload/") && uploads++ == 0 ? 403 : 0; };
    const auto s = app.backupAll();
    REQUIRE(s.failCount == 1);
    REQUIRE(s.successCount == 1);
    REQUIRE(s.totalProcessed == 2);
}

TEST_CASE("Backup - token vencido e limite de requisicoes sao resolvidos sozinhos", "[engine][backup][http]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "Z"}});
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 1);
    w.drive.validToken = "token-2"; // O token em uso deixa de valer no meio da sessão
    w.save.play(mine(kZelda), "p.sav", "Z2", 2000);
    REQUIRE(app.backupAll().successCount == 1);

    int n = 0;
    w.drive.fault = [&](const Network::HttpRequest&) { return ++n % 2 == 1 ? 429 : 0; };
    w.save.play(mine(kZelda), "p.sav", "Z3", 3000);
    REQUIRE(app.backupAll().successCount == 1);

    w.drive.fault = nullptr;
    w.drive.tokenRevoked = true;
    App revoked(w.drive);
    const auto s = revoked.backupAll();
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("vincule a conta novamente") != std::string::npos);
}

TEST_CASE("Backup - arquivo grande em partes, com queda no meio", "[engine][backup][resumable]") {
    World w;
    const std::string big = noise(6U * 1024U * 1024U);
    w.save.add(mine(kZelda), {{"p.sav", big}});
    App app(w.drive);
    int chunks = 0;
    w.drive.fault = [&](const Network::HttpRequest& r) { return has(r, "https://session/") && ++chunks == 2 ? 503 : 0; };
    REQUIRE(app.backupAll().successCount == 1);
    REQUIRE(chunks > 3);
    REQUIRE(w.history(kZelda).size() == 1U);

    writeFile(kDir + "/cloud.zip", w.drive.find(w.rootName(kZelda))->content);
    uint64_t bytes = 0;
    REQUIRE(Storage::ZipUtil::verifyZipIntegrity(kDir + "/cloud.zip", &bytes));
    REQUIRE(bytes == big.size());

    // Sessão recusada: falha clara, arquivo da nuvem intacto
    w.save.play(mine(kZelda), "p.sav", big + "x", 2000);
    w.drive.fault = [](const Network::HttpRequest& r) { return has(r, "uploadType=resumable") ? 403 : 0; };
    const auto s = app.backupAll();
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("403") != std::string::npos);
    REQUIRE(readFile(kDir + "/cloud.zip") == w.drive.find(w.rootName(kZelda))->content);
}

TEST_CASE("Download - erro HTTP, rede caida ou corpo cortado nao tocam no save", "[engine][restore][http]") {
    World w;
    w.save.add(mine(kZelda), {{"p.sav", "LOCAL"}});
    cloudSave(w.drive, w.rootName(kZelda), w.drive.folder("Switch Saves"), {{"p.sav", "NUVEM"}});
    App app(w.drive);
    std::vector<Network::DriveFileInfo> files;
    REQUIRE(app.client.listDriveSaves(files));
    REQUIRE(files.size() == 1U);

    for (int status : {403, 404, 500, -1, 0}) {
        w.drive.truncateDownloads = status == 0;
        w.drive.fault = [status](const Network::HttpRequest& r) { return has(r, "alt=media") ? status : 0; };
        REQUIRE(app.engine.startSingleRestore(mine(kZelda), files[0], false));
        const auto s = app.wait();
        REQUIRE(s.failCount == 1);
        // A mensagem é a causa real, não "ZIP inválido"
        if (status > 0) REQUIRE(s.headline.find("HTTP " + std::to_string(status)) != std::string::npos);
        REQUIRE(w.save.writeMountCount.load() == 0);
        REQUIRE(fs::is_empty(Utils::AppPaths::temp())); // Nada fica para trás no cartão
        Storage::ManifestEntry e;
        REQUIRE_FALSE(entryOf(app, kZelda, e));
    }
    w.drive.truncateDownloads = false;
    w.drive.fault = nullptr;
    REQUIRE(app.engine.startSingleRestore(mine(kZelda), files[0], false));
    REQUIRE(app.wait().successCount == 1);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "NUVEM");
}

// ============================================================================
// Perfis separados no Drive
// ============================================================================

TEST_CASE("Perfis - cada um tem seu arquivo, historico e data de sync", "[engine][profiles]") {
    World w;
    const auto bia = account(kZelda, 0xB1A);
    const std::string biaTag = Storage::ownerTag(bia);
    w.save.add(mine(kZelda), {{"p.sav", "MEU"}});
    w.save.add(bia, {{"p.sav", "DA_BIA"}});
    App app(w.drive);

    REQUIRE(app.backup(bia).successCount == 1);
    REQUIRE(app.saves.listAvailableSaves(bia.uid)[0].lastBackup > 0);
    REQUIRE(app.saves.listAvailableSaves(activeUid())[0].lastBackup == 0); // O meu ainda não foi enviado
    REQUIRE(app.backup(mine(kZelda)).successCount == 1);

    REQUIRE(w.drive.find("save_01007EF00011E000_" + kMe + ".zip") != nullptr);
    const FakeDrive::File* hers = w.drive.find("save_01007EF00011E000_" + biaTag + ".zip");
    REQUIRE(hers != nullptr);
    REQUIRE(w.history(kZelda).size() == 1U);
    REQUIRE(w.history(kZelda, biaTag).size() == 1U);

    // Meu backup novo não altera o dela, e o lote nunca coloca o save dela no meu
    const std::string before = hers->content;
    w.save.play(mine(kZelda), "p.sav", "MEU_2", 2000);
    REQUIRE(app.backupAll().successCount == 1);
    REQUIRE(w.drive.find(hers->name)->content == before);
    w.drive.find(hers->name)->modified += 1000000;
    app.restoreAll();
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "MEU_2");
    REQUIRE(w.save.content(bia, "p.sav") == "DA_BIA");
}

TEST_CASE("Perfis - backup de outro perfil aparece com aviso e so restaura individualmente", "[engine][profiles]") {
    World w;
    const std::string other = Storage::formatUid(uid(0xB1A));
    cloudSave(w.drive, Network::DriveClient::rootFileName(kZelda, other), w.drive.folder("Switch Saves"), {{"p.sav", "OUTRO"}});
    App app(w.drive);
    auto s = app.restoreAll();
    REQUIRE(s.keptCount == 1);
    REQUIRE(s.headline.find("outro perfil") != std::string::npos);
    REQUIRE(w.save.slots.empty());

    std::vector<Network::DriveFileInfo> files;
    REQUIRE(app.client.listDriveSaves(files));
    const auto targets = Core::selectRestoreTargets(files, activeUid());
    REQUIRE(targets.size() == 1U);
    REQUIRE(targets[0].source == Core::RestoreSource::OTHER_PROFILE);
    REQUIRE(app.engine.startSingleRestore(targets[0].key, targets[0].file));
    REQUIRE(app.wait().successCount == 1);
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "OUTRO");
}

TEST_CASE("Perfis - backups antigos sem dono continuam legiveis e intactos", "[engine][profiles][legacy]") {
    World w;
    const std::string root = w.drive.folder("Switch Saves");
    const std::string legacyName = "save_01007EF00011E000.zip";
    cloudSave(w.drive, legacyName, root, {{"p.sav", "ANTIGO"}});
    cloudSave(w.drive, "save_0100000000010000.zip", root, {{"p.sav", "MARIO_ANTIGO"}});
    w.save.add(mine(kZelda), {{"p.sav", "LOCAL"}});
    App app(w.drive);

    // Em lote: preenche o que falta, mas não troca um save existente por um de dono desconhecido
    auto s = app.restoreAll();
    REQUIRE(s.successCount == 1);
    REQUIRE(s.keptCount == 1);
    REQUIRE(w.save.content(mine(kMario), "p.sav") == "MARIO_ANTIGO");
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "LOCAL");

    // O primeiro backup cria o arquivo novo ao lado e não toca no antigo
    const std::string before = w.drive.find(legacyName)->content;
    REQUIRE(app.backup(mine(kZelda)).successCount == 1);
    REQUIRE(w.drive.find(legacyName)->content == before);
    REQUIRE(w.drive.find(w.rootName(kZelda)) != nullptr);

    // Com arquivo próprio, o antigo deixa de competir na lista
    std::vector<Network::DriveFileInfo> files;
    REQUIRE(app.client.listDriveSaves(files));
    int zelda = 0;
    for (const auto& t : Core::selectRestoreTargets(files, activeUid())) {
        if (t.key.titleId != kZelda) continue;
        ++zelda;
        REQUIRE(t.source == Core::RestoreSource::OWN);
    }
    REQUIRE(zelda == 1);
}

TEST_CASE("Save de dispositivo - entra no backup completo e volta para o save do console", "[engine][device]") {
    World w;
    const auto dev = device(kZelda);
    w.save.add(dev, {{"ilha.sav", "ILHA"}});
    w.save.add(mine(kZelda), {{"p.sav", "MEU"}});
    App app(w.drive);
    REQUIRE(app.backupAll().successCount == 2);
    REQUIRE(w.drive.find("save_01007EF00011E000_DEVICE.zip") != nullptr);
    REQUIRE(w.history(kZelda, "DEVICE").size() == 1U);
    REQUIRE(app.backupAll().skippedCount == 2);

    // Console novo: o save não existe e é criado como save do console, não do perfil
    w.save.slots.erase(FakeSaveFs::id(dev));
    std::error_code ec;
    fs::remove_all(w.save.committed(dev), ec);
    app.restoreAll();
    REQUIRE(w.save.content(dev, "ilha.sav") == "ILHA");
    REQUIRE(w.save.content(mine(kZelda), "p.sav") == "MEU");
    REQUIRE_FALSE(fs::exists(w.save.committed(mine(kZelda)) / "ilha.sav"));
}

TEST_CASE("Historico - max_snapshots limita, 0 guarda tudo e dry_run nao remove", "[engine][backup][retention]") {
    struct Row { const char* config; size_t expected; };
    for (const Row& row : {Row{", \"max_snapshots\": 2, \"max_weekly_snapshots\": 0", 2U}, Row{", \"max_snapshots\": 0", 6U},
                           Row{", \"max_snapshots\": 2, \"max_weekly_snapshots\": 0, \"dry_run\": true", 6U}}) {
        World w(row.config);
        w.save.add(mine(kZelda), {{"p.sav", "V0"}});
        App app(w.drive);
        for (int i = 1; i <= 6; ++i) {
            w.save.play(mine(kZelda), "p.sav", "V" + std::to_string(i), 1000 + i);
            REQUIRE(app.backupAll().successCount == 1);
        }
        REQUIRE(w.history(kZelda).size() == row.expected);
        // O excedente fica na lixeira, nunca é apagado
        const auto inTrash = std::count_if(w.drive.files.begin(), w.drive.files.end(), [](const auto& f) { return f.trashed; });
        REQUIRE(static_cast<size_t>(inTrash) == 6U - row.expected);
        // A versão recém-enviada está entre as mantidas
        const std::string& now = w.drive.find(w.rootName(kZelda))->content;
        const auto kept = w.history(kZelda);
        REQUIRE(std::any_of(kept.begin(), kept.end(), [&](const auto* f) { return f->content == now; }));
    }
}
