#include "catch.hpp"
#include "../../src/network/drive_client.hpp"
#include "../../src/storage/zip_util.hpp"
#include "../../src/utils/log.hpp"
#include "../../src/utils/title_resolver.hpp"
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;

namespace {
    void writeBytes(const fs::path& p, const std::string& data) {
        fs::create_directories(p.parent_path());
        FILE* fp = std::fopen(p.string().c_str(), "wb");
        REQUIRE(fp != nullptr);
        if (!data.empty()) {
            REQUIRE(std::fwrite(data.data(), 1, data.size(), fp) == data.size());
        }
        std::fclose(fp);
    }

    std::string readBytes(const fs::path& p) {
        FILE* fp = std::fopen(p.string().c_str(), "rb");
        REQUIRE(fp != nullptr);
        std::fseek(fp, 0, SEEK_END);
        long sz = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        std::string out(static_cast<size_t>(sz > 0 ? sz : 0), '\0');
        if (sz > 0) {
            REQUIRE(std::fread(out.data(), 1, static_cast<size_t>(sz), fp) == static_cast<size_t>(sz));
        }
        std::fclose(fp);
        return out;
    }
} // namespace

TEST_CASE("ZipUtil - Digest em Passe Unico e Compressao Streaming Sem Pre-Leitura", "[opt][zip]") {
    fs::path root = fs::path("tests_tmp_optimizations");
    fs::remove_all(root);
    fs::create_directories(root);

    fs::path saveDir = root / "save_src";
    std::string bigPayload(140000, 'A');
    for (size_t i = 0; i < bigPayload.size(); i += 97) {
        bigPayload[i] = static_cast<char>('A' + (i % 26));
    }
    writeBytes(saveDir / "slot0.bin", bigPayload);
    writeBytes(saveDir / "nested" / "profile.dat", "PROFILE_DATA_0123456789");

    // 1. calculateDirectoryDigest deve bater bit a bit com os helpers individuais
    std::string shaSingle;
    u32 crcSingle = 0;
    uint64_t bytesSingle = 0;
    uint64_t filesSingle = 0;
    REQUIRE(Storage::ZipUtil::calculateDirectoryDigest(saveDir.string(), shaSingle, crcSingle, bytesSingle, filesSingle));

    std::string shaSep;
    u32 crcSep = 0;
    uint64_t bytesSha = 0, filesSha = 0, bytesCrc = 0;
    REQUIRE(Storage::ZipUtil::calculateDirectorySha256(saveDir.string(), shaSep, bytesSha, filesSha));
    REQUIRE(Storage::ZipUtil::calculateDirectoryCrc32(saveDir.string(), crcSep, bytesCrc));

    REQUIRE(shaSingle == shaSep);
    REQUIRE(crcSingle == crcSep);
    REQUIRE(bytesSingle == bytesSha);
    REQUIRE(bytesSingle == bytesCrc);
    REQUIRE(filesSingle == 2ULL);

    // 2. zipDirectory em passe único gera arquivo íntegro com CRC/tamanhos patcheados no LocalHeader
    fs::path zipPath = root / "single_pass.zip";
    REQUIRE(Storage::ZipUtil::zipDirectory(saveDir.string(), zipPath.string()));

    uint64_t verifiedBytes = 0, verifiedFiles = 0;
    std::string zipErr;
    REQUIRE(Storage::ZipUtil::verifyZipIntegrity(zipPath.string(), &verifiedBytes, &verifiedFiles, &zipErr));
    REQUIRE(verifiedBytes == bigPayload.size() + 23ULL);
    REQUIRE(verifiedFiles == 2ULL);

    uint64_t centralBytes = 0, centralFiles = 0;
    REQUIRE(Storage::ZipUtil::inspectZipUncompressedSize(zipPath.string(), centralBytes, centralFiles));
    REQUIRE(centralBytes == verifiedBytes);
    REQUIRE(centralFiles == 2ULL);

    fs::path restoreDir = root / "restore_dst";
    REQUIRE(Storage::ZipUtil::unzipToDirectory(zipPath.string(), restoreDir.string()));
    REQUIRE(readBytes(restoreDir / "slot0.bin") == bigPayload);
    REQUIRE(readBytes(restoreDir / "nested" / "profile.dat") == "PROFILE_DATA_0123456789");

    // 3. Cancelamento durante zipDirectory deve remover arquivo parcial
    fs::path cancelledZip = root / "cancelled.zip";
    std::atomic<bool> cancelFlag{true};
    REQUIRE_FALSE(Storage::ZipUtil::zipDirectory(saveDir.string(), cancelledZip.string(), &cancelFlag));
    REQUIRE_FALSE(fs::exists(cancelledZip));

    fs::remove_all(root);
}

