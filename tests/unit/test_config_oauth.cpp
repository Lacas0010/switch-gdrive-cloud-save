#include "app_fixture.hpp"
#include "catch.hpp"
#include "network/oauth_manager.hpp"
#include "utils/atomic_file.hpp"

using namespace TestFs;
namespace Json = Utils::Json;

namespace {
    std::string configPath() { return Utils::AppPaths::file("config.json"); }

    std::string raw(const std::string& json, const std::string& key) { return std::string(Json::member(json, key)); }

    template <typename Fn>
    bool eventually(Fn&& done) {
        for (int i = 0; i < 5000; ++i) {
            if (done()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
} // namespace

// ---------------------------------------------------------------------- Configuração

TEST_CASE("Config - o app preserva opcoes do usuario e campos desconhecidos", "[config]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    writeFile(configPath(),
              "{\"client_id\": \"cid\", \"client_secret\": \"a\\\"b\\\\c\", \"refresh_token\": \"ref\",\n"
              " \"dry_run\": true, \"force_upload\": false, \"max_snapshots\": 7, \"max_size_drop_percent\": 12.5,\n"
              " \"folder_name\": \"Saves \\\"do\\\" Jo\\u00e3o\\\\'s\", \"minha_nota\": {\"x\": [1, \"}\"]}}");
    save.add(mine(kZelda), {{"p.sav", "1"}});
    {
        App app(drive);
        REQUIRE(app.client.isDryRunEnabled());
        REQUIRE(app.client.getMaxSnapshots() == 7);
        REQUIRE(app.client.getMaxSizeDropRatio() > 0.12);
        REQUIRE(app.client.getMaxSizeDropRatio() < 0.13);
        REQUIRE(app.client.getClientSecret() == "a\"b\\c");
        REQUIRE(app.backupAll().successCount == 1); // Grava folder_id e access_token
    }
    const std::string out = readFile(configPath());
    REQUIRE(raw(out, "dry_run") == "true");
    REQUIRE(raw(out, "force_upload") == "false");
    REQUIRE(raw(out, "max_snapshots") == "7");
    REQUIRE(raw(out, "max_size_drop_percent") == "12.5");
    REQUIRE(raw(out, "minha_nota") == "{\"x\": [1, \"}\"]}");
    REQUIRE(Json::memberText(out, "client_secret") == "a\"b\\c");
    REQUIRE(Json::memberText(out, "access_token") == "token-1");
    REQUIRE_FALSE(fs::exists(configPath() + ".tmp"));
    REQUIRE_FALSE(fs::exists(configPath() + ".bak"));

    // A pasta com aspas e barra é criada uma vez e reencontrada pelo nome
    const std::string folder = "Saves \"do\" Jo\xC3\xA3o\\'s";
    REQUIRE(drive.countNamed(folder) == 1U);
    writeConfig(", \"folder_name\": " + Json::quote(folder));
    std::string again = readFile(configPath());
    again.erase(again.find("\"folder_name\": \"Switch Saves\", "), std::string("\"folder_name\": \"Switch Saves\", ").size());
    writeFile(configPath(), again);
    App second(drive);
    REQUIRE(second.backupAll().failCount == 0);
    REQUIRE(drive.countNamed(folder) == 1U);
}

TEST_CASE("Config - arquivo ilegivel nunca e sobrescrito", "[config]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    save.add(mine(kZelda), {{"p.sav", "1"}});
    const std::string broken = "{\"client_id\": \"cid\", \"refresh_token\": \"MEU_TOKEN_VALIOSO\",, }";
    writeFile(configPath(), broken);
    App app(drive);
    REQUIRE_FALSE(app.client.isConfigured());
    const auto s = app.backupAll();
    REQUIRE(s.failCount == 1);
    REQUIRE(s.headline.find("config.json") != std::string::npos);
    app.client.saveConfig();
    app.client.setCredentials("x", "y");
    REQUIRE(readFile(configPath()) == broken);
}

TEST_CASE("Config - queda de energia durante a gravacao nao perde credenciais", "[config]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    writeConfig();
    const std::string good = readFile(configPath());

    // Parou entre os dois renames: só existem a cópia antiga e o temporário
    fs::rename(configPath(), configPath() + ".bak");
    writeFile(configPath() + ".tmp", "{\"client_id\": ");
    App app(drive);
    REQUIRE(app.client.isConfigured());
    REQUIRE(readFile(configPath()) == good);

    // Sem conseguir gravar o temporário (cartão cheio), o original permanece
    std::error_code ec;
    fs::remove_all(configPath() + ".tmp", ec);
    fs::create_directories(configPath() + ".tmp");
    REQUIRE_FALSE(app.client.saveConfig());
    REQUIRE(readFile(configPath()) == good);
}

TEST_CASE("Config - primeiro uso cria um modelo valido", "[config]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    App app(drive);
    const std::string out = readFile(configPath());
    std::vector<std::pair<std::string, std::string>> fields;
    REQUIRE(Json::members(out, fields));
    REQUIRE(Json::memberText(out, "folder_name") == "Switch Saves");
    REQUIRE(Json::member(out, "client_id") == "\"\"");
}

TEST_CASE("Envio forcado - bloqueio por queda de tamanho so passa com pedido explicito", "[engine][force]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    writeConfig();
    save.add(mine(kZelda), {{"p.sav", std::string(50000, 'a')}});
    App app(drive);
    REQUIRE(app.backupAll().successCount == 1);
    save.play(mine(kZelda), "p.sav", "reiniciado", 2000);
    const auto blocked = app.backupAll();
    REQUIRE(blocked.failCount == 1);
    REQUIRE(blocked.sizeDropBlocked.size() == 1U);
    REQUIRE(blocked.sizeDropBlocked[0].titleId == kZelda);
    const size_t sent = drive.uploadedBytes;
    REQUIRE(app.backupAll().failCount == 1);
    REQUIRE(drive.uploadedBytes == sent);
    const auto forced = app.backup(blocked.sizeDropBlocked[0], true);
    REQUIRE(forced.successCount == 1);
    REQUIRE(forced.sizeDropBlocked.empty());
    REQUIRE(drive.uploadedBytes > sent);
}

// ---------------------------------------------------------------------- Login Google

namespace {
    struct Login {
        FakeSaveFs save{"tests_tmp_engine"};
        FakeDrive drive;
        std::unique_ptr<App> app;
        std::unique_ptr<Network::OAuthManager> oauth;
        Login() {
            writeConfig(", \"nota\": 1");
            app = std::make_unique<App>(drive);
            oauth = std::make_unique<Network::OAuthManager>(app->client);
        }
        ~Login() { drive.hold = false; }
        Network::OAuthState state() {
            oauth->poll();
            return oauth->getStatus().state;
        }
    };
    using State = Network::OAuthState;
} // namespace

TEST_CASE("OAuth - pareamento completo em segundo plano", "[oauth]") {
    Login l;
    l.drive.hold = true; // Servidor mudo: iniciar não pode bloquear quem desenha a tela
    const auto t0 = std::chrono::steady_clock::now();
    l.oauth->startDeviceAuth();
    REQUIRE(l.state() == State::REQUESTING_CODE);
    REQUIRE(std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(200));

    bool codeShown = false;
    int dropped = 0;
    l.drive.onRequest = [&](const Network::HttpRequest& r) {
        if (r.body.find("device_code=dev") != std::string::npos) codeShown = l.oauth->getStatus().userCode == "ABCD-WXYZ";
    };
    l.drive.fault = [&](const Network::HttpRequest& r) {
        return r.body.find("device_code=dev") != std::string::npos && dropped++ == 0 ? -1 : 0; // Wi-Fi oscila uma vez
    };
    l.drive.hold = false;
    REQUIRE(eventually([&]() { return l.state() == State::AUTHORIZED; }));
    REQUIRE(codeShown);
    const std::string cfg = readFile(configPath());
    REQUIRE(Json::memberText(cfg, "refresh_token") == "novo-refresh");
    REQUIRE(raw(cfg, "nota") == "1");
}

TEST_CASE("OAuth - cancelar e imediato e o resultado atrasado e ignorado", "[oauth]") {
    Login l;
    l.drive.devicePending = 0;
    l.drive.hold = true;
    l.oauth->startDeviceAuth();
    l.oauth->cancelAuth();
    REQUIRE(l.state() == State::UNAUTHENTICATED);
    l.drive.hold = false;
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    REQUIRE(l.state() == State::UNAUTHENTICATED);
    REQUIRE(Json::memberText(readFile(configPath()), "refresh_token") == "ref");

    // Gerar novo código no meio de um pedido recomeça sozinho
    l.oauth->startDeviceAuth();
    l.oauth->startDeviceAuth();
    REQUIRE(eventually([&]() { return l.state() == State::AUTHORIZED; }));
}

TEST_CASE("OAuth - recusa do usuario e erros viram mensagem", "[oauth]") {
    Login l;
    l.drive.deviceError = "access_denied";
    l.oauth->startDeviceAuth();
    REQUIRE(eventually([&]() { return l.state() == State::FAILED; }));
    REQUIRE(l.oauth->getStatus().errorMessage.find("negado") != std::string::npos);

    l.drive.fault = [](const Network::HttpRequest&) { return -1; };
    l.oauth->startDeviceAuth();
    REQUIRE(eventually([&]() { return l.state() == State::FAILED && l.oauth->getStatus().errorMessage.find("rede") != std::string::npos; }));
}

// ---------------------------------------------------------------------- Andamento e cancelamento

TEST_CASE("Motor - progresso do download avanca, com ou sem tamanho informado", "[engine][progress]") {
    for (bool hide : {false, true}) {
        FakeSaveFs save("tests_tmp_engine");
        FakeDrive drive;
        writeConfig();
        cloudSave(drive, Network::DriveClient::rootFileName(kZelda, Storage::formatUid(activeUid())), drive.folder("Switch Saves"), {{"p", "x"}});
        App app(drive);
        float seen = -1.0f;
        drive.hideLength = hide;
        drive.midDownload = [&]() { seen = app.engine.getProgress(); };
        REQUIRE(app.restoreAll().successCount == 1);
        REQUIRE(seen > 0.3f);
        REQUIRE(seen < 0.4f);
        REQUIRE(app.engine.getProgress() == 1.0f);
    }
}

TEST_CASE("Motor - cancelar nao conta como falha nem deixa restos", "[engine][cancel]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    writeConfig();
    save.add(mine(kMario), {{"p.sav", "M"}});
    App app(drive);
    // Durante o download
    cloudSave(drive, Network::DriveClient::rootFileName(kZelda, Storage::formatUid(activeUid())), drive.folder("Switch Saves"), {{"p", "x"}});
    drive.midDownload = [&]() { app.engine.requestCancel(); };
    auto s = app.restoreAll();
    REQUIRE(s.cancelled);
    REQUIRE_FALSE(s.success);
    REQUIRE(s.failCount == 0);
    REQUIRE(s.successCount == 0);
    REQUIRE(app.state.getEngineState() == Core::EngineState::CANCELLED);
    REQUIRE(fs::is_empty(Utils::AppPaths::temp()));
    REQUIRE_FALSE(save.exists(mine(kZelda)));

    // Durante o envio
    drive.onRequest = [&](const Network::HttpRequest& r) { if (r.url.find("/upload/") != std::string::npos) app.engine.requestCancel(); };
    s = app.backupAll();
    REQUIRE(s.cancelled);
    REQUIRE(s.failCount == 0);
    REQUIRE(fs::is_empty(Utils::AppPaths::temp()));
    drive.onRequest = nullptr;
    REQUIRE(app.backupAll().successCount == 1);
}

TEST_CASE("Motor - quem ve o fim da operacao ja encontra o resultado completo", "[engine][threads]") {
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    writeConfig();
    App app(drive);
    // Disputa o lock do resumo para alargar a janela entre "terminou" e "resultado pronto"
    std::atomic<bool> stop{false};
    std::vector<std::thread> readers;
    for (int t = 0; t < 2; ++t) {
        readers.emplace_back([&]() { while (!stop.load()) (void)app.engine.getSummary(); });
    }
    int wrong = 0;
    for (int i = 0; i < 300; ++i) {
        if (!app.engine.startTestConnection()) ++wrong;
        while (app.engine.isRunning()) {}
        const auto s = app.engine.getSummary();
        if (!s.finished || !s.success || s.successCount != 1 || app.state.getEngineState() != Core::EngineState::COMPLETED_SUCCESS) ++wrong;
    }
    stop = true;
    for (auto& t : readers) t.join();
    REQUIRE(wrong == 0);
}
