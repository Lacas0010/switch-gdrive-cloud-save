#include "space_guard.hpp"
#include "zip_util.hpp"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <sys/stat.h>
#include <system_error>
#include <vector>

namespace Storage {

    std::string formatBytesHuman(uint64_t bytes) {
        if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
            const uint64_t hundredths = (bytes * 100ULL + (512ULL * 1024ULL * 1024ULL)) / (1024ULL * 1024ULL * 1024ULL);
            const uint64_t frac = hundredths % 100ULL;
            return std::to_string(hundredths / 100ULL) + "." + (frac < 10ULL ? "0" : "") + std::to_string(frac) + " GB";
        }
        if (bytes >= 1024ULL * 1024ULL) {
            const uint64_t hundredths = (bytes * 100ULL + (512ULL * 1024ULL)) / (1024ULL * 1024ULL);
            const uint64_t frac = hundredths % 100ULL;
            return std::to_string(hundredths / 100ULL) + "." + (frac < 10ULL ? "0" : "") + std::to_string(frac) + " MB";
        }
        if (bytes >= 1024ULL) {
            const uint64_t tenths = (bytes * 10ULL + 512ULL) / 1024ULL;
            return std::to_string(tenths / 10ULL) + "." + std::to_string(tenths % 10ULL) + " KB";
        }
        return std::to_string(static_cast<unsigned long long>(bytes)) + " B";
    }

    bool HorizonSpaceProvider::getSdmcFreeSpace(uint64_t& outFreeBytes) const {
        outFreeBytes = 0;
#ifdef __SWITCH__
        FsFileSystem* fs = fsdevGetDeviceFileSystem("sdmc");
        if (fs) {
            s64 freeSpace = 0;
            Result rc = fsFsGetFreeSpace(fs, "/", &freeSpace);
            if (R_SUCCEEDED(rc)) {
                outFreeBytes = static_cast<uint64_t>(std::max<s64>(0, freeSpace));
                return true;
            }
        }
        FsFileSystem sdmcFs{};
        if (R_SUCCEEDED(fsOpenSdCardFileSystem(&sdmcFs))) {
            auto guard = Core::makeScopeGuard([&sdmcFs]() { fsFsClose(&sdmcFs); });
            s64 freeSpace = 0;
            if (R_SUCCEEDED(fsFsGetFreeSpace(&sdmcFs, "/", &freeSpace))) {
                outFreeBytes = static_cast<uint64_t>(std::max<s64>(0, freeSpace));
                return true;
            }
        }
        return false;
#else
        std::error_code ec;
        std::filesystem::space_info si = std::filesystem::space(
            m_sdmcProbePath.empty() ? std::filesystem::path(".") : std::filesystem::path(m_sdmcProbePath),
            ec
        );
        if (ec) return false;
        outFreeBytes = static_cast<uint64_t>(si.available);
        return true;
#endif
    }

    bool HorizonSpaceProvider::getMountedSaveFreeSpace(uint64_t& outFreeBytes) const {
        outFreeBytes = 0;
#ifdef __SWITCH__
        FsFileSystem* fs = fsdevGetDeviceFileSystem("save");
        if (!fs) return false;
        s64 freeSpace = 0;
        Result rc = fsFsGetFreeSpace(fs, "/", &freeSpace);
        if (R_FAILED(rc)) return false;
        outFreeBytes = static_cast<uint64_t>(std::max<s64>(0, freeSpace));
        return true;
#else
        return getSdmcFreeSpace(outFreeBytes);
#endif
    }

    SpaceBudgetResult evaluateRestoreSpaceBudget(const RestoreSpaceBudgetInput& input) {
        SpaceBudgetResult res;
        res.sdmcRequiredBytes = input.rollbackBackupBytes + input.tempZipBytes + input.sdmcSafetyMarginBytes;
        res.saveRequiredBytes = input.requiredUncompressedBytes + input.saveSafetyMarginBytes;
        res.saveEffectiveAvailableBytes = input.saveFreeBytes + input.currentReplaceableSaveBytes;

        if (input.sdmcFreeBytes < res.sdmcRequiredBytes) {
            res.ok = false;
            res.errorMessage = "Espaço insuficiente no cartão SD (sdmc:/): necessário " +
                               formatBytesHuman(res.sdmcRequiredBytes) + ", disponível " +
                               formatBytesHuman(input.sdmcFreeBytes) + ".";
            return res;
        }

        if (res.saveEffectiveAvailableBytes < res.saveRequiredBytes) {
            res.ok = false;
            res.errorMessage = "Espaço insuficiente na partição de save (save:/): necessário " +
                               formatBytesHuman(res.saveRequiredBytes) + ", disponível após substituição " +
                               formatBytesHuman(res.saveEffectiveAvailableBytes) + ".";
            return res;
        }

        res.ok = true;
        return res;
    }

    uint64_t calculateDirectorySizeBytes(std::string_view dirPath) {
        std::vector<std::string> files;
        ZipUtil::listFilesRecursive(dirPath, "", files);

        std::string base(dirPath);
        if (!base.empty() && base.back() != '/') {
            base.push_back('/');
        }

        uint64_t total = 0;
        for (const auto& rel : files) {
            std::string full = base + rel;
            struct stat st{};
            if (stat(full.c_str(), &st) == 0 && st.st_size > 0) {
                total += static_cast<uint64_t>(st.st_size);
            }
        }
        return total;
    }

    bool preflightRestoreSpaceCheck(
        std::string_view zipPath,
        std::string_view targetSaveDir,
        const ISpaceProvider& provider,
        std::string& outError,
        uint64_t sdmcSafetyMarginBytes,
        uint64_t saveSafetyMarginBytes
    ) {
        outError.clear();

        uint64_t requiredUncompressed = 0;
        uint64_t fileCount = 0;
        if (!ZipUtil::inspectZipUncompressedSize(zipPath, requiredUncompressed, fileCount) || fileCount == 0) {
            outError = "Não foi possível inspecionar o diretório central do ZIP para checar espaço livre.";
            return false;
        }

        uint64_t currentSaveBytes = calculateDirectorySizeBytes(targetSaveDir);
        std::string zipStr(zipPath);
        struct stat zst{};
        uint64_t zipFileBytes = (stat(zipStr.c_str(), &zst) == 0 && zst.st_size > 0)
            ? static_cast<uint64_t>(zst.st_size)
            : 0ULL;

        uint64_t sdmcFree = 0;
        if (!provider.getSdmcFreeSpace(sdmcFree)) {
            outError = "Falha ao consultar espaço livre no cartão SD (sdmc:/).";
            return false;
        }

        uint64_t saveFree = 0;
        if (!provider.getMountedSaveFreeSpace(saveFree)) {
            outError = "Falha ao consultar espaço livre na partição de save (save:/).";
            return false;
        }

        RestoreSpaceBudgetInput budget;
        budget.sdmcFreeBytes = sdmcFree;
        budget.saveFreeBytes = saveFree;
        budget.rollbackBackupBytes = currentSaveBytes;
        budget.tempZipBytes = zipFileBytes;
        budget.requiredUncompressedBytes = requiredUncompressed;
        budget.currentReplaceableSaveBytes = currentSaveBytes;
        budget.sdmcSafetyMarginBytes = sdmcSafetyMarginBytes;
        budget.saveSafetyMarginBytes = saveSafetyMarginBytes;

        SpaceBudgetResult eval = evaluateRestoreSpaceBudget(budget);
        if (!eval.ok) {
            outError = eval.errorMessage;
            return false;
        }
        return true;
    }

} // namespace Storage
