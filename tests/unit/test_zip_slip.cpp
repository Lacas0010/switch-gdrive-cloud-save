#include "catch.hpp"
#include "../../src/storage/zip_util.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;

namespace {

#pragma pack(push, 1)
    struct RawLocalHdr {
        uint32_t signature = 0x04034b50U;
        uint16_t version_needed = 20;
        uint16_t flags = 0;
        uint16_t method = 0; // Store
        uint16_t mod_time = 0;
        uint16_t mod_date = 0;
        uint32_t crc32 = 0;
        uint32_t compressed_size = 0;
        uint32_t uncompressed_size = 0;
        uint16_t filename_len = 0;
        uint16_t extra_len = 0;
    };

    struct RawCentralHdr {
        uint32_t signature = 0x02014b50U;
        uint16_t version_made_by = 20;
        uint16_t version_needed = 20;
        uint16_t flags = 0;
        uint16_t method = 0; // Store
        uint16_t mod_time = 0;
        uint16_t mod_date = 0;
        uint32_t crc32 = 0;
        uint32_t compressed_size = 0;
        uint32_t uncompressed_size = 0;
        uint16_t filename_len = 0;
        uint16_t extra_len = 0;
        uint16_t comment_len = 0;
        uint16_t disk_start = 0;
        uint16_t internal_attr = 0;
        uint32_t external_attr = 0;
        uint32_t local_header_offset = 0;
    };

    struct RawEocd {
        uint32_t signature = 0x06054b50U;
        uint16_t disk_num = 0;
        uint16_t cd_start_disk = 0;
        uint16_t records_on_disk = 0;
        uint16_t total_records = 0;
        uint32_t cd_size = 0;
        uint32_t cd_offset = 0;
        uint16_t comment_len = 0;
    };
#pragma pack(pop)

    struct RawZipItem {
        std::string name;
        std::string data;
    };

    void writeRawStoreZip(const fs::path& zipPath, const std::vector<RawZipItem>& items) {
        fs::create_directories(zipPath.parent_path());
        FILE* fp = std::fopen(zipPath.string().c_str(), "wb");
        REQUIRE(fp != nullptr);

        struct BuiltMeta {
            std::string name;
            uint32_t crc;
            uint32_t size;
            uint32_t offset;
        };
        std::vector<BuiltMeta> metas;
        metas.reserve(items.size());

        for (const auto& item : items) {
            uint32_t offset = static_cast<uint32_t>(std::ftell(fp));
            uLong crc = crc32(0L, Z_NULL, 0);
            if (!item.data.empty()) {
                crc = crc32(crc, reinterpret_cast<const unsigned char*>(item.data.data()),
                            static_cast<uInt>(item.data.size()));
            }
            uint32_t sz = static_cast<uint32_t>(item.data.size());

            RawLocalHdr lh{};
            lh.crc32 = static_cast<uint32_t>(crc);
            lh.compressed_size = sz;
            lh.uncompressed_size = sz;
            lh.filename_len = static_cast<uint16_t>(item.name.size());

            REQUIRE(std::fwrite(&lh, sizeof(lh), 1, fp) == 1);
            if (!item.name.empty()) {
                REQUIRE(std::fwrite(item.name.data(), 1, item.name.size(), fp) == item.name.size());
            }
            if (!item.data.empty()) {
                REQUIRE(std::fwrite(item.data.data(), 1, item.data.size(), fp) == item.data.size());
            }

            metas.push_back({item.name, static_cast<uint32_t>(crc), sz, offset});
        }

        uint32_t cdOffset = static_cast<uint32_t>(std::ftell(fp));
        for (const auto& m : metas) {
            RawCentralHdr ch{};
            ch.crc32 = m.crc;
            ch.compressed_size = m.size;
            ch.uncompressed_size = m.size;
            ch.filename_len = static_cast<uint16_t>(m.name.size());
            ch.local_header_offset = m.offset;

            REQUIRE(std::fwrite(&ch, sizeof(ch), 1, fp) == 1);
            if (!m.name.empty()) {
                REQUIRE(std::fwrite(m.name.data(), 1, m.name.size(), fp) == m.name.size());
            }
        }

        uint32_t cdEnd = static_cast<uint32_t>(std::ftell(fp));
        RawEocd eocd{};
        eocd.records_on_disk = static_cast<uint16_t>(metas.size());
        eocd.total_records = static_cast<uint16_t>(metas.size());
        eocd.cd_size = cdEnd - cdOffset;
        eocd.cd_offset = cdOffset;

        REQUIRE(std::fwrite(&eocd, sizeof(eocd), 1, fp) == 1);
        std::fclose(fp);
    }

