#include "catch.hpp"
#include "app_fixture.hpp"
#include "test_mem.hpp"
#include "utils/lru_cache.hpp"
#include <cstdlib>
#include <new>

using namespace TestFs;

namespace {
    constexpr size_t kHeader = 16U;

    void* countedAlloc(size_t n) {
        auto* p = static_cast<unsigned char*>(std::malloc(n + kHeader));
        if (!p) std::abort();
        const size_t counted = TestMem::paused > 0 ? 0U : n;
        *reinterpret_cast<size_t*>(p) = counted;
        const size_t now = TestMem::current.fetch_add(counted) + counted;
        size_t top = TestMem::peak.load();
        while (now > top && !TestMem::peak.compare_exchange_weak(top, now)) {}
        return p + kHeader;
    }

    void countedFree(void* ptr) noexcept {
        if (!ptr) return;
        unsigned char* p = static_cast<unsigned char*>(ptr) - kHeader;
        TestMem::current.fetch_sub(*reinterpret_cast<size_t*>(p));
        std::free(p);
    }
} // namespace

void* operator new(size_t n) { return countedAlloc(n); }
void* operator new[](size_t n) { return countedAlloc(n); }
void operator delete(void* p) noexcept { countedFree(p); }
void operator delete[](void* p) noexcept { countedFree(p); }
void operator delete(void* p, size_t) noexcept { countedFree(p); }
void operator delete[](void* p, size_t) noexcept { countedFree(p); }

TEST_CASE("Memoria - save grande nunca e carregado inteiro", "[memory][engine]") {
    constexpr size_t kSaveBytes = 32U * 1024U * 1024U;
    constexpr size_t kKiB = 1024U;
    FakeSaveFs save("tests_tmp_engine");
    FakeDrive drive;
    writeConfig();
    save.add(mine(kZelda), {{"pequeno.sav", "x"}});
    {
        // Conteúdo que não comprime, gravado aos poucos
        std::ofstream f(save.committed(mine(kZelda)) / "grande.sav", std::ios::binary);
        std::string block(64U * kKiB, '\0');
        unsigned x = 7U;
        for (size_t done = 0; done < kSaveBytes; done += block.size()) {
            for (char& c : block) {
                x = x * 1664525U + 1013904223U;
                c = static_cast<char>(x >> 24U);
            }
            f.write(block.data(), static_cast<std::streamsize>(block.size()));
        }
    }
    save.slots[FakeSaveFs::id(mine(kZelda))].journalBytes = 8U * 1024U * kKiB; // Obriga a gravar em partes
    App app(drive);

    size_t base = TestMem::startPeak();
    REQUIRE(app.backupAll().successCount == 1);
    const size_t backupPeak = TestMem::peak.load() - base;

    save.play(mine(kZelda), "pequeno.sav", "y", 2000);
    std::vector<Network::DriveFileInfo> files;
    REQUIRE(app.client.listDriveSaves(files));
    REQUIRE(files.size() == 1U);
    base = TestMem::startPeak();
    REQUIRE(app.engine.startSingleRestore(mine(kZelda), files[0]));
    REQUIRE(app.wait().successCount == 1);
    const size_t restorePeak = TestMem::peak.load() - base;
    REQUIRE(save.content(mine(kZelda), "pequeno.sav") == "x");

    std::printf("Pico de memoria com save de 32 MB: backup %zu KB, restauracao %zu KB\n", backupPeak / kKiB, restorePeak / kKiB);
    REQUIRE(backupPeak > 0U);
    REQUIRE(backupPeak < 3U * 1024U * kKiB);  // Uma parte de 2 MB do envio + buffers
    REQUIRE(restorePeak < 1024U * kKiB);
}

TEST_CASE("Cache de icones - limita a quantidade e descarta o menos usado", "[memory][lru]") {
    Utils::LruCache<int, std::string, 3> cache;
    for (int i = 1; i <= 3; ++i) cache.insert(i, std::to_string(i));
    REQUIRE(cache.find(1) != nullptr); // O 2 passa a ser o mais antigo
    const std::string& kept = *cache.find(3);
    cache.insert(4, "4");
    REQUIRE(cache.size() == 3U);
    REQUIRE(cache.find(2) == nullptr);
    REQUIRE(*cache.find(1) == "1");
    REQUIRE(*cache.find(4) == "4");
    REQUIRE(kept == "3");
    cache.insert(4, "novo"); // Substituir não descarta ninguém
    REQUIRE(cache.size() == 3U);
    REQUIRE(*cache.find(4) == "novo");
}
