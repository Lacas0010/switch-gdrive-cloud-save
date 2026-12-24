#include "catch.hpp"
#include "network/updater.hpp"
#include "storage/sha256.hpp"
#include "ui/font_renderer.hpp"
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_U(p) _mkdir(p)
#else
#include <unistd.h>
#define MKDIR_U(p) mkdir(p, 0777)
#endif

namespace {

    void writeBytesToFile(const std::string& path, const std::vector<unsigned char>& data) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        REQUIRE(out.is_open());
        if (!data.empty()) {
            out.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        }
        out.close();
    }

    std::string readBytesAsString(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        if (!in.is_open()) return "";
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    std::vector<unsigned char> buildFakeNro(uint64_t totalFileSize, uint32_t headerNroSize, const char* magic) {
        std::vector<unsigned char> buf(static_cast<size_t>(totalFileSize), 0xAA);
        if (totalFileSize >= 0x20U) {
            std::memcpy(&buf[0x10], magic, 4);
            buf[0x18] = static_cast<unsigned char>(headerNroSize & 0xFFU);
            buf[0x19] = static_cast<unsigned char>((headerNroSize >> 8) & 0xFFU);
            buf[0x1A] = static_cast<unsigned char>((headerNroSize >> 16) & 0xFFU);
            buf[0x1B] = static_cast<unsigned char>((headerNroSize >> 24) & 0xFFU);
        }
        return buf;
    }

} // namespace

TEST_CASE("Updater - Resolucao de Caminho Executavel (argv[0])", "[updater][path]") {
    REQUIRE(Network::Updater::resolveExecutablePath(nullptr) == "sdmc:/switch/gdrive-sync/gdrive-sync.nro");
    REQUIRE(Network::Updater::resolveExecutablePath("") == "sdmc:/switch/gdrive-sync/gdrive-sync.nro");
    REQUIRE(Network::Updater::resolveExecutablePath("hbmenu") == "sdmc:/switch/gdrive-sync/gdrive-sync.nro");
    REQUIRE(Network::Updater::resolveExecutablePath(".nro") == "sdmc:/switch/gdrive-sync/gdrive-sync.nro");

    REQUIRE(Network::Updater::resolveExecutablePath("/switch/tools/custom.nro") == "sdmc:/switch/tools/custom.nro");
    REQUIRE(Network::Updater::resolveExecutablePath("sdmc:/switch/custom/app.NRO") == "sdmc:/switch/custom/app.NRO");
    REQUIRE(Network::Updater::resolveExecutablePath("\"sdmc:/switch/app.nro\"") == "sdmc:/switch/app.nro");
}

TEST_CASE("Updater - Parsing SemVer e Regra Anti-Downgrade", "[updater][semver]") {
    auto v1 = Network::Updater::parseSemVer("v0.2.0");
    REQUIRE(v1.valid);
    REQUIRE(v1.major == 0);
    REQUIRE(v1.minor == 2);
    REQUIRE(v1.patch == 0);

    auto v2 = Network::Updater::parseSemVer("V1.10.3-rc.1+build42");
    REQUIRE(v2.valid);
    REQUIRE(v2.major == 1);
    REQUIRE(v2.minor == 10);
    REQUIRE(v2.patch == 3);

    REQUIRE_FALSE(Network::Updater::parseSemVer("").valid);
    REQUIRE_FALSE(Network::Updater::parseSemVer("1").valid);
    REQUIRE_FALSE(Network::Updater::parseSemVer("1.2.3.4").valid);
    REQUIRE_FALSE(Network::Updater::parseSemVer("v0.a.1").valid);

    // 0.10.0 > 0.2.0 numericamente (nao lexicograficamente)
    REQUIRE(Network::Updater::isNewerVersion("0.2.0", "v0.10.0"));
    REQUIRE(Network::Updater::isNewerVersion("v0.2.0", "0.2.1"));
    REQUIRE(Network::Updater::isNewerVersion("0.2.0", "1.0.0"));

    // Igualdade e anti-downgrade
    REQUIRE_FALSE(Network::Updater::isNewerVersion("0.2.0", "v0.2.0"));
    REQUIRE_FALSE(Network::Updater::isNewerVersion("0.3.0", "v0.2.9"));
    REQUIRE_FALSE(Network::Updater::isNewerVersion("1.0.0", "0.99.99"));
    REQUIRE_FALSE(Network::Updater::isNewerVersion("0.2.0", "invalid"));
}

