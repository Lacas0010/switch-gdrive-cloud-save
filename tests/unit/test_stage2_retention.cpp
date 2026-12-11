#include "catch.hpp"
#include "../../src/core/sync_intelligence.hpp"
#include "../../src/network/drive_client.hpp"
#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace {

    constexpr std::time_t utcTimestamp(int y, unsigned m, unsigned d, int hour = 12) noexcept {
        y -= (m <= 2U) ? 1 : 0;
        const int era = (y >= 0 ? y : y - 399) / 400;
        const unsigned yoe = static_cast<unsigned>(y - era * 400);
        const int mAdj = static_cast<int>(m) + (m > 2U ? -3 : 9);
        const unsigned doy = (153U * static_cast<unsigned>(mAdj) + 2U) / 5U + d - 1U;
        const unsigned doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
        const long long days = static_cast<long long>(era) * 146097LL + static_cast<long long>(doe) - 719468LL;
        return static_cast<std::time_t>(days * 86400LL + static_cast<long long>(hour) * 3600LL);
    }

    Network::DriveSnapshotVersion makeSnap(
        const std::string& id,
        std::time_t ts,
        u64 titleId = 0x0100F2C0115B6000ULL,
        const std::string& customName = ""
    ) {
        Network::DriveSnapshotVersion v;
        v.fileId = id;
        v.titleId = titleId;
        v.accountUid = "ACC1";
        v.timestampUtc = ts;
        v.crc32 = 0x11223344U;
        if (!customName.empty()) {
            v.fileName = customName;
        } else {
            char buf[128];
            std::snprintf(buf, sizeof(buf), "%016llX_ACC1_%lld_11223344.zip",
                          static_cast<unsigned long long>(titleId),
                          static_cast<long long>(ts));
            v.fileName = buf;
        }
        return v;
    }

} // namespace

TEST_CASE("RetentionPolicy - Calculo Deterministico de Semana ISO-8601 UTC", "[stage2][isoweek]") {
    REQUIRE(Core::computeIsoWeekKey(0) == "0000-W00");
    REQUIRE(Core::computeIsoWeekKey(utcTimestamp(2025, 12, 29)) == "2026-W01");
    REQUIRE(Core::computeIsoWeekKey(utcTimestamp(2026, 1, 4)) == "2026-W01");
    REQUIRE(Core::computeIsoWeekKey(utcTimestamp(2026, 1, 5)) == "2026-W02");
    REQUIRE(Core::computeIsoWeekKey(utcTimestamp(2026, 12, 31)) == "2026-W53");
}

