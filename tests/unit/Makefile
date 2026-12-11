CXX ?= g++
CXXFLAGS ?= -std=gnu++20 -O2 -Wall -Wextra -Wpedantic -Wconversion -Wshadow -fno-rtti -fno-exceptions -Werror -Werror=format-truncation -DUPDATER_NO_CURL -DTITLE_RESOLVER_NO_CURL -I../../src -I../stubs -I.
LDFLAGS ?= -lz

SRCS = \
	test_main.cpp \
	test_timestamp.cpp \
	test_crc32_zip.cpp \
	test_sync_decision.cpp \
	test_rollback.cpp \
	test_updater.cpp \
	test_zip_slip.cpp \
	test_tls_security.cpp \
	test_safety_guards.cpp \
	test_resumable_upload.cpp \
	test_sync_intelligence.cpp \
	test_stage1_dedup_integrity.cpp \
	test_stage2_retention.cpp \
	test_stage3_title_resolver.cpp \
	test_optimizations.cpp \
	../../src/core/safety_guards.cpp \
	../../src/core/sync_intelligence.cpp \
	../../src/storage/save_manager.cpp \
	../../src/storage/sha256.cpp \
	../../src/storage/space_guard.cpp \
	../../src/storage/sync_manifest.cpp \
	../../src/storage/zip_util.cpp \
	../../src/network/curl_session.cpp \
	../../src/network/drive_client.cpp \
	../../src/network/resumable_upload.cpp \
	../../src/network/updater.cpp \
	../../src/ui/font_renderer.cpp \
	../../src/utils/log.cpp \
	../../src/utils/time_util.cpp \
	../../src/utils/title_resolver.cpp

OBJS = $(SRCS:.cpp=.o)
TARGET = run_unit_tests

all: $(TARGET)
	./$(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) -o $(TARGET) $(LDFLAGS)

%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)
	rm -rf tests_tmp_*