    std::string readFileText(const fs::path& p) {
        FILE* fp = std::fopen(p.string().c_str(), "rb");
        if (!fp) return "";
        std::fseek(fp, 0, SEEK_END);
        long sz = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);
        std::string s(static_cast<size_t>(sz > 0 ? sz : 0), '\0');
        if (sz > 0) {
            const size_t expected = static_cast<size_t>(sz);
            const size_t got = std::fread(s.data(), 1, expected, fp);
            if (got != expected) {
                s.resize(got);
            }
        }
        std::fclose(fp);
        return s;
    }

} // namespace

TEST_CASE("ZipUtil - Sanitizacao de Caminhos Contra Zip Slip", "[security][zipslip]") {
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath(""));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath(std::string("foo\0bar", 7)));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("../escape.txt"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("sub/../../escape.txt"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("sub/.."));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("./slot1.dat"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("/abs/escape.txt"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("..\\win_escape.txt"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("dir\\file.bin"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("C:/evil.txt"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("sdmc:/switch/evil.nro"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("a//b.dat"));
    REQUIRE_FALSE(Storage::ZipUtil::isSafeArchiveEntryPath("/"));

    REQUIRE(Storage::ZipUtil::isSafeArchiveEntryPath("slot0.bin"));
    REQUIRE(Storage::ZipUtil::isSafeArchiveEntryPath("nested/sub/save.dat"));
    REQUIRE(Storage::ZipUtil::isSafeArchiveEntryPath("nested/dir/"));
    REQUIRE(Storage::ZipUtil::isSafeArchiveEntryPath("file..name.dat"));

    std::string safeOut;
    REQUIRE_FALSE(Storage::ZipUtil::resolveSafeExtractPath("/tmp/dest", "../dest_evil/pwn.txt", safeOut));
    REQUIRE(safeOut.empty());
    REQUIRE(Storage::ZipUtil::resolveSafeExtractPath("/tmp/dest", "nested/save.dat", safeOut));
    REQUIRE(safeOut == "/tmp/dest/nested/save.dat");
    REQUIRE(Storage::ZipUtil::resolveSafeExtractPath("save:/", "nested/save.dat", safeOut));
    REQUIRE(safeOut == "save:/nested/save.dat");
}

TEST_CASE("ZipUtil - Bloqueio de Arquivos Maliciosos em unzipToDirectory e verifyZipIntegrity", "[security][zipslip]") {
    fs::path root = fs::path("tests_tmp_zipslip");
    fs::remove_all(root);
    fs::path destDir = root / "dest";
    fs::path prefixEvilDir = root / "dest_evil";
    fs::create_directories(destDir);
    fs::create_directories(prefixEvilDir);

    struct AttackCase {
        const char* label;
        std::string entryName;
        fs::path outsideCheckPath;
    };

    const std::vector<AttackCase> attacks = {
        {"parent traversal", "../escape.txt", root / "escape.txt"},
        {"nested traversal", "sub/../../escape_nested.txt", root / "escape_nested.txt"},
        {"absolute unix", "/abs_escape.txt", root / "abs_escape.txt"},
        {"windows backslash traversal", "..\\win_escape.txt", root / "win_escape.txt"},
        {"prefix collision", "../dest_evil/pwned.txt", prefixEvilDir / "pwned.txt"},
    };

    for (size_t i = 0; i < attacks.size(); ++i) {
        fs::path badZip = root / ("attack_" + std::to_string(i) + ".zip");
        writeRawStoreZip(badZip, {
            {"legit_first.txt", "SHOULD_NOT_BE_WRITTEN"},
            {attacks[i].entryName, "PWNED"}
        });

        REQUIRE_FALSE(Storage::ZipUtil::unzipToDirectory(badZip.string(), destDir.string()));
        REQUIRE_FALSE(fs::exists(destDir / "legit_first.txt"));
        REQUIRE_FALSE(fs::exists(attacks[i].outsideCheckPath));

        std::string verifyErr;
        REQUIRE_FALSE(Storage::ZipUtil::verifyZipIntegrity(badZip.string(), nullptr, nullptr, &verifyErr));
        REQUIRE_FALSE(verifyErr.empty());
    }

    SECTION("Extracao legitima com subdiretorios aninhados continua funcionando normalmente") {
        fs::path goodZip = root / "valid_nested.zip";
        writeRawStoreZip(goodZip, {
            {"nested/", ""},
            {"root.dat", "ROOT_PAYLOAD"},
            {"nested/sub/save.bin", "NESTED_SAVE_BYTES"}
        });

        REQUIRE(Storage::ZipUtil::unzipToDirectory(goodZip.string(), destDir.string()));
        REQUIRE(readFileText(destDir / "root.dat") == "ROOT_PAYLOAD");
        REQUIRE(readFileText(destDir / "nested" / "sub" / "save.bin") == "NESTED_SAVE_BYTES");
    }

    fs::remove_all(root);
}
