#include "catch.hpp"
#include "app_fixture.hpp"
#include "utils/log.hpp"

using namespace TestFs;
using Storage::ZipUtil;

namespace {
    const std::string kRoot = "tests_tmp_rollback";
    const std::string kZip = kRoot + "/in.zip";
    const Storage::SaveKey kKey = account(0x0100000000010000ULL, 0xA);

    // Conteúdo pouco compressível e reconhecível
    std::string noise(size_t n, unsigned seed) {
        std::string s(n, '\0');
        unsigned x = seed * 2654435761U + 1U;
        for (char& c : s) {
            x = x * 1664525U + 1013904223U;
            c = static_cast<char>(x >> 24U);
        }
        return s;
    }

    void makeZip(const std::map<std::string, std::string>& files, const std::string& out = kZip) {
        std::error_code ec;
        fs::remove_all(kRoot + "/src", ec);
        for (const auto& [n, d] : files) writeFile(kRoot + "/src/" + n, d);
        REQUIRE(ZipUtil::zipDirectory(kRoot + "/src", out));
    }

    void flipByte(const std::string& path, size_t pos) {
        std::string d = readFile(path);
        REQUIRE(pos < d.size());
        d[pos] = static_cast<char>(d[pos] ^ 0x5A);
        writeFile(path, d);
    }

    size_t backupCount() {
        size_t n = 0;
        for (const auto& e : fs::directory_iterator(Utils::AppPaths::backups())) n += e.is_regular_file() ? 1U : 0U;
        return n;
    }
} // namespace

TEST_CASE("Restauracao - ZIP com qualquer byte estragado nunca toca no save", "[restore][zip]") {
    FakeSaveFs save(kRoot);
    save.add(kKey, {{"p.sav", "ORIGINAL"}});
    makeZip({{"p.sav", noise(3000, 1)}, {"b/q.sav", noise(500, 2)}});
    const std::string good = readFile(kZip);

    for (size_t pos = 40; pos < 3000; pos += 370) {
        writeFile(kZip, good);
        flipByte(kZip, pos);
        const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
        REQUIRE_FALSE(res.success);
        REQUIRE(res.errorMessage.find("nada foi alterado") != std::string::npos);
    }
    // Truncado e com lixo no lugar do rodapé
    writeFile(kZip, good.substr(0, good.size() / 2U));
    REQUIRE_FALSE(Storage::SaveManager::restoreSaveFromZip(kKey, kZip).success);
    REQUIRE(save.mountCount.load() == 0);
    REQUIRE(backupCount() == 0U);
    REQUIRE(save.content(kKey, "p.sav") == "ORIGINAL");
}

TEST_CASE("Extracao - confere CRC mesmo sem validacao anterior", "[zip]") {
    FakeSaveFs save(kRoot);
    makeZip({{"p.sav", std::string(100, 'A')}});
    // Altera o CRC nos dois cabeçalhos: os dados abrem, mas não conferem
    std::string d = readFile(kZip);
    const size_t central = d.find("PK\x01\x02");
    d[central + 16U] = static_cast<char>(d[central + 16U] ^ 1);
    writeFile(kZip, d);
    std::string err;
    REQUIRE_FALSE(ZipUtil::unzipToDirectory(kZip, kRoot + "/out", nullptr, nullptr, &err));
    REQUIRE(err.find("CRC32") != std::string::npos);
    REQUIRE_FALSE(fs::exists(kRoot + "/out/p.sav"));
}

TEST_CASE("Restauracao - troca tudo em um commit, guarda backup e preserva pastas vazias", "[restore]") {
    FakeSaveFs save(kRoot);
    save.add(kKey, {{"p.sav", "ANTIGO"}, {"velho.sav", "X"}});
    std::error_code ec;
    fs::create_directories(save.committed(kKey) / "pasta_vazia" / "dentro", ec);
    writeFile(kRoot + "/src/p.sav", "NOVO");
    writeFile(kRoot + "/src/zero.sav", "");
    fs::create_directories(kRoot + "/src/slots/2", ec);
    REQUIRE(ZipUtil::zipDirectory(kRoot + "/src", kZip));

    const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
    REQUIRE(res.success);
    REQUIRE(save.commitCount == 1);
    REQUIRE(save.content(kKey, "p.sav") == "NOVO");
    REQUIRE(fs::exists(save.committed(kKey) / "zero.sav"));
    REQUIRE(fs::is_directory(save.committed(kKey) / "slots" / "2"));
    REQUIRE_FALSE(fs::exists(save.committed(kKey) / "velho.sav"));

    // O backup preventivo identifica o perfil e devolve exatamente o estado anterior
    REQUIRE(res.backupPath.find("_" + Storage::ownerTag(kKey) + "_before_restore_") != std::string::npos);
    const auto back = Storage::SaveManager::restoreSaveFromZip(kKey, res.backupPath);
    REQUIRE(back.success);
    REQUIRE(back.backupPath != res.backupPath);
    REQUIRE(save.content(kKey, "p.sav") == "ANTIGO");
    REQUIRE(save.content(kKey, "velho.sav") == "X");
    REQUIRE(fs::is_directory(save.committed(kKey) / "pasta_vazia" / "dentro"));
    REQUIRE_FALSE(fs::exists(save.committed(kKey) / "slots"));
}

