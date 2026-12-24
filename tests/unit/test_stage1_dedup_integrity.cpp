#include "catch.hpp"
#include "../../src/core/sync_intelligence.hpp"
#include "../../src/network/drive_client.hpp"
#include "../../src/storage/sha256.hpp"
#include "../../src/storage/sync_manifest.hpp"
#include "../../src/storage/zip_util.hpp"
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
    void writeTestFile(const fs::path& p, const std::string& content) {
        fs::create_directories(p.parent_path());
        FILE* fp = std::fopen(p.string().c_str(), "wb");
        REQUIRE(fp != nullptr);
        if (!content.empty()) {
            REQUIRE(std::fwrite(content.data(), 1, content.size(), fp) == content.size());
        }
        std::fclose(fp);
    }
} // namespace

TEST_CASE("Sha256 - Vetores FIPS 180-4 e Validacao Hex", "[stage1][sha256]") {
    REQUIRE(Storage::Sha256::hashBytesHex("", 0) ==
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    REQUIRE(Storage::Sha256::hashBytesHex("abc", 3) ==
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    const char* multi = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    REQUIRE(Storage::Sha256::hashBytesHex(multi, std::char_traits<char>::length(multi)) ==
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    REQUIRE(Storage::Sha256::isValidSha256Hex(
        "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"));
    REQUIRE_FALSE(Storage::Sha256::isValidSha256Hex("short"));
    REQUIRE_FALSE(Storage::Sha256::isValidSha256Hex(
        "zz7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    REQUIRE(Storage::Sha256::normalizeHexLower("AABBCC00") == "aabbcc00");
}

TEST_CASE("ZipUtil - SHA-256 Deterministico e Integridade PKZIP", "[stage1][zip]") {
    fs::path root = fs::path("tests_tmp_stage1_zip");
    fs::remove_all(root);
    fs::create_directories(root);

    fs::path dirA = root / "save_a";
    fs::path dirB = root / "save_b";
    std::string payload(8192, 'Z');
    writeTestFile(dirA / "slot1.dat", payload);
    writeTestFile(dirA / "sub" / "meta.bin", "HEADER_V1");

    writeTestFile(dirB / "sub" / "meta.bin", "HEADER_V1");
    writeTestFile(dirB / "slot1.dat", payload);

    std::string shaA, shaB;
    uint64_t bytesA = 0, filesA = 0;
    uint64_t bytesB = 0, filesB = 0;
    REQUIRE(Storage::ZipUtil::calculateDirectorySha256(dirA.string(), shaA, bytesA, filesA));
    REQUIRE(Storage::ZipUtil::calculateDirectorySha256(dirB.string(), shaB, bytesB, filesB));
    REQUIRE(shaA == shaB);
    REQUIRE(bytesA == 8192ULL + 9ULL);
    REQUIRE(filesA == 2ULL);

    // Modificação de 1 byte deve alterar o SHA-256
    std::string payloadMod = payload;
    payloadMod[4096] = 'X';
    writeTestFile(dirB / "slot1.dat", payloadMod);
    std::string shaMod;
    uint64_t bytesMod = 0, filesMod = 0;
    REQUIRE(Storage::ZipUtil::calculateDirectorySha256(dirB.string(), shaMod, bytesMod, filesMod));
    REQUIRE(shaMod != shaA);

    // Diretório vazio deve retornar false e 0 bytes
    fs::path emptyDir = root / "empty";
    fs::create_directories(emptyDir);
    std::string shaEmpty;
    uint64_t bytesEmpty = 99, filesEmpty = 99;
    REQUIRE_FALSE(Storage::ZipUtil::calculateDirectorySha256(emptyDir.string(), shaEmpty, bytesEmpty, filesEmpty));
    REQUIRE(bytesEmpty == 0);
    REQUIRE(filesEmpty == 0);

    // ZIP válido passa verifyZipIntegrity
    fs::path goodZip = root / "good.zip";
    REQUIRE(Storage::ZipUtil::zipDirectory(dirA.string(), goodZip.string()));
    uint64_t uncomp = 0, fcount = 0;
    std::string err;
    REQUIRE(Storage::ZipUtil::verifyZipIntegrity(goodZip.string(), &uncomp, &fcount, &err));
    REQUIRE(uncomp == 8192ULL + 9ULL);
    REQUIRE(fcount == 2ULL);

    // ZIP vazio (0 bytes) é rejeitado
    fs::path emptyZip = root / "empty.zip";
    writeTestFile(emptyZip, "");
    REQUIRE_FALSE(Storage::ZipUtil::verifyZipIntegrity(emptyZip.string(), &uncomp, &fcount, &err));
    REQUIRE_FALSE(err.empty());

    // ZIP com byte corrompido no stream comprimido é rejeitado
    fs::path corruptZip = root / "corrupt.zip";
    {
        FILE* src = std::fopen(goodZip.string().c_str(), "rb");
        REQUIRE(src != nullptr);
        std::fseek(src, 0, SEEK_END);
        long sz = std::ftell(src);
        std::fseek(src, 0, SEEK_SET);
        std::vector<unsigned char> bytes(static_cast<size_t>(sz));
        REQUIRE(std::fread(bytes.data(), 1, bytes.size(), src) == bytes.size());
        std::fclose(src);

        REQUIRE(bytes.size() > 60U);
        bytes[45] ^= 0xFFU; // corrompe stream Deflate/dados locais
        FILE* dst = std::fopen(corruptZip.string().c_str(), "wb");
        REQUIRE(dst != nullptr);
        REQUIRE(std::fwrite(bytes.data(), 1, bytes.size(), dst) == bytes.size());
        std::fclose(dst);
    }
    REQUIRE_FALSE(Storage::ZipUtil::verifyZipIntegrity(corruptZip.string(), &uncomp, &fcount, &err));
    REQUIRE_FALSE(err.empty());

    fs::remove_all(root);
}

TEST_CASE("SyncManifest & DriveClient - Persistencia SHA-256 e Parsing appProperties", "[stage1][manifest][drive]") {
    fs::path root = fs::path("tests_tmp_stage1_manifest");
    fs::remove_all(root);
    fs::create_directories(root);

    std::string manifestPath = (root / "manifest.json").string();
    const std::string sha = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";

    {
        Storage::SyncManifest m(manifestPath);
        Storage::ManifestEntry e;
        e.profileUid = "UID1";
        e.titleId = 0x0100F2C0115B6000ULL;
        e.lastSyncedCrc32 = 0x1234ABCDU;
        e.hasCrc = true;
        e.lastSyncedSha256 = sha;
        e.hasSha256 = true;
        e.lastSyncedDriveId = "drv_01";
        e.lastSyncedModifiedTime = 1796000000;
        e.lastUncompressedSize = 100000ULL;
        e.lastZipSize = 42000ULL;
        m.upsertEntry(e);
    }

    {
        Storage::SyncManifest reloaded(manifestPath);
        Storage::ManifestEntry got;
        REQUIRE(reloaded.getEntry("UID1", 0x0100F2C0115B6000ULL, got));
        REQUIRE(got.hasSha256);
        REQUIRE(got.lastSyncedSha256 == sha);
        REQUIRE(got.lastZipSize == 42000ULL);
        REQUIRE(got.lastUncompressedSize == 100000ULL);
    }

    const std::string driveJson =
        "{\n"
        "  \"files\": [\n"
        "    {\n"
        "      \"id\": \"root_1\",\n"
        "      \"name\": \"save_0100F2C0115B6000.zip\",\n"
        "      \"modifiedTime\": \"2026-12-01T10:00:00Z\",\n"
        "      \"size\": \"42000\",\n"
        "      \"appProperties\": {\n"
        "        \"crc32\": \"1234ABCD\",\n"
        "        \"sha256\": \"248D6A61D20638B8E5C026930C3E6039A33CE45964FF2167F6ECEDD419DB06C1\",\n"
        "        \"uncompressed_size\": \"100000\"\n"
        "      }\n"
        "    }\n"
        "  ]\n"
        "}";
    auto parsed = Network::DriveClient::parseDriveFilesListResponse(driveJson);
    REQUIRE(parsed.size() == 1);
    REQUIRE(parsed[0].hasAppSha256);
    REQUIRE(parsed[0].appSha256 == sha);
    REQUIRE(parsed[0].appUncompressedSize == 100000ULL);

    fs::remove_all(root);
}

TEST_CASE("UploadGuard - Deduplicacao SHA-256, Anti-Corrupcao e --force", "[stage1][guard]") {
    const std::string validSha = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    const std::string otherSha = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";

    SECTION("1. Upload inicial de save valido (sem historico previo)") {
        Core::UploadGuardInput in;
        in.localFileCount = 3;
        in.localUncompressedBytes = 100000ULL;
        in.hasLocalSha256 = true;
        in.localSha256 = validSha;
        in.remoteRootExists = false;
        in.checkZip = true;
        in.zipIntegrityOk = true;
        in.zipSizeBytes = 25000ULL;

        auto res = Core::evaluateUploadGuard(in);
        REQUIRE(res.decision == Core::UploadGuardDecision::ALLOW_UPLOAD);
        REQUIRE_FALSE(res.sizeDropWarningForced);
    }

    SECTION("2. Segundo sync com mesmo save (skip por SHA-256 identico)") {
        Core::UploadGuardInput in;
        in.localFileCount = 3;
        in.localUncompressedBytes = 100000ULL;
        in.hasLocalSha256 = true;
        in.localSha256 = validSha;
        in.remoteRootExists = true;
        in.hasLastValidSha256 = true;
        in.lastValidSha256 = "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD";
        in.lastValidSizeBytes = 100000ULL;

        auto res = Core::evaluateUploadGuard(in);
        REQUIRE(res.decision == Core::UploadGuardDecision::SKIP_UNCHANGED_SHA256);
    }

    SECTION("3a. Bloqueio de save vazio (0 bytes)") {
        Core::UploadGuardInput in;
        in.localFileCount = 0;
        in.localUncompressedBytes = 0;
        in.forceUpload = true; // nem --force deve enviar save vazio

        auto res = Core::evaluateUploadGuard(in);
        REQUIRE(res.decision == Core::UploadGuardDecision::BLOCK_EMPTY_SAVE);
    }

    SECTION("3b. Bloqueio de ZIP corrompido") {
        Core::UploadGuardInput in;
        in.localFileCount = 2;
        in.localUncompressedBytes = 100000ULL;
        in.checkZip = true;
        in.zipIntegrityOk = false;
        in.zipSizeBytes = 1234ULL;
        in.zipErrorDetail = "Checksum CRC32 invalido";
        in.forceUpload = true; // ZIP corrompido nunca deve sobrescrever o Drive

        auto res = Core::evaluateUploadGuard(in);
        REQUIRE(res.decision == Core::UploadGuardDecision::BLOCK_CORRUPT_ZIP);
    }

    SECTION("3c. Queda brusca de tamanho > 30% sem --force bloqueia upload") {
        Core::UploadGuardInput in;
        in.localFileCount = 2;
        in.localUncompressedBytes = 60000ULL; // 40% menor que 100000
        in.hasLocalSha256 = true;
        in.localSha256 = otherSha;
        in.remoteRootExists = true;
        in.hasLastValidSha256 = true;
        in.lastValidSha256 = validSha;
        in.lastValidSizeBytes = 100000ULL;
        in.maxSizeDropRatio = 0.30;
        in.forceUpload = false;

        auto res = Core::evaluateUploadGuard(in);
        REQUIRE(res.decision == Core::UploadGuardDecision::BLOCK_SIZE_DROP);
        REQUIRE(res.dropRatio > 0.30);
        REQUIRE(res.reason.find("Queda brusca") != std::string::npos);
    }

    SECTION("4. Mesmo save > 30% menor executado com --force permite upload") {
        Core::UploadGuardInput in;
        in.localFileCount = 2;
        in.localUncompressedBytes = 60000ULL;
        in.hasLocalSha256 = true;
        in.localSha256 = otherSha;
        in.remoteRootExists = true;
        in.hasLastValidSha256 = true;
        in.lastValidSha256 = validSha;
        in.lastValidSizeBytes = 100000ULL;
        in.maxSizeDropRatio = 0.30;
        in.checkZip = true;
        in.zipIntegrityOk = true;
        in.zipSizeBytes = 18000ULL;
        in.forceUpload = true;

        auto res = Core::evaluateUploadGuard(in);
        REQUIRE(res.decision == Core::UploadGuardDecision::ALLOW_UPLOAD);
        REQUIRE(res.sizeDropWarningForced);
    }
}