TEST_CASE("Updater - Parser JSON de Releases do GitHub", "[updater][json]") {
    SECTION("Pretty-printed JSON com multiplos assets priorizando gdrive-sync.nro") {
        const std::string json = R"({
  "url": "https://api.github.com/repos/Lacas0010/switch-gdrive-cloud-save/releases/123",
  "html_url": "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/tag/v0.3.0",
  "tag_name": "v0.3.0",
  "draft": false,
  "prerelease": false,
  "author": {
    "login": "Lacas0010",
    "name": "Should Not Shadow"
  },
  "assets": [
    {
      "name": "gdrive-sync-v0.3.0.zip",
      "size": 650000,
      "browser_download_url": "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/download/v0.3.0/gdrive-sync-v0.3.0.zip"
    },
    {
      "name": "other-tool.nro",
      "size": 120000,
      "browser_download_url": "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/download/v0.3.0/other-tool.nro"
    },
    {
      "name": "gdrive-sync.nro",
      "size": 1054000,
      "browser_download_url": "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/download/v0.3.0/gdrive-sync.nro"
    },
    {
      "name": "gdrive-sync.nro.sha256",
      "size": 84,
      "browser_download_url": "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/download/v0.3.0/gdrive-sync.nro.sha256"
    }
  ],
  "body": "Atualiza\u00e7\u00e3o com Auto-Updater!\r\n- Suporte completo \"NRO0\""
})";

        auto rel = Network::Updater::parseGitHubReleaseJson(json);
        REQUIRE(rel.valid);
        REQUIRE(rel.tagName == "v0.3.0");
        REQUIRE(rel.assetName == "gdrive-sync.nro");
        REQUIRE(rel.assetSize == 1054000ULL);
        REQUIRE(rel.downloadUrl == "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/download/v0.3.0/gdrive-sync.nro");
        REQUIRE(rel.checksumAssetName == "gdrive-sync.nro.sha256");
        REQUIRE(rel.checksumDownloadUrl == "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases/download/v0.3.0/gdrive-sync.nro.sha256");
        REQUIRE(rel.checksumAssetSize == 84ULL);
        REQUIRE(rel.releaseNotes.find("Atualização com Auto-Updater!") != std::string::npos);
        REQUIRE(rel.releaseNotes.find("\"NRO0\"") != std::string::npos);
    }

    SECTION("JSON minificado e fallback para primeiro .nro quando nome difere") {
        const std::string minJson =
            "{\"tag_name\":\"v0.2.5\",\"draft\":false,\"prerelease\":false,"
            "\"assets\":[{\"name\":\"app-custom.nro\",\"size\":98304,"
            "\"browser_download_url\":\"https://example.com/app-custom.nro\"}],\"body\":\"Hotfix\"}";
        auto rel = Network::Updater::parseGitHubReleaseJson(minJson);
        REQUIRE(rel.valid);
        REQUIRE(rel.tagName == "v0.2.5");
        REQUIRE(rel.assetName == "app-custom.nro");
        REQUIRE(rel.assetSize == 98304ULL);
    }

    SECTION("Ignora draft == true e prerelease == true") {
        const std::string draftJson =
            "{\"tag_name\":\"v0.9.0\",\"draft\":true,\"prerelease\":false,"
            "\"assets\":[{\"name\":\"gdrive-sync.nro\",\"size\":100000,\"browser_download_url\":\"https://example.com/a.nro\"}]}";
        auto draftRel = Network::Updater::parseGitHubReleaseJson(draftJson);
        REQUIRE(draftRel.draft);
        REQUIRE_FALSE(draftRel.valid);

        const std::string preJson =
            "{\"tag_name\":\"v0.9.0-beta\",\"draft\":false,\"prerelease\":true,"
            "\"assets\":[{\"name\":\"gdrive-sync.nro\",\"size\":100000,\"browser_download_url\":\"https://example.com/b.nro\"}]}";
        auto preRel = Network::Updater::parseGitHubReleaseJson(preJson);
        REQUIRE(preRel.prerelease);
        REQUIRE_FALSE(preRel.valid);
    }
}