TEST_CASE("Restauracao - save maior que o journal usa varios commits", "[restore][journal]") {
    FakeSaveFs save(kRoot);
    save.add(kKey, {{"p.sav", "ANTIGO"}}).journalBytes = 1024U * 1024U;
    const std::string big = noise(3U * 1024U * 1024U + 123U, 7);
    makeZip({{"big.sav", big}, {"a.sav", noise(200U * 1024U, 8)}, {"z.sav", "FIM"}});

    const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
    REQUIRE(res.errorMessage == "");
    REQUIRE(res.success);
    REQUIRE_FALSE(save.journalOverflow);
    REQUIRE(save.commitCount > 4);
    REQUIRE(save.content(kKey, "big.sav") == big);
    REQUIRE(save.content(kKey, "z.sav") == "FIM");
    REQUIRE_FALSE(fs::exists(save.committed(kKey) / "p.sav"));
}

TEST_CASE("Restauracao - falha no commit unico mantem o save original", "[restore][rollback]") {
    FakeSaveFs save(kRoot);
    save.add(kKey, {{"p.sav", "ORIGINAL"}});
    makeZip({{"p.sav", "NOVO"}});
    save.failCommit = true;
    const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
    REQUIRE_FALSE(res.success);
    REQUIRE_FALSE(res.saveDamaged);
    REQUIRE(res.errorMessage.find("não foi alterado") != std::string::npos);
    REQUIRE(save.commitCount == 1); // Não insiste em gravar por cima
    REQUIRE(save.content(kKey, "p.sav") == "ORIGINAL");
    REQUIRE_FALSE(save.mounted.load());
}

TEST_CASE("Restauracao - interrompida no meio dos commits recupera o original", "[restore][rollback][journal]") {
    FakeSaveFs save(kRoot);
    const std::string original = noise(700U * 1024U, 3);
    save.add(kKey, {{"p.sav", original}, {"s/q.sav", "Q"}}).journalBytes = 1024U * 1024U;
    makeZip({{"p.sav", noise(3U * 1024U * 1024U, 4)}});

    std::atomic<bool> cancel{false};
    save.onCommit = [&](int n) { if (n == 3) cancel = true; };
    auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip, &cancel);
    REQUIRE_FALSE(res.success);
    REQUIRE_FALSE(res.saveDamaged);
    REQUIRE(res.errorMessage.find("foi recuperado") != std::string::npos);
    REQUIRE(save.content(kKey, "p.sav") == original);
    REQUIRE(save.content(kKey, "s/q.sav") == "Q");
    REQUIRE_FALSE(save.journalOverflow);

    // Se nem a recuperação grava, a mensagem diz a verdade e onde está a cópia
    cancel = false;
    save.onCommit = nullptr;
    save.failCommitAfter = save.commitCount + 2;
    res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
    REQUIRE_FALSE(res.success);
    REQUIRE(res.saveDamaged);
    REQUIRE(res.errorMessage.find(res.backupPath) != std::string::npos);
    REQUIRE(ZipUtil::verifyZipIntegrity(res.backupPath));

    // E o backup guardado de fato devolve o progresso
    save.failCommitAfter = -1;
    REQUIRE(Storage::SaveManager::restoreSaveFromZip(kKey, res.backupPath).success);
    REQUIRE(save.content(kKey, "p.sav") == original);
}

TEST_CASE("Restauracao - sem backup preventivo integro nada e apagado", "[restore]") {
    FakeSaveFs save(kRoot);
    save.add(kKey, {{"p.sav", "ORIGINAL"}});
    makeZip({{"p.sav", "NOVO"}});
    std::error_code ec;
    fs::remove_all(Utils::AppPaths::backups(), ec);
    writeFile(Utils::AppPaths::backups(), "um arquivo no lugar da pasta");
    const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
    REQUIRE_FALSE(res.success);
    REQUIRE(res.errorMessage.find("backup preventivo") != std::string::npos);
    REQUIRE(save.commitCount == 0);
    REQUIRE(save.content(kKey, "p.sav") == "ORIGINAL");
}

