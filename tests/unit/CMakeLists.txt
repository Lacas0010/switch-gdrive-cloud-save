cmake_minimum_required(VERSION 3.14)
project(GDriveSyncUnitTests CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(ZLIB REQUIRED)

add_executable(run_unit_tests
    test_main.cpp
    test_timestamp.cpp
    test_crc32_zip.cpp
    test_sync_decision.cpp
    test_rollback.cpp
    test_updater.cpp
    test_zip_slip.cpp
    test_tls_security.cpp
    test_safety_guards.cpp
    test_resumable_upload.cpp
    test_sync_intelligence.cpp
    test_stage1_dedup_integrity.cpp
    test_stage2_retention.cpp
    test_stage3_title_resolver.cpp
    test_optimizations.cpp
    ../../src/core/safety_guards.cpp
    ../../src/core/sync_intelligence.cpp
    ../../src/storage/save_manager.cpp
    ../../src/storage/sha256.cpp
    ../../src/storage/space_guard.cpp
    ../../src/storage/sync_manifest.cpp
    ../../src/storage/zip_util.cpp
    ../../src/network/curl_session.cpp
    ../../src/network/drive_client.cpp
    ../../src/network/resumable_upload.cpp
    ../../src/network/updater.cpp
    ../../src/ui/font_renderer.cpp
    ../../src/utils/log.cpp
    ../../src/utils/time_util.cpp
    ../../src/utils/title_resolver.cpp
)

target_compile_definitions(run_unit_tests PRIVATE UPDATER_NO_CURL TITLE_RESOLVER_NO_CURL)
target_include_directories(run_unit_tests PRIVATE . ../../src ../stubs ${ZLIB_INCLUDE_DIRS})
target_link_libraries(run_unit_tests PRIVATE ZLIB::ZLIB)

enable_testing()
add_test(NAME AllUnitTests COMMAND run_unit_tests)
