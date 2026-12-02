#pragma once
#include "common.hpp"
#include <cstring>
#include <string>
#include <vector>

// State tracker for mocked Horizon OS fsdev services
struct FsDevMockState {
    bool saveMounted = false;
    bool writeMode = false;
    u64 mountedTitleId = 0;
    AccountUid mountedUid{};
    int commitCallCount = 0;
    int unmountCallCount = 0;
    bool simulateCommitFailure = false;
    bool simulateMountFailure = false;

    void reset() {
        saveMounted = false;
        writeMode = false;
        mountedTitleId = 0;
        mountedUid = {};
        commitCallCount = 0;
        unmountCallCount = 0;
        simulateCommitFailure = false;
        simulateMountFailure = false;
    }
};

inline FsDevMockState& getFsDevMock() {
    static FsDevMockState s_state;
    return s_state;
}

inline Result fsdevMountSaveData(const char* name, u64 titleId, AccountUid uid) {
    (void)name;
    auto& mock = getFsDevMock();
    if (mock.simulateMountFailure) return 0x202;
    mock.saveMounted = true;
    mock.writeMode = true;
    mock.mountedTitleId = titleId;
    mock.mountedUid = uid;
    return 0;
}

inline Result fsdevMountDeviceSaveData(const char* name, u64 titleId) {
    (void)name;
    auto& mock = getFsDevMock();
    if (mock.simulateMountFailure) return 0x202;
    mock.saveMounted = true;
    mock.writeMode = true;
    mock.mountedTitleId = titleId;
    return 0;
}

inline Result fsdevCommitDevice(const char* name) {
    (void)name;
    auto& mock = getFsDevMock();
    mock.commitCallCount++;
    if (mock.simulateCommitFailure) return 0x404;
    return 0;
}

inline Result fsdevUnmountDevice(const char* name) {
    (void)name;
    auto& mock = getFsDevMock();
    mock.unmountCallCount++;
    mock.saveMounted = false;
    return 0;
}