#ifdef _WIN32
#include <share.h>
#endif

TEST_CASE("Backup - arquivo ilegivel falha em vez de gerar ZIP incompleto", "[backup][zip]") {
    FakeSaveFs save(kRoot);
    writeFile(kRoot + "/src/a.sav", "A");
    writeFile(kRoot + "/src/b.sav", "B");
#ifdef _WIN32
    std::FILE* lock = _fsopen((kRoot + "/src/b.sav").c_str(), "rb", _SH_DENYRW);
    REQUIRE(lock != nullptr);
#else
    fs::permissions(kRoot + "/src/b.sav", fs::perms::none);
    if (std::FILE* f = std::fopen((kRoot + "/src/b.sav").c_str(), "rb")) { std::fclose(f); return; } // root lê tudo
#endif
    std::string err;
    const bool ok = ZipUtil::zipDirectory(kRoot + "/src", kZip, nullptr, &err);
    std::string sha;
    u32 crc = 0;
    uint64_t bytes = 0, files = 0;
    const bool digest = ZipUtil::calculateDirectoryDigest(kRoot + "/src", sha, crc, bytes, files);
#ifdef _WIN32
    std::fclose(lock);
#endif
    REQUIRE_FALSE(ok);
    REQUIRE(err.find("b.sav") != std::string::npos);
    REQUIRE_FALSE(fs::exists(kZip));
    REQUIRE_FALSE(digest);
    REQUIRE(files == 2U); // Havia arquivos: diferente de "save vazio"
}

TEST_CASE("Backups preventivos - guarda so os 5 mais novos de cada save", "[restore][limits]") {
    FakeSaveFs save(kRoot);
    save.add(kKey, {{"p.sav", "ATUAL"}});
    const std::string dir = Utils::AppPaths::backups() + "/";
    const std::string mineName = "0100000000010000_" + Storage::ownerTag(kKey) + "_before_restore_";
    const std::string otherName = "0100000000010000_" + Storage::ownerTag(account(kKey.titleId, 0xB)) + "_before_restore_";
    auto fill = [&](const std::string& prefix, long long first) {
        for (long long i = 0; i < 8; ++i) writeFile(dir + prefix + std::to_string(first + i) + ".zip", "x");
    };
    fill(otherName, 1000);
    fill("0100000000010000_before_restore_", 1000);
    makeZip({{"p.sav", "NOVO"}});

    SECTION("Restauracao concluida") {
        fill(mineName, 1000);
        const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
        REQUIRE(res.success);
        REQUIRE(fs::exists(res.backupPath));
        for (int i = 0; i < 8; ++i) REQUIRE(fs::exists(dir + mineName + std::to_string(1000 + i) + ".zip") == (i >= 4));
    }
    SECTION("Relogio atrasado nao apaga o backup recem-criado") {
        fill(mineName, 99999999990LL);
        const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
        REQUIRE(res.success);
        REQUIRE(fs::exists(res.backupPath));
    }
    SECTION("Restauracao que falha com o save intacto tambem limpa") {
        fill(mineName, 1000);
        save.failCommitAfter = 0;
        const auto res = Storage::SaveManager::restoreSaveFromZip(kKey, kZip);
        REQUIRE_FALSE(res.success);
        REQUIRE(fs::exists(res.backupPath));
    }
    REQUIRE(backupCount() == 5U + 8U + 8U); // Os de outro perfil e os antigos sem dono ficam
}

TEST_CASE("Log - tamanho limitado, com uma geracao anterior", "[log][limits]") {
    FakeSaveFs save(kRoot);
    const std::string log = Utils::AppPaths::file("sync.log");
    const std::string line(1000, 'a');
    for (int i = 0; i < 900; ++i) Utils::Logger::logSync(0, line + std::to_string(i) + "#");
    const auto limit = static_cast<std::uintmax_t>(Utils::Logger::kMaxLogBytes);
    REQUIRE(fs::file_size(log) < limit + 2000U);
    REQUIRE(fs::file_size(log + ".old") >= limit);
    REQUIRE(fs::file_size(log + ".old") < limit + 2000U);
    REQUIRE(readFile(log).find("a899#") != std::string::npos);
}
