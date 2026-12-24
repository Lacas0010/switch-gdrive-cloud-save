#include "save_fs.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace Storage {

    namespace {
        std::mutex s_mountMutex;
        ISaveFileSystem* s_override = nullptr;

#ifdef __SWITCH__
        constexpr const char* kDevice = "save";
        constexpr u32 kResultPathNotFound = 0x202;     // 2002-0001
        constexpr u32 kResultTargetNotFound = 0x7D402; // 2002-1002

        class HorizonSaveFileSystem final : public ISaveFileSystem {
        public:
            bool enumerate(std::vector<SaveRef>& out) override {
                out.clear();
                FsSaveDataInfoReader reader;
                if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_User))) return false;
                auto guard = Core::makeScopeGuard([&reader]() { fsSaveDataInfoReaderClose(&reader); });

                auto buf = std::make_unique<FsSaveDataInfo[]>(kReadBatch);
                while (true) {
                    s64 count = 0;
                    if (R_FAILED(fsSaveDataInfoReaderRead(&reader, buf.get(), kReadBatch, &count))) return false;
                    if (count <= 0) return true;
                    for (s64 i = 0; i < count; ++i) {
                        const FsSaveDataInfo& info = buf[static_cast<size_t>(i)];
                        SaveRef ref;
                        if (info.save_data_type == FsSaveDataType_Account) {
                            ref.key.kind = SaveKind::ACCOUNT;
                            ref.key.uid = info.uid;
                        } else if (info.save_data_type == FsSaveDataType_Device) {
                            ref.key.kind = SaveKind::DEVICE;
                        } else {
                            continue;
                        }
                        ref.key.titleId = info.application_id;
                        ref.saveId = info.save_data_id;
                        ref.sizeBytes = info.size;
                        out.push_back(ref);
                    }
                }
            }

            bool readProperties(const SaveKey& key, SaveProperties& out) override {
                std::vector<SaveRef> all;
                if (!enumerate(all)) return false;
                for (const auto& ref : all) {
                    if (ref.key.titleId != key.titleId || ref.key.kind != key.kind) continue;
                    if (key.kind == SaveKind::ACCOUNT &&
                        (ref.key.uid.uid[0] != key.uid.uid[0] || ref.key.uid.uid[1] != key.uid.uid[1])) continue;

                    auto extra = std::make_unique<FsSaveDataExtraData>();
                    std::memset(extra.get(), 0, sizeof(FsSaveDataExtraData));
                    if (R_FAILED(fsReadSaveDataFileSystemExtraDataBySaveDataSpaceId(
                            extra.get(), sizeof(FsSaveDataExtraData), FsSaveDataSpaceId_User, ref.saveId))) {
                        return false;
                    }
                    out.lastCommitTime = static_cast<std::time_t>(extra->timestamp);
                    out.commitId = extra->commit_id;
                    out.journalBytes = static_cast<uint64_t>(std::max<s64>(0, extra->journal_size));
                    return true;
                }
                return false;
            }

            SaveMountStatus mount(const SaveKey& key, bool readOnly, u32& outError) override {
                fsdevUnmountDevice(kDevice);
                Result rc = mountOnce(key, readOnly);
                outError = rc;
                if (R_SUCCEEDED(rc)) return SaveMountStatus::OK;
                return (rc == kResultPathNotFound || rc == kResultTargetNotFound)
                    ? SaveMountStatus::NOT_FOUND
                    : SaveMountStatus::FAILED;
            }

            bool create(const SaveKey& key, u32& outError) override {
                auto ctrl = std::make_unique<NsApplicationControlData>();
                std::memset(ctrl.get(), 0, sizeof(NsApplicationControlData));
                u64 outSize = 0;
                Result rc = nsGetApplicationControlData(
                    NsApplicationControlSource_Storage, key.titleId, ctrl.get(), sizeof(NsApplicationControlData), &outSize);
                outError = rc;
                // Sem os tamanhos oficiais do jogo não há como criar um save que ele aceite
                if (R_FAILED(rc) || outSize < sizeof(NacpStruct)) return false;

                const bool device = (key.kind == SaveKind::DEVICE);
                const u64 dataSize = device ? ctrl->nacp.device_save_data_size : ctrl->nacp.user_account_save_data_size;
                const u64 journal = device ? ctrl->nacp.device_save_data_journal_size : ctrl->nacp.user_account_save_data_journal_size;
                if (dataSize == 0U || journal == 0U) return false;

                FsSaveDataAttribute attr{};
                attr.application_id = key.titleId;
                if (!device) attr.uid = key.uid;
                attr.save_data_type = device ? FsSaveDataType_Device : FsSaveDataType_Account;

                FsSaveDataCreationInfo info{};
                info.save_data_size = static_cast<s64>(dataSize);
                info.journal_size = static_cast<s64>(journal);
                info.available_size = 0x4000;
                info.owner_id = ctrl->nacp.save_data_owner_id != 0U ? ctrl->nacp.save_data_owner_id : key.titleId;
                info.save_data_space_id = FsSaveDataSpaceId_User;

                FsSaveDataMetaInfo meta{};
                if (!device) {
                    meta.size = 0x40060;
                    meta.type = FsSaveDataMetaType_Thumbnail;
                }
                rc = fsCreateSaveDataFileSystem(&attr, &info, &meta);
                outError = rc;
                return R_SUCCEEDED(rc);
            }

            bool commit() override { return R_SUCCEEDED(fsdevCommitDevice(kDevice)); }
            void unmount() override { fsdevUnmountDevice(kDevice); }
            std::string rootPath() const override { return "save:/"; }

            bool freeSpace(uint64_t& outBytes) const override {
                outBytes = 0;
                FsFileSystem* fs = fsdevGetDeviceFileSystem(kDevice);
                s64 freeBytes = 0;
                if (!fs || R_FAILED(fsFsGetFreeSpace(fs, "/", &freeBytes))) return false;
                outBytes = static_cast<uint64_t>(std::max<s64>(0, freeBytes));
                return true;
            }

        private:
            static constexpr s64 kReadBatch = 32;

            static Result mountOnce(const SaveKey& key, bool readOnly) {
                if (key.kind == SaveKind::ACCOUNT) {
                    return readOnly ? fsdevMountSaveDataReadOnly(kDevice, key.titleId, key.uid)
                                    : fsdevMountSaveData(kDevice, key.titleId, key.uid);
                }
                if (!readOnly) return fsdevMountDeviceSaveData(kDevice, key.titleId);

                FsSaveDataAttribute attr{};
                attr.application_id = key.titleId;
                attr.save_data_type = FsSaveDataType_Device;
                FsFileSystem fs;
                Result rc = fsOpenReadOnlySaveDataFileSystem(&fs, FsSaveDataSpaceId_User, &attr);
                if (R_FAILED(rc)) return rc;
                // fsdevMountDevice assume a posse de fs mesmo quando falha
                return fsdevMountDevice(kDevice, fs) == -1 ? static_cast<Result>(MAKERESULT(Module_Libnx, LibnxError_OutOfMemory)) : 0;
            }
        };
        using DefaultSaveFileSystem = HorizonSaveFileSystem;
