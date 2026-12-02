#include "catch.hpp"
#include "network/resumable_upload.hpp"
#include "storage/zip_util.hpp"
#include <atomic>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <direct.h>
#define MKDIR_RU(p) _mkdir(p)
#else
#include <sys/stat.h>
#define MKDIR_RU(p) mkdir(p, 0777)
#endif

namespace {

    class MockResumableTransport final : public Network::IResumableTransport {
    public:
        struct ChunkStep {
            long status = 308;
            bool networkError = false;
            size_t ackCount = 0; // 0 = aceita len inteiro se status==308, ou parcial se > 0
            std::string body;
        };

        std::vector<ChunkStep> scriptedChunkResponses;
        std::vector<Network::ResumableHttpResponse> scriptedProbes;
        std::vector<int> sleepCallsMs;
        std::string assembledBytes;
        size_t chunkCallIdx = 0;
        size_t probeCallIdx = 0;
        int initCalls = 0;
        bool failInit = false;
        std::atomic<bool>* cancelAfterChunk = nullptr;
        size_t cancelTriggerCall = 9999;

        Network::ResumableHttpResponse initiateSession(
            const Network::ResumableInitRequest&,
            const std::atomic<bool>*
        ) override {
            ++initCalls;
            Network::ResumableHttpResponse resp;
            if (failInit) {
                resp.httpStatus = 500;
                resp.errorText = "Simulated init failure";
                return resp;
            }
            resp.httpStatus = 200;
            resp.rawHeaders = "HTTP/1.1 200 OK\r\nloCaTiOn: https://upload.example.local/sess/abc123\r\n";
            return resp;
        }

        Network::ResumableHttpResponse uploadChunk(
            std::string_view,
            const char* data,
            size_t len,
            uint64_t offset,
            uint64_t totalBytes,
            const std::atomic<bool>* cancelToken
        ) override {
            size_t thisCall = chunkCallIdx++;
            if (cancelAfterChunk && thisCall >= cancelTriggerCall) {
                cancelAfterChunk->store(true, std::memory_order_relaxed);
            }
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                Network::ResumableHttpResponse aborted;
                aborted.aborted = true;
                return aborted;
            }

            ChunkStep step;
            if (thisCall < scriptedChunkResponses.size()) {
                step = scriptedChunkResponses[thisCall];
            } else {
                step.status = (offset + len >= totalBytes) ? 200 : 308;
            }

            Network::ResumableHttpResponse resp;
            resp.httpStatus = step.status;
            resp.networkError = step.networkError;
            resp.body = step.body;

            if (resp.networkError || resp.httpStatus >= 400) {
                return resp;
            }

            size_t accepted = len;
            if (step.status == 308 && step.ackCount > 0 && step.ackCount < len) {
                accepted = step.ackCount;
            }

            if (offset + accepted > assembledBytes.size()) {
                assembledBytes.resize(static_cast<size_t>(offset + accepted), '\0');
            }
            for (size_t i = 0; i < accepted; ++i) {
                assembledBytes[static_cast<size_t>(offset) + i] = data[i];
            }

            uint64_t newSize = offset + accepted;
            if (step.status == 308) {
                if (newSize > 0) {
                    resp.rawHeaders = "HTTP/1.1 308 Resume Incomplete\r\nrAnGe: bytes=0-" +
                                      std::to_string(newSize - 1ULL) + "\r\n";
                }
            } else if (step.status == 200 || step.status == 201) {
                if (resp.body.empty()) {
                    resp.body = "{\"id\": \"resumable_file_id_777\", \"name\": \"save.zip\"}";
                }
            }
            return resp;
        }

        Network::ResumableHttpResponse queryStatus(
            std::string_view,
            uint64_t,
            const std::atomic<bool>*
        ) override {
            if (probeCallIdx < scriptedProbes.size()) {
                return scriptedProbes[probeCallIdx++];
            }
            Network::ResumableHttpResponse resp;
            resp.httpStatus = 308;
            if (!assembledBytes.empty()) {
                resp.rawHeaders = "HTTP/1.1 308 Resume Incomplete\r\nRange: bytes=0-" +
                                  std::to_string(assembledBytes.size() - 1ULL) + "\r\n";
            }
            return resp;
        }

        void sleepBackoffMs(int ms) override {
            sleepCallsMs.push_back(ms);
        }
    };

} // namespace