TEST_CASE("TitleDbStreamParser - Chunks Fragmentados e Descarte de Campos Pesados", "[opt][titledb]") {
    const std::string hugeDesc(8192, 'X');
    const std::string payload =
        "\xEF\xBB\xBF{\n"
        "  \"_comment\": \"ignore_me\",\n"
        "  \"0\": {\n"
        "    \"bannerUrl\": \"https://example.invalid/banner.jpg\",\n"
        "    \"description\": \"" + hugeDesc + "\",\n"
        "    \"screenshots\": [\"a\", \"b\", {\"nested\": \"ignored\"}],\n"
        "    \"id\": \"0100f43008c44000\",\n"
        "    \"name\": \"Pok\\u00e9mon \\\"Z-A\\\" \\uD83C\\uDFAE\",\n"
        "    \"size\": 4294967296,\n"
        "    \"isDemo\": false,\n"
        "    \"sub\": {\"id\": \"FFFFFFFFFFFFFFFF\", \"name\": \"Must Be Ignored\"}\n"
        "  },\n"
        "  \"01007EF00011E000\": \"The Legend of Zelda: Breath of the Wild\"\n"
        "}\n";

    // Feed de 1 em 1 byte para estressar fronteiras de escapes UTF-16/surrogate e chaves
    std::unordered_map<std::string, std::string> streamed1;
    Utils::TitleDbStreamParser parser1(streamed1);
    for (size_t i = 0; i < payload.size(); ++i) {
        parser1.feed(std::string_view(payload.data() + i, 1U));
    }
    parser1.finish();

    // Feed em blocos de 7 bytes
    std::unordered_map<std::string, std::string> streamed7;
    Utils::TitleDbStreamParser parser7(streamed7);
    for (size_t i = 0; i < payload.size(); i += 7U) {
        size_t len = std::min<size_t>(7U, payload.size() - i);
        parser7.feed(std::string_view(payload.data() + i, len));
    }
    parser7.finish();

    REQUIRE(streamed1.size() == 2U);
    REQUIRE(streamed1 == streamed7);
    REQUIRE(streamed1.at("0100F43008C44000") == "Pokémon \"Z-A\" \xF0\x9F\x8E\xAE");
    REQUIRE(streamed1.at("01007EF00011E000") == "The Legend of Zelda: Breath of the Wild");
    REQUIRE(streamed1.find("FFFFFFFFFFFFFFFF") == streamed1.end());
}

TEST_CASE("DriveClient::urlEncode RFC 3986 e Sanitizacao de Logs", "[opt][network][log]") {
    REQUIRE(Network::DriveClient::urlEncode("abcXYZ012-_.~") == "abcXYZ012-_.~");
    REQUIRE(Network::DriveClient::urlEncode("name='Switch Saves' and trashed=false") ==
            "name%3D%27Switch%20Saves%27%20and%20trashed%3Dfalse");
    REQUIRE(Network::DriveClient::urlEncode("Pok\xC3\xA9mon") == "Pok%C3%A9mon");

    std::string logLine = Utils::Logger::formatTitleLogLine(
        "SYNC",
        0x0100000000000000ULL,
        "Linha1\r\nLinha2\tFim"
    );
    REQUIRE(logLine.find('\r') == std::string::npos);
    REQUIRE(logLine.find('\n') == std::string::npos);
    REQUIRE(logLine.find('\t') == std::string::npos);
}
