#pragma once
#include "test_mem.hpp"
// Sistema de saves em diretórios com a semântica do Horizon OS:
// gravações só persistem após commit(), e cada commit é limitado pelo journal.
#include "storage/save_fs.hpp"
#include "storage/save_manager.hpp"
#include "utils/app_paths.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <string>
#include <thread>

namespace TestFs {
    namespace fs = std::filesystem;

    inline void writeFile(const fs::path& p, const std::string& data) {
        std::error_code ec;
        fs::create_directories(p.parent_path(), ec);
        std::ofstream f(p, std::ios::binary | std::ios::trunc);
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
    }

    inline std::string readFile(const fs::path& p) {
        std::ifstream f(p, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }

    class FakeSaveFs final : public Storage::ISaveFileSystem {
    public:
        struct Slot {
            Storage::SaveKey key;
            uint64_t journalBytes = 0;
            std::time_t commitTime = 0;
            u64 commitId = 1;
        };

        explicit FakeSaveFs(fs::path root) : m_root(std::move(root)) {
            Utils::AppPaths::baseDirRef() = (m_root / "sd" / "gdrive-sync").generic_string();
            // No Windows, antivírus e OneDrive podem segurar por instantes a pasta do teste anterior
            bool ready = false;
            for (int attempt = 0; attempt < 100 && !ready; ++attempt) {
                if (attempt > 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));
                std::error_code ec;
                fs::remove_all(m_root, ec);
                if (ec || fs::exists(m_root, ec)) continue;
                fs::create_directories(m_root / "sd", ec);
                Utils::AppPaths::ensure();
                ready = fs::is_directory(Utils::AppPaths::temp(), ec) && fs::is_directory(Utils::AppPaths::backups(), ec);
            }
            if (!ready) {
                std::fprintf(stderr, "Pasta de teste ocupada: %s\n", m_root.string().c_str());
                std::abort();
            }
            Storage::setSaveFileSystem(this);
        }

        ~FakeSaveFs() override {
            Storage::setSaveFileSystem(nullptr);
            Utils::AppPaths::baseDirRef() = "sdmc:/config/gdrive-sync";
            std::error_code ec;
            fs::remove_all(m_root, ec);
        }

        FakeSaveFs(const FakeSaveFs&) = delete;
        FakeSaveFs& operator=(const FakeSaveFs&) = delete;

        static std::string id(const Storage::SaveKey& k) {
            char buf[80];
            std::snprintf(buf, sizeof(buf), "%016llX_%c%llX", static_cast<unsigned long long>(k.titleId),
                          k.kind == Storage::SaveKind::DEVICE ? 'D' : 'A', static_cast<unsigned long long>(k.uid.uid[0]));
            return buf;
        }

        fs::path committed(const Storage::SaveKey& k) const { return m_root / "saves" / id(k); }

        Slot& add(const Storage::SaveKey& k, const std::map<std::string, std::string>& files, std::time_t when = 1000) {
            Slot& s = slots[id(k)];
            s.key = k;
            s.commitTime = when;
            s.journalBytes = 64U * 1024U * 1024U;
            std::error_code ec;
            fs::create_directories(committed(k), ec);
            for (const auto& [name, data] : files) writeFile(committed(k) / name, data);
            return s;
        }

        // Simula o jogo gravando progresso novo
        void play(const Storage::SaveKey& k, const std::string& name, const std::string& data, std::time_t when) {
            Slot& s = slots[id(k)];
            writeFile(committed(k) / name, data);
            s.commitTime = when;
            ++s.commitId;
        }

        std::string content(const Storage::SaveKey& k, const std::string& name) const { return readFile(committed(k) / name); }
        bool exists(const Storage::SaveKey& k) const { return slots.count(id(k)) != 0U; }

        // --- ISaveFileSystem ---
        bool enumerate(std::vector<Storage::SaveRef>& out) override {
            out.clear();
            for (const auto& [name, s] : slots) out.push_back({s.key, s.commitId, 4096U});
            return true;
        }

        bool readProperties(const Storage::SaveKey& key, Storage::SaveProperties& out) override {
            auto it = slots.find(id(key));
            if (it == slots.end()) return false;
            out.commitId = it->second.commitId;
            out.lastCommitTime = it->second.commitTime;
            out.journalBytes = it->second.journalBytes;
            return true;
        }

        Storage::SaveMountStatus mount(const Storage::SaveKey& key, bool readOnly, u32& outError) override {
            if (mounted.exchange(true)) overlapped.store(true); // Duas montagens ao mesmo tempo
            ++mountCount;
            if (onMount) onMount();
            outError = 0;
            if (failMount) { mounted.store(false); outError = 0xE02; return Storage::SaveMountStatus::FAILED; }
            if (slots.find(id(key)) == slots.end()) {
                mounted.store(false);
                outError = 0x7D402;
                return Storage::SaveMountStatus::NOT_FOUND;
            }
            if (!readOnly) ++writeMountCount;
            m_current = id(key);
            std::error_code ec;
            fs::remove_all(work(), ec);
            fs::copy(m_root / "saves" / m_current, work(), fs::copy_options::recursive, ec);
            fs::create_directories(work(), ec);
            return Storage::SaveMountStatus::OK;
        }

        bool create(const Storage::SaveKey& key, u32& outError) override {
            ++createCount;
            outError = allowCreate ? 0U : 0x1234U;
            if (!allowCreate) return false;
            add(key, {}, 0);
            return true;
        }

        bool commit() override {
            const TestMem::Pause consoleSide; // Aqui o console simulado lê arquivos inteiros
            ++commitCount;
            if (failCommit || (failCommitAfter >= 0 && commitCount > failCommitAfter)) return false;
            if (onCommit) onCommit(commitCount);
            Slot& s = slots[m_current];
            const fs::path base = m_root / "saves" / m_current;
            uint64_t changed = 0;
            std::error_code ec;
            for (const auto& e : fs::recursive_directory_iterator(work(), ec)) {
                if (!e.is_regular_file(ec)) continue;
                const uint64_t now = e.file_size(ec);
                const fs::path old = base / fs::relative(e.path(), work(), ec);
                const uint64_t before = fs::exists(old, ec) ? fs::file_size(old, ec) : 0U;
                // Continuação de um arquivo já gravado só ocupa journal com a parte nova
                const bool append = before > 0U && now > before && readFile(e.path()).compare(0U, before, readFile(old)) == 0;
                if (append) changed += now - before;
                else if (before != now || readFile(e.path()) != readFile(old)) changed += now;
            }
            if (changed > s.journalBytes) { journalOverflow = true; return false; }
            fs::remove_all(base, ec);
            fs::copy(work(), base, fs::copy_options::recursive, ec);
            fs::create_directories(base, ec);
            ++s.commitId;
            s.commitTime = nextCommitTime;
            return true;
        }

        void unmount() override {
            std::error_code ec;
            fs::remove_all(work(), ec);
            mounted.store(false);
        }

        std::string rootPath() const override { return work().generic_string() + "/"; }
        bool freeSpace(uint64_t& outBytes) const override { outBytes = freeBytes; return true; }

        std::map<std::string, Slot> slots;
        std::atomic<bool> mounted{false};
        std::atomic<bool> overlapped{false};
        std::atomic<int> mountCount{0};
        std::atomic<int> writeMountCount{0};
        int createCount = 0;
        int commitCount = 0;
        bool allowCreate = true;
        bool failMount = false;
        bool failCommit = false;
        int failCommitAfter = -1;            // Falha todo commit depois do N-ésimo
        std::function<void()> onMount;
        std::function<void(int)> onCommit;   // Chamado a cada commit aceito
        bool journalOverflow = false;
        uint64_t freeBytes = 1024ULL * 1024ULL * 1024ULL;
        std::time_t nextCommitTime = 5000;

    private:
        fs::path work() const { return m_root / "mounted"; }
        fs::path m_root;
        std::string m_current;
    };

    inline AccountUid uid(u64 v) {
        AccountUid u{};
        u.uid[0] = v;
        u.uid[1] = v + 1U;
        return u;
    }

    inline Storage::SaveKey account(u64 title, u64 user) { return {title, uid(user), Storage::SaveKind::ACCOUNT}; }
    inline Storage::SaveKey device(u64 title) { return {title, AccountUid{}, Storage::SaveKind::DEVICE}; }

} // namespace TestFs
