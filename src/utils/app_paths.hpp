#pragma once
#include <string>
#include <string_view>
#include <sys/stat.h>
#if defined(_WIN32)
#include <direct.h>
#endif

// Ponto único dos diretórios do aplicativo no cartão SD (redirecionável nos testes).
namespace Utils::AppPaths {

    inline std::string& baseDirRef() {
        static std::string s_base = "sdmc:/config/gdrive-sync";
        return s_base;
    }

    inline std::string base() { return baseDirRef(); }
    inline std::string file(std::string_view name) { return baseDirRef() + "/" + std::string(name); }
    inline std::string temp() { return file("temp"); }
    inline std::string backups() { return file("backups"); }

    inline void makeDir(const std::string& path) {
#if defined(_WIN32)
        (void)_mkdir(path.c_str());
#else
        (void)mkdir(path.c_str(), 0777);
#endif
    }

    // Cria base (e o diretório pai), temp e backups se ainda não existirem
    inline void ensure() {
        const std::string& root = baseDirRef();
        const size_t slash = root.rfind('/');
        if (slash != std::string::npos && slash > 0U && root[slash - 1U] != ':') {
            makeDir(root.substr(0U, slash));
        }
        makeDir(root);
        makeDir(temp());
        makeDir(backups());
    }

} // namespace Utils::AppPaths