TEST_CASE("Updater - Validacao Estrita de Binario NRO0", "[updater][nro]") {
    std::string dir = "tests_tmp_updater";
    MKDIR_U(dir.c_str());

    SECTION("NRO valido com secao ASET anexada apos nro_size") {
        std::string path = dir + "/valid_aset.nro";
        // Arquivo total 128 KB, nro_size = 96 KB (restante = secao ASET)
        auto bytes = buildFakeNro(131072ULL, 98304U, "NRO0");
        writeBytesToFile(path, bytes);

        std::string err;
        REQUIRE(Network::Updater::validateNroFile(path, 131072ULL, err));
        REQUIRE(err.empty());
        std::remove(path.c_str());
    }

    SECTION("Rejeita magic invalido e HTML de erro 404") {
        std::string badMagic = dir + "/bad_magic.nro";
        writeBytesToFile(badMagic, buildFakeNro(70000ULL, 65536U, "BAD!"));
        std::string err;
        REQUIRE_FALSE(Network::Updater::validateNroFile(badMagic, 0, err));
        std::remove(badMagic.c_str());

        std::string html404 = dir + "/404.nro";
        std::string body = "<!DOCTYPE html><html><body>404 Not Found</body></html>";
        std::vector<unsigned char> htmlVec(body.begin(), body.end());
        writeBytesToFile(html404, htmlVec);
        REQUIRE_FALSE(Network::Updater::validateNroFile(html404, 0, err));
        std::remove(html404.c_str());
    }

    SECTION("Rejeita tamanho < 64 KB, divergencia de expectedSize e nro_size truncado") {
        std::string tiny = dir + "/tiny.nro";
        writeBytesToFile(tiny, buildFakeNro(32768ULL, 32768U, "NRO0"));
        std::string err;
        REQUIRE_FALSE(Network::Updater::validateNroFile(tiny, 0, err));
        std::remove(tiny.c_str());

        std::string mismatch = dir + "/mismatch.nro";
        writeBytesToFile(mismatch, buildFakeNro(80000ULL, 65536U, "NRO0"));
        REQUIRE_FALSE(Network::Updater::validateNroFile(mismatch, 90000ULL, err));
        std::remove(mismatch.c_str());

        std::string truncatedNroSize = dir + "/trunc.nro";
        writeBytesToFile(truncatedNroSize, buildFakeNro(80000ULL, 120000U, "NRO0"));
        REQUIRE_FALSE(Network::Updater::validateNroFile(truncatedNroSize, 80000ULL, err));
        std::remove(truncatedNroSize.c_str());
    }
}

TEST_CASE("Updater - Validacao Criptografica SHA-256 Fail-Closed", "[updater][sha256]") {
    std::string dir = "tests_tmp_updater";
    MKDIR_U(dir.c_str());

    std::string path = dir + "/signed_app.nro";
    auto bytes = buildFakeNro(131072ULL, 98304U, "NRO0");
    writeBytesToFile(path, bytes);

    std::string expectedHash = Storage::Sha256::hashBytesHex(bytes.data(), bytes.size());
    std::string err;

    SECTION("NRO0 valido e arquivo .sha256 padrao/uppercase/binario passam") {
        std::string upperHash = expectedHash;
        for (char& c : upperHash) {
            if (c >= 'a' && c <= 'f') c = static_cast<char>(c - 'a' + 'A');
        }

        REQUIRE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, expectedHash + "  gdrive-sync.nro\n", "gdrive-sync.nro", err));
        REQUIRE(err.empty());

        REQUIRE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, upperHash + " *gdrive-sync.nro\r\n", "gdrive-sync.nro", err));
        REQUIRE(err.empty());
    }

    SECTION("Binario adulterado em 1 byte eh rejeitado mesmo com NRO0 valido") {
        auto tampered = bytes;
        tampered[bytes.size() / 2U] ^= 0x01U;
        std::string tamperedPath = dir + "/tampered_app.nro";
        writeBytesToFile(tamperedPath, tampered);

        REQUIRE_FALSE(Network::Updater::validateNroFileWithChecksum(
            tamperedPath, 131072ULL, expectedHash + "  gdrive-sync.nro\n", "gdrive-sync.nro", err));
        REQUIRE(err.find("SHA-256") != std::string::npos);
        std::remove(tamperedPath.c_str());
    }

    SECTION("Checksum ausente, corrompido, HTML 404, nome divergente ou > 4 KB sao rejeitados (fail-closed)") {
        REQUIRE_FALSE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, "", "gdrive-sync.nro", err));
        REQUIRE_FALSE(err.empty());

        REQUIRE_FALSE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, "not_a_valid_sha256  gdrive-sync.nro\n", "gdrive-sync.nro", err));

        REQUIRE_FALSE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, "<html>404 Not Found</html>", "gdrive-sync.nro", err));

        REQUIRE_FALSE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, expectedHash + "  other-binary.nro\n", "gdrive-sync.nro", err));

        std::string oversized(Network::Updater::kMaxChecksumFileBytes + 32U, 'a');
        REQUIRE_FALSE(Network::Updater::validateNroFileWithChecksum(
            path, 131072ULL, oversized, "gdrive-sync.nro", err));
    }

    std::remove(path.c_str());
}