TEST_CASE("ResumableUpload - Headers e Parsing Case-Insensitive", "[resumable][protocol]") {
    SECTION("buildContentRangeHeader e buildStatusQueryRangeHeader") {
        REQUIRE(Network::ResumableUpload::buildContentRangeHeader(0, 2097151ULL, 5242880ULL) ==
                "Content-Range: bytes 0-2097151/5242880");
        REQUIRE(Network::ResumableUpload::buildContentRangeHeader(2097152ULL, 4194303ULL, 5242880ULL) ==
                "Content-Range: bytes 2097152-4194303/5242880");
        REQUIRE(Network::ResumableUpload::buildContentRangeHeader(4194304ULL, 5242879ULL, 5242880ULL) ==
                "Content-Range: bytes 4194304-5242879/5242880");
        REQUIRE(Network::ResumableUpload::buildStatusQueryRangeHeader(5242880ULL) ==
                "Content-Range: bytes */5242880");
    }

    SECTION("Extracao de headers Location e Range independente de caixa") {
        std::string hdrs =
            "HTTP/1.1 308 Resume Incomplete\r\n"
            "x-guploader-uploadid: AAA\r\n"
            "lOcAtIoN: https://www.googleapis.com/upload/drive/v3/files?upload_id=XYZ\r\n"
            "rAnGe: bytes=0-4194303\r\n";

        REQUIRE(Network::ResumableUpload::extractHeaderCaseInsensitive(hdrs, "Location") ==
                "https://www.googleapis.com/upload/drive/v3/files?upload_id=XYZ");

        std::string range = Network::ResumableUpload::extractHeaderCaseInsensitive(hdrs, "Range");
        uint64_t nextOffset = 0;
        REQUIRE(Network::ResumableUpload::parseRangeAckOffset(range, nextOffset));
        REQUIRE(nextOffset == 4194304ULL);

        uint64_t bad = 99;
        REQUIRE_FALSE(Network::ResumableUpload::parseRangeAckOffset("", bad));
        REQUIRE_FALSE(Network::ResumableUpload::parseRangeAckOffset("bytes=invalid", bad));
    }
}

TEST_CASE("ResumableUpload - Maquina de Estados, Falha no Bloco 2, Ack Parcial e Retomada", "[resumable][state]") {
    std::string dir = "tests_tmp_resumable";
    Storage::ZipUtil::cleanDirectory(dir);
    MKDIR_RU(dir.c_str());

    std::string payloadPath = dir + "/large_payload.bin";
    std::string payload(3500, 'X');
    for (size_t i = 0; i < payload.size(); ++i) {
        payload[i] = static_cast<char>('A' + (i % 26));
    }
    {
        std::ofstream out(payloadPath, std::ios::binary | std::ios::trunc);
        REQUIRE(out.is_open());
        out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    }

    Network::ResumableInitRequest initReq;
    initReq.url = "https://mock.local/upload/drive/v3/files?uploadType=resumable";
    initReq.metadataJson = "{\"name\":\"save_0100.zip\"}";

    SECTION("Recupera de HTTP 503 no chunk 2, trata ack parcial 308 e conclui com 200") {
        MockResumableTransport transport;
        transport.scriptedChunkResponses = {
            {308, false, 0, ""},     // Call 0: bytes 0..1023 -> ack 1024
            {503, false, 0, ""},     // Call 1: chunk 2 falha com 503 -> probe indica offset 1024
            {308, false, 500, ""},   // Call 2: retry chunk 2 recebe ack parcial de 500 bytes (offset -> 1524)
            {308, false, 0, ""},     // Call 3: bytes 1524..2547 -> ack 2548
            {200, false, 0, "{\"id\":\"final_ok_999\"}"} // Call 4: bytes 2548..3499 -> 200 OK!
        };

        std::vector<float> progressValues;
        auto res = Network::ResumableUpload::execute(
            payloadPath,
            initReq,
            transport,
            nullptr,
            [&](float p, size_t, size_t) { progressValues.push_back(p); },
            1024U
        );

        REQUIRE(res.success);
        REQUIRE(res.fileId == "final_ok_999");
        REQUIRE(res.bytesUploaded == 3500ULL);
        REQUIRE(res.retriesPerformed == 1);
        REQUIRE(transport.sleepCallsMs.size() == 1);
        REQUIRE(transport.assembledBytes == payload);
        REQUIRE(progressValues.size() >= 3);
        REQUIRE(progressValues.back() >= 0.99f);
    }

    SECTION("Aborto gracioso por cancelamento no meio da transferencia") {
        MockResumableTransport transport;
        std::atomic<bool> cancelFlag(false);
        transport.cancelAfterChunk = &cancelFlag;
        transport.cancelTriggerCall = 1;

        auto res = Network::ResumableUpload::execute(
            payloadPath,
            initReq,
            transport,
            &cancelFlag,
            nullptr,
            1024U
        );

        REQUIRE_FALSE(res.success);
        REQUIRE(res.errorMessage.find("cancel") != std::string::npos);
    }

    SECTION("Esgotamento de retries falha explicitamente") {
        MockResumableTransport transport;
        transport.scriptedChunkResponses = {
            {503, false, 0, ""},
            {503, false, 0, ""},
            {503, false, 0, ""},
            {503, false, 0, ""}
        };

        auto res = Network::ResumableUpload::execute(
            payloadPath,
            initReq,
            transport,
            nullptr,
            nullptr,
            1024U
        );

        REQUIRE_FALSE(res.success);
        REQUIRE(res.retriesPerformed == Network::kResumableMaxRetriesPerChunk);
    }

    Storage::ZipUtil::cleanDirectory(dir);
}
