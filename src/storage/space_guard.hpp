#pragma once
#include "../common.hpp"
#include <cstdint>
#include <string>
#include <string_view>

namespace Storage {

    class ISpaceProvider {
    public:
        virtual ~ISpaceProvider() = default;
        virtual bool getSdmcFreeSpace(uint64_t& outFreeBytes) const = 0;
        virtual bool getMountedSaveFreeSpace(uint64_t& outFreeBytes) const = 0;
    };

    class HorizonSpaceProvider : public ISpaceProvider {
    public:
        explicit HorizonSpaceProvider(std::string sdmcProbePath = ".")
            : m_sdmcProbePath(std::move(sdmcProbePath)) {}

        bool getSdmcFreeSpace(uint64_t& outFreeBytes) const override;
        bool getMountedSaveFreeSpace(uint64_t& outFreeBytes) const override;

    private:
        std::string m_sdmcProbePath;
    };

    struct RestoreSpaceBudgetInput {
        uint64_t sdmcFreeBytes = 0;
        uint64_t saveFreeBytes = 0;
        uint64_t rollbackBackupBytes = 0;
        uint64_t tempZipBytes = 0;
        uint64_t requiredUncompressedBytes = 0;
        uint64_t currentReplaceableSaveBytes = 0;
        uint64_t sdmcSafetyMarginBytes = 4ULL * 1024ULL * 1024ULL;
        uint64_t saveSafetyMarginBytes = 256ULL * 1024ULL;
    };

    struct SpaceBudgetResult {
        bool ok = false;
        std::string errorMessage;
        uint64_t sdmcRequiredBytes = 0;
        uint64_t saveRequiredBytes = 0;
        uint64_t saveEffectiveAvailableBytes = 0;
    };

    SpaceBudgetResult evaluateRestoreSpaceBudget(const RestoreSpaceBudgetInput& input);

    uint64_t calculateDirectorySizeBytes(std::string_view dirPath);

    bool preflightRestoreSpaceCheck(
        std::string_view zipPath,
        std::string_view targetSaveDir,
        const ISpaceProvider& provider,
        std::string& outError,
        uint64_t sdmcSafetyMarginBytes = 4ULL * 1024ULL * 1024ULL,
        uint64_t saveSafetyMarginBytes = 256ULL * 1024ULL
    );

    std::string formatBytesHuman(uint64_t bytes);

} // namespace Storage