TEST_CASE("Updater - Substituicao Atomica, Rollback e Limpeza", "[updater][atomic]") {
    std::string dir = "tests_tmp_updater";
    MKDIR_U(dir.c_str());

    std::string target = dir + "/app.nro";
    std::string tmp = target + ".tmp";
    std::string bak = target + ".bak";

    std::remove(target.c_str());
    std::remove(tmp.c_str());
    std::remove(bak.c_str());

    SECTION("Troca atomica bem-sucedida remove .bak e preserva conteudo novo") {
        writeBytesToFile(target, {'O', 'L', 'D'});
        writeBytesToFile(tmp, {'N', 'E', 'W'});

        std::string err;
        REQUIRE(Network::Updater::atomicReplaceFile(target, tmp, err));
        REQUIRE(readBytesAsString(target) == "NEW");
        REQUIRE(readBytesAsString(bak).empty());
        REQUIRE(readBytesAsString(tmp).empty());
        std::remove(target.c_str());
    }

    SECTION("Falha no segundo passo aciona rollback imediato de .bak para target") {
        writeBytesToFile(target, {'O', 'R', 'I', 'G'});
        // tmp propositalmente inexistente faz o segundo rename falhar
        std::string err;
        REQUIRE_FALSE(Network::Updater::atomicReplaceFile(target, tmp, err));
        REQUIRE_FALSE(err.empty());
        REQUIRE(readBytesAsString(target) == "ORIG");
        REQUIRE(readBytesAsString(bak).empty());
        std::remove(target.c_str());
    }

    SECTION("Executavel aberto pelo proprio app (romfs) e solto antes da troca e reaberto depois") {
        writeBytesToFile(target, {'O', 'L', 'D'});
        writeBytesToFile(tmp, {'N', 'E', 'W'});
        FILE* held = std::fopen(target.c_str(), "rb"); // Como o romfs faz com o .nro
        REQUIRE(held != nullptr);
        std::string seenOnReopen;
        auto release = [&]() {
            std::fclose(held);
            held = nullptr;
        };
        auto reopen = [&]() { seenOnReopen = readBytesAsString(target); };
        std::string err;
#if defined(_WIN32)
        // O Windows tem a mesma regra do console: sem soltar o arquivo, a troca falha e nada muda
        REQUIRE_FALSE(Network::Updater::atomicReplaceFile(target, tmp, err));
        REQUIRE(readBytesAsString(target) == "OLD");
        REQUIRE(readBytesAsString(tmp) == "NEW");
#endif
        REQUIRE(Network::Updater::replaceRunningExecutable(target, tmp, release, reopen, err));
        REQUIRE(held == nullptr);
        REQUIRE(seenOnReopen == "NEW");

        // Falhou: reabre também, com a versão antiga no lugar
        seenOnReopen.clear();
        REQUIRE_FALSE(Network::Updater::replaceRunningExecutable(target, tmp, []() {}, reopen, err));
        REQUIRE(seenOnReopen == "NEW");
        std::remove(target.c_str());
    }

    SECTION("cleanupOrphanArtifacts remove .tmp e .bak antigos sem afetar o .nro") {
        writeBytesToFile(target, {'A', 'P', 'P'});
        writeBytesToFile(tmp, {'T', 'M', 'P'});
        writeBytesToFile(bak, {'B', 'A', 'K'});

        Network::Updater::cleanupOrphanArtifacts(target);
        REQUIRE(readBytesAsString(target) == "APP");
        REQUIRE(readBytesAsString(tmp).empty());
        REQUIRE(readBytesAsString(bak).empty());
        std::remove(target.c_str());
    }
}

