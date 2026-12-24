#include "atomic_file.hpp"
#include "../common.hpp"
#include <cstdio>
#include <sys/stat.h>

namespace Utils::AtomicFile {

    namespace {
        bool exists(const std::string& path) {
            struct stat st{};
            return stat(path.c_str(), &st) == 0;
        }
    } // namespace

    bool read(const std::string& path, std::string& out, size_t maxBytes, bool* outExists) {
        out.clear();
        const std::string backup = path + ".bak";
        if (!exists(path) && exists(backup)) {
            std::rename(backup.c_str(), path.c_str());
        }
        const bool present = exists(path);
        if (outExists) *outExists = present;
        if (!present) return false;

        auto fp = Core::openFile(path.c_str(), "rb");
        if (!fp || std::fseek(fp.get(), 0, SEEK_END) != 0) return false;
        const long size = std::ftell(fp.get());
        if (size <= 0 || static_cast<size_t>(size) > maxBytes || std::fseek(fp.get(), 0, SEEK_SET) != 0) return false;
        out.resize(static_cast<size_t>(size));
        if (std::fread(out.data(), 1, out.size(), fp.get()) != out.size()) {
            out.clear();
            return false;
        }
        return true;
    }

    bool write(const std::string& path, std::string_view content) {
        const std::string temp = path + ".tmp";
        const std::string backup = path + ".bak";
        {
            auto fp = Core::openFile(temp.c_str(), "wb");
            if (!fp) return false;
            const bool written = std::fwrite(content.data(), 1, content.size(), fp.get()) == content.size() &&
                                 std::fflush(fp.get()) == 0;
            const bool closed = std::fclose(fp.release()) == 0;
            if (!written || !closed) {
                std::remove(temp.c_str());
                return false;
            }
        }
        // O FAT do cartão não substitui no rename: o antigo vira .bak até o novo estar no lugar
        const bool hadOriginal = exists(path);
        if (hadOriginal) {
            std::remove(backup.c_str());
            if (std::rename(path.c_str(), backup.c_str()) != 0) {
                std::remove(temp.c_str());
                return false;
            }
        }
        if (std::rename(temp.c_str(), path.c_str()) != 0) {
            if (hadOriginal) std::rename(backup.c_str(), path.c_str());
            std::remove(temp.c_str());
            return false;
        }
        std::remove(backup.c_str());
        return true;
    }

} // namespace Utils::AtomicFile