TEST_CASE("RetentionPolicy - Top 5 Recentes + 8 Semanas ISO e Travas de Seguranca", "[stage2][retention]") {
    SECTION("Historico complexo de 12 semanas preserva top 5 e 8 snapshots semanais") {
        std::vector<Network::DriveSnapshotVersion> snaps;
        // Cria 3 snapshots por semana durante 12 semanas consecutivas (36 snapshots)
        // Segunda-feira 2026-09-14 + i * 7 dias
        std::time_t weekStart = utcTimestamp(2026, 9, 14, 10);
        for (int w = 0; w < 12; ++w) {
            std::time_t baseW = weekStart + static_cast<std::time_t>(w) * 7LL * 86400LL;
            snaps.push_back(makeSnap("w" + std::to_string(w) + "_d0", baseW));
            snaps.push_back(makeSnap("w" + std::to_string(w) + "_d2", baseW + 2LL * 86400LL));
            snaps.push_back(makeSnap("w" + std::to_string(w) + "_d4", baseW + 4LL * 86400LL));
        }
        // Inclui arquivo raiz protegido no mesmo listado
        snaps.push_back(makeSnap("root_file_id", weekStart, 0x0100F2C0115B6000ULL, "save_0100F2C0115B6000.zip"));

        Core::RetentionPolicy policy;
        policy.keepRecentCount = 5;
        policy.keepWeeklyCount = 8;
        policy.uploadSucceeded = true;

        auto plan = Core::planSnapshotRetention(snaps, policy, "root_file_id", "w11_d4");
        REQUIRE_FALSE(plan.abortedDueToUploadFailure);

        // Top 5: w11_d4, w11_d2, w11_d0 (semana W50), w10_d4, w10_d2 (semana W49) -> 5 recent_top5
        // Semanas distintas restantes fora top 5: W48(w9_d4), W47(w8_d4), W46(w7_d4), W45(w6_d4),
        // W44(w5_d4), W43(w4_d4), W42(w3_d4), W41(w2_d4) -> 8 weekly_snapshot
        // Total mantido = 1 (root) + 5 (recent) + 8 (weekly) = 14
        // Total removido = 36 - 13 = 23
        REQUIRE(plan.kept.size() == 14U);
        REQUIRE(plan.toRemove.size() == 23U);

        std::set<std::string> keptIds;
        int recentCnt = 0;
        int weeklyCnt = 0;
        int rootCnt = 0;
        for (const auto& d : plan.kept) {
            keptIds.insert(d.fileId);
            if (d.rule == "recent_top5") ++recentCnt;
            else if (d.rule == "weekly_snapshot") ++weeklyCnt;
            else if (d.rule == "protected_root") ++rootCnt;
        }
        REQUIRE(rootCnt == 1);
        REQUIRE(recentCnt == 5);
        REQUIRE(weeklyCnt == 8);

        REQUIRE(keptIds.count("root_file_id") == 1U);
        REQUIRE(keptIds.count("w11_d4") == 1U);
        REQUIRE(keptIds.count("w10_d2") == 1U);
        REQUIRE(keptIds.count("w9_d4") == 1U);
        REQUIRE(keptIds.count("w2_d4") == 1U);
        // Semana w1 e w0 excedem limite de 8 semanas -> removidas
        REQUIRE(keptIds.count("w1_d4") == 0U);
        REQUIRE(keptIds.count("w0_d4") == 0U);
        // Versao intermediaria da semana 10 (w10_d0) nao esta no top 5 nem eh a mais nova da W49 -> removida
        REQUIRE(keptIds.count("w10_d0") == 0U);
    }

    SECTION("Jogo com menos de 5 backups preserva todos os arquivos") {
        std::vector<Network::DriveSnapshotVersion> snaps = {
            makeSnap("s1", utcTimestamp(2026, 11, 1)),
            makeSnap("s2", utcTimestamp(2026, 11, 2)),
            makeSnap("s3", utcTimestamp(2026, 11, 3)),
        };
        Core::RetentionPolicy policy;
        auto plan = Core::planSnapshotRetention(snaps, policy, "", "s3");
        REQUIRE(plan.kept.size() == 3U);
        REQUIRE(plan.toRemove.empty());
    }

    SECTION("Garantia absoluta: nunca remove o ultimo backup restante") {
        std::vector<Network::DriveSnapshotVersion> snaps = {
            makeSnap("only_one", utcTimestamp(2026, 11, 1)),
        };
        Core::RetentionPolicy policy;
        policy.keepRecentCount = 0;
        policy.keepWeeklyCount = 0;
        auto plan = Core::planSnapshotRetention(snaps, policy);
        REQUIRE(plan.kept.size() == 1U);
        REQUIRE(plan.kept[0].fileId == "only_one");
        REQUIRE(plan.kept[0].rule == "last_remaining_guard");
        REQUIRE(plan.toRemove.empty());
    }

    SECTION("Trava de falha no upload: nenhum backup eh removido se uploadSucceeded == false") {
        std::vector<Network::DriveSnapshotVersion> snaps;
        for (int i = 0; i < 12; ++i) {
            snaps.push_back(makeSnap("f" + std::to_string(i), utcTimestamp(2026, 10, 1 + i)));
        }
        Core::RetentionPolicy policy;
        policy.uploadSucceeded = false;
        auto plan = Core::planSnapshotRetention(snaps, policy);
        REQUIRE(plan.abortedDueToUploadFailure);
        REQUIRE(plan.kept.size() == 12U);
        REQUIRE(plan.toRemove.empty());
    }
}

TEST_CASE("DriveClient - Parsing de nextPageToken em Respostas Paginadas", "[stage2][pagination]") {
    REQUIRE(Network::DriveClient::extractNextPageToken(R"({"nextPageToken": "page_abc_2", "files": []})") == "page_abc_2");
    REQUIRE(Network::DriveClient::extractNextPageToken(R"({"files": [], "nextPageToken": null})") == "");
    REQUIRE(Network::DriveClient::extractNextPageToken(R"({"files": []})") == "");
}