TEST_CASE("Updater - Sanitizacao de Markdown em Release Notes", "[updater][markdown]") {
    SECTION("String vazia ou apenas espacos retorna vazio") {
        REQUIRE(Network::Updater::formatReleaseNotes("").empty());
        REQUIRE(Network::Updater::formatReleaseNotes("   \r\n\t \n  ").empty());
    }

    SECTION("Remove headings, bold, code, links, horizontal rules e normaliza bullets") {
        std::string md =
            "## [0.2.2] - 2026-12-01\r\n"
            "\r\n"
            "### Added\r\n"
            "- **Auto-Updater Nativo (`Network::Updater`):** Confira em [Release](https://example.com/rel).\r\n"
            "* Suporte a *ênfase em português* e _detalhes técnicos_ sem corromper `my_snake_case_id`.\r\n"
            "\r\n"
            "---\r\n"
            "\r\n"
            "### Changed\r\n"
            "+ Correção de __rollback transacional__ e acentuação: é, ã, ç, ô.";

        std::string clean = Network::Updater::formatReleaseNotes(md);
        REQUIRE(clean.find("###") == std::string::npos);
        REQUIRE(clean.find("## ") == std::string::npos);
        REQUIRE(clean.find("**") == std::string::npos);
        REQUIRE(clean.find("__") == std::string::npos);
        REQUIRE(clean.find('`') == std::string::npos);
        REQUIRE(clean.find("https://example.com/rel") == std::string::npos);
        REQUIRE(clean.find("---") == std::string::npos);

        REQUIRE(clean.find("[0.2.2] - 2026-12-01") != std::string::npos);
        REQUIRE(clean.find("Added") != std::string::npos);
        REQUIRE(clean.find("\xE2\x80\xA2 Auto-Updater Nativo (Network::Updater): Confira em Release.") != std::string::npos);
        REQUIRE(clean.find("my_snake_case_id") != std::string::npos);
        REQUIRE(clean.find("ê") != std::string::npos);
        REQUIRE(clean.find("ação") != std::string::npos || clean.find("Correção") != std::string::npos);
        REQUIRE(clean.find("\n\n\n") == std::string::npos);
    }
}

TEST_CASE("FontRenderer - Word-Wrap Medido em Pixels e Quebra UTF-8", "[ui][wrap]") {
    auto monoMeasure = [](std::string_view sv) -> int {
        // Conta codepoints UTF-8 * 10 px por caractere
        int count = 0;
        const char* p = sv.data();
        const char* end = p + sv.size();
        while (p < end) {
            UI::FontRenderer::decodeUtf8(p, end);
            ++count;
        }
        return count * 10;
    };

    SECTION("Quebra palavras respeitando largura maxima e preserva linhas vazias") {
        std::string text = "Atualização rápida\n\nCorreções de estabilidade para Nintendo Switch.";
        auto lines = UI::FontRenderer::wrapText(text, 160, monoMeasure);
        // "Atualização" (110) + " " + "rápida" (60) = 180 > 160 -> quebra antes de "rápida"
        REQUIRE(lines.size() >= 5);
        REQUIRE(lines[0] == "Atualização");
        REQUIRE(lines[1] == "rápida");
        REQUIRE(lines[2].empty());
        for (const auto& l : lines) {
            REQUIRE(monoMeasure(l) <= 160);
        }
    }

    SECTION("Quebra tokens/URLs sem espaco por codepoint UTF-8 sem cortar bytes") {
        std::string longToken = "https://github.com/Lacas0010/switch-gdrive-cloud-save/releases";
        auto lines = UI::FontRenderer::wrapText(longToken, 120, monoMeasure);
        REQUIRE(lines.size() == 6);
        std::string rejoined;
        for (const auto& l : lines) {
            REQUIRE(monoMeasure(l) <= 120);
            rejoined += l;
        }
        REQUIRE(rejoined == longToken);

        // Token multi-byte UTF-8 sem espaços
        std::string utf8Token = "ação_coração_sincronização";
        auto uLines = UI::FontRenderer::wrapText(utf8Token, 80, monoMeasure);
        REQUIRE(uLines.size() >= 3);
        std::string rejoinedUtf8;
        for (const auto& l : uLines) {
            REQUIRE(monoMeasure(l) <= 80);
            rejoinedUtf8 += l;
        }
        REQUIRE(rejoinedUtf8 == utf8Token);
    }
}