#else
        // Fora do console não existem saves: toda operação falha em vez de simular sucesso
        class NullSaveFileSystem final : public ISaveFileSystem {
        public:
            bool enumerate(std::vector<SaveRef>& out) override { out.clear(); return false; }
            bool readProperties(const SaveKey&, SaveProperties&) override { return false; }
            SaveMountStatus mount(const SaveKey&, bool, u32&) override { return SaveMountStatus::FAILED; }
            bool create(const SaveKey&, u32&) override { return false; }
            bool commit() override { return false; }
            void unmount() override {}
            std::string rootPath() const override { return ""; }
            bool freeSpace(uint64_t& outBytes) const override { outBytes = 0; return false; }
        };
        using DefaultSaveFileSystem = NullSaveFileSystem;
#endif
    } // namespace

    std::string formatUid(const AccountUid& uid) {
        char buf[33];
        std::snprintf(buf, sizeof(buf), "%016llX%016llX",
                      static_cast<unsigned long long>(uid.uid[0]), static_cast<unsigned long long>(uid.uid[1]));
        return buf;
    }

    std::string ownerTag(const SaveKey& key) {
        return key.kind == SaveKind::DEVICE ? std::string(kDeviceOwner) : formatUid(key.uid);
    }

    ISaveFileSystem& saveFileSystem() {
        static DefaultSaveFileSystem s_default;
        return s_override ? *s_override : s_default;
    }

    void setSaveFileSystem(ISaveFileSystem* fs) noexcept { s_override = fs; }

    ScopedSave::ScopedSave(const SaveKey& key, SaveAccess access)
        : m_lock(s_mountMutex),
          m_key(key),
          m_readOnly(access == SaveAccess::READ_ONLY),
          m_status(SaveMountStatus::FAILED),
          m_error(0) {
        if (key.titleId == 0U) return;

        ISaveFileSystem& fs = saveFileSystem();
        m_status = fs.mount(m_key, m_readOnly, m_error);
        if (m_status == SaveMountStatus::NOT_FOUND && access == SaveAccess::READ_WRITE_CREATE) {
            u32 createError = 0;
            if (fs.create(m_key, createError)) {
                m_status = fs.mount(m_key, false, m_error);
            } else if (createError != 0U) {
                m_error = createError;
            }
        }
    }

    ScopedSave::~ScopedSave() {
        if (isMounted()) saveFileSystem().unmount();
    }

    std::string ScopedSave::root() const {
        return isMounted() ? saveFileSystem().rootPath() : std::string();
    }

    bool ScopedSave::commit() {
        return isMounted() && !m_readOnly && saveFileSystem().commit();
    }

    bool ScopedSave::discardChanges() {
        if (!isMounted()) return false;
        ISaveFileSystem& fs = saveFileSystem();
        fs.unmount();
        m_status = fs.mount(m_key, m_readOnly, m_error);
        return isMounted();
    }

} // namespace Storage
