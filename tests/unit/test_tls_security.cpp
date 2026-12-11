#include "catch.hpp"
#include "../../src/network/curl_session.hpp"
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {
    void writeNonEmptyFile(const fs::path& p, const std::string& data) {
        fs::create_directories(p.parent_path());
        FILE* fp = std::fopen(p.string().c_str(), "wb");
        REQUIRE(fp != nullptr);
        if (!data.empty()) {
            REQUIRE(std::fwrite(data.data(), 1, data.size(), fp) == data.size());
        }
        std::fclose(fp);
    }

    struct RecordedTlsOptions {
        std::string caInfo;
        bool caInfoCalled = false;
        std::vector<long> verifyPeerValues;
        std::vector<long> verifyHostValues;
    };

    Network::TlsOptionSink makeRecorder(RecordedTlsOptions& rec) {
        Network::TlsOptionSink sink;
        sink.setCaInfo = [&rec](const char* path) {
            rec.caInfoCalled = true;
            rec.caInfo = path ? path : "";
        };
        sink.setVerifyPeer = [&rec](long v) {
            rec.verifyPeerValues.push_back(v);
        };
        sink.setVerifyHost = [&rec](long v) {
            rec.verifyHostValues.push_back(v);
        };
        return sink;
    }
} // namespace

TEST_CASE("TLS Security - Bundle CA Valido Configura VERIFYPEER=1, VERIFYHOST=2 e CAINFO", "[security][tls]") {
    fs::path root = fs::path("tests_tmp_tls");
    fs::remove_all(root);
    fs::create_directories(root);

    fs::path sdCa = root / "sd_cacert.pem";
    fs::path emptySdCa = root / "empty_cacert.pem";
    fs::path romfsCa = root / "romfs_cacert.pem";

    writeNonEmptyFile(emptySdCa, "");
    writeNonEmptyFile(romfsCa, "-----BEGIN CERTIFICATE-----\nMIIB_ROMFS\n-----END CERTIFICATE-----\n");

    SECTION("Arquivo de 0 bytes no SD cai para bundle valido do romfs") {
        auto tls = Network::resolveTlsConfig({emptySdCa.string(), romfsCa.string()}, true);
        REQUIRE(tls.ok);
        REQUIRE(tls.verifyPeer);
        REQUIRE(tls.verifyHost == 2L);
        REQUIRE(tls.caBundlePath == romfsCa.string());

        RecordedTlsOptions rec;
        std::string err;
        REQUIRE(Network::applyTlsPolicy(tls, makeRecorder(rec), &err));
        REQUIRE(err.empty());
        REQUIRE(rec.caInfoCalled);
        REQUIRE(rec.caInfo == romfsCa.string());
        REQUIRE(rec.verifyPeerValues == std::vector<long>{1L});
        REQUIRE(rec.verifyHostValues == std::vector<long>{2L});
    }

    SECTION("Override valido no SD tem prioridade sobre bundle do romfs") {
        writeNonEmptyFile(sdCa, "-----BEGIN CERTIFICATE-----\nMIIB_SD_OVERRIDE\n-----END CERTIFICATE-----\n");

        auto tls = Network::resolveTlsConfig({sdCa.string(), romfsCa.string()}, true);
        REQUIRE(tls.ok);
        REQUIRE(tls.caBundlePath == sdCa.string());

        RecordedTlsOptions rec;
        std::string err;
        REQUIRE(Network::applyTlsPolicy(tls, makeRecorder(rec), &err));
        REQUIRE(rec.caInfo == sdCa.string());
        REQUIRE(rec.verifyPeerValues == std::vector<long>{1L});
        REQUIRE(rec.verifyHostValues == std::vector<long>{2L});
    }

    SECTION("Ordem padrao de busca no Switch inclui fallback em romfs:/cacert.pem") {
        auto paths = Network::defaultCaBundleSearchPaths();
        REQUIRE_FALSE(paths.empty());
        REQUIRE(paths.back() == "romfs:/cacert.pem");
    }

    SECTION("Bundle oficial Mozilla esta presente no diretorio gui/romfs para embutir no .nro") {
        fs::path bundledCa = fs::path("gui") / "romfs" / "cacert.pem";
        REQUIRE(fs::exists(bundledCa));
        REQUIRE(fs::file_size(bundledCa) > 50000ULL);
    }

    fs::remove_all(root);
}

TEST_CASE("TLS Security - Modo Fail-Closed sem CA Bundle Nunca Desativa VERIFYPEER/VERIFYHOST", "[security][tls][failclosed]") {
    fs::path root = fs::path("tests_tmp_tls");
    fs::remove_all(root);
    fs::create_directories(root);

    fs::path missingCa = root / "missing_cacert.pem";
    fs::path emptyCa = root / "empty_cacert.pem";
    writeNonEmptyFile(emptyCa, "");

    SECTION("Switch fail-closed aborta quando nenhum bundle CA valido existe") {
        auto tls = Network::resolveTlsConfig({missingCa.string(), emptyCa.string()}, true);
        REQUIRE_FALSE(tls.ok);
        REQUIRE(tls.verifyPeer);
        REQUIRE(tls.verifyHost == 2L);
        REQUIRE_FALSE(tls.errorMessage.empty());

        RecordedTlsOptions rec;
        std::string err;
        REQUIRE_FALSE(Network::applyTlsPolicy(tls, makeRecorder(rec), &err));
        REQUIRE_FALSE(err.empty());
        REQUIRE_FALSE(rec.caInfoCalled);
        REQUIRE(rec.verifyPeerValues == std::vector<long>{1L});
        REQUIRE(rec.verifyHostValues == std::vector<long>{2L});
    }

    SECTION("Desktop sem bundle explicito usa store do sistema mantendo VERIFYPEER=1 e VERIFYHOST=2") {
        auto tls = Network::resolveTlsConfig({missingCa.string()}, false);
        REQUIRE(tls.ok);
        REQUIRE(tls.usesSystemStore);
        REQUIRE(tls.caBundlePath.empty());

        RecordedTlsOptions rec;
        std::string err;
        REQUIRE(Network::applyTlsPolicy(tls, makeRecorder(rec), &err));
        REQUIRE(err.empty());
        REQUIRE_FALSE(rec.caInfoCalled);
        REQUIRE(rec.verifyPeerValues == std::vector<long>{1L});
        REQUIRE(rec.verifyHostValues == std::vector<long>{2L});
    }

    fs::remove_all(root);
}
