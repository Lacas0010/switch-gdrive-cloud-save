#include "catch.hpp"
#include "../../src/utils/log.hpp"
#include "../../src/utils/title_resolver.hpp"
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_map>

namespace fs = std::filesystem;

namespace {
    void writeJsonFile(const fs::path& p, const std::string& content) {
        fs::create_directories(p.parent_path());
        FILE* fp = std::fopen(p.string().c_str(), "wb");
        REQUIRE(fp != nullptr);
        REQUIRE(std::fwrite(content.data(), 1, content.size(), fp) == content.size());
        std::fclose(fp);
    }
} // namespace

TEST_CASE("TitleResolver - Parsing titledb, custom_titles.json e Fallback", "[stage3][titledb]") {
    fs::path root = fs::path("tests_tmp_stage3");
    fs::remove_all(root);
    fs::create_directories(root);

    std::string cachePath = (root / "titledb_cache.json").string();
    std::string customPath = (root / "custom_titles.json").string();

    // Cache inicial simulando formato plano salvo anteriormente
    writeJsonFile(
        cachePath,
        "{\n"
        "  \"01007EF00011E000\": \"The Legend of Zelda: Breath of the Wild\",\n"
        "  \"0100000000010000\": \"Super Mario Odyssey\",\n"
        "  \"0100F2C0115B6000\": \"Old External Name Should Be Overridden\"\n"
        "}\n"
    );

    // Override customizado com prioridade máxima (incluindo Pokopia e Legends Z-A)
    writeJsonFile(
        customPath,
        "{\n"
        "  \"_comment\": \"Overrides de teste\",\n"
        "  \"0100F43008C44000\": \"Pok\\u00e9mon Legends: Z-A\",\n"
        "  \"0100000000000001\": \"Pok\\u00e9mon Pokopia\",\n"
        "  \"0100F2C0115B6000\": \"The Legend of Zelda: Tears of the Kingdom\"\n"
        "}\n"
    );

    Utils::TitleResolver resolver(customPath, cachePath);

    // 1. Title ID da base externa em cache
    REQUIRE(resolver.resolveName(0x01007EF00011E000ULL) == "The Legend of Zelda: Breath of the Wild");
    REQUIRE(resolver.formatTitleForLog(0x01007EF00011E000ULL) ==
            "The Legend of Zelda: Breath of the Wild [01007EF00011E000]");

    // 2. Title ID vindo de custom_titles.json (inclusive vencendo a base externa!)
    REQUIRE(resolver.resolveName(0x0100000000000001ULL) == "Pokémon Pokopia");
    REQUIRE(resolver.formatTitleForLog(0x0100000000000001ULL) ==
            "Pokémon Pokopia [0100000000000001]");
    REQUIRE(resolver.formatTitleForLog("0100f43008c44000") ==
            "Pokémon Legends: Z-A [0100F43008C44000]");
    REQUIRE(resolver.resolveName(0x0100F2C0115B6000ULL) ==
            "The Legend of Zelda: Tears of the Kingdom");

    // 3. Title ID inexistente -> fallback limpo e seguro
    REQUIRE(resolver.resolveName(0x0100DEADBEEF0000ULL) == "Título Desconhecido");
    REQUIRE(resolver.formatTitleForLog(0x0100DEADBEEF0000ULL) ==
            "Título Desconhecido [0100DEADBEEF0000]");

    // 4. Falha simulada de rede mantém o cache local intacto silenciosamente
    bool fetchCalled = false;
    bool okAfterNetFail = resolver.refreshRemoteCacheIfStale(0, [&](std::string_view, std::string&) {
        fetchCalled = true;
        return false; // simula console offline / timeout
    });
    REQUIRE(fetchCalled);
    REQUIRE(okAfterNetFail);
    REQUIRE(resolver.resolveName(0x01007EF00011E000ULL) == "The Legend of Zelda: Breath of the Wild");

    // 5. Atualização remota bem-sucedida no formato aninhado oficial blawar/titledb
    const std::string blawarPayload =
        "{\n"
        "  \"0\": {\"id\": \"01009B90006DC000\", \"name\": \"Metroid Dread\"},\n"
        "  \"1\": {\"id\": \"0100A3D008C5C000\", \"name\": \"Mario Kart 8 Deluxe\"}\n"
        "}\n";
    bool okRefresh = resolver.refreshRemoteCacheIfStale(0, [&](std::string_view, std::string& outBody) {
        outBody = blawarPayload;
        return true;
    });
    REQUIRE(okRefresh);
    REQUIRE(resolver.formatTitleForLog(0x01009B90006DC000ULL) == "Metroid Dread [01009B90006DC000]");

    // Garante que o cache atualizado foi persistido atomicamente em disco
    Utils::TitleResolver reloaded("", cachePath, "");
    REQUIRE(reloaded.resolveName(0x0100A3D008C5C000ULL) == "Mario Kart 8 Deluxe");

    // Verifica arquivos reais do repositório (custom_titles.json + data/titledb_cache.json)
    Utils::TitleResolver repoResolver("custom_titles.json", "data/titledb_cache.json", "");
    REQUIRE(repoResolver.resolveName(0x0100000000000001ULL) == "Pokémon Pokopia");
    REQUIRE(repoResolver.resolveName(0x0100F43008C44000ULL) == "Pokémon Legends: Z-A");
    REQUIRE(repoResolver.resolveName(0x01007EF00011E000ULL) == "The Legend of Zelda: Breath of the Wild");

    // Verifica formatação padronizada do Logger (singleton)
    std::string lineKnown = Utils::Logger::formatTitleLogLine("SYNC", 0x0100F43008C44000ULL, "Skip SHA-256");
    REQUIRE(lineKnown == "[SYNC] Pokémon Legends: Z-A [0100F43008C44000] - Skip SHA-256");
    std::string lineUnknown = Utils::Logger::formatTitleLogLine("SYNC", 0x0100CAFEBABE0000ULL, "Backup concluído");
    REQUIRE(lineUnknown == "[SYNC] Título Desconhecido [0100CAFEBABE0000] - Backup concluído");

    fs::remove_all(root);
}
