#include "resumable_upload.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

namespace Network {

    namespace {
        bool iequalsAscii(std::string_view a, std::string_view b) noexcept {
            if (a.size() != b.size()) return false;
            for (size_t i = 0; i < a.size(); ++i) {
                int ca = std::tolower(static_cast<unsigned char>(a[i]));
                int cb = std::tolower(static_cast<unsigned char>(b[i]));
                if (ca != cb) return false;
            }
            return true;
        }

        std::string_view trimView(std::string_view s) noexcept {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) {
                s.remove_prefix(1);
            }
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
                s.remove_suffix(1);
            }
            return s;
        }

        bool isRetryableStatus(long code) noexcept {
            return (code == 408 || code == 429 || (code >= 500 && code <= 599));
        }

        bool isSuccessStatus(long code) noexcept {
            return (code == 200 || code == 201);
        }
    } // namespace

    std::string ResumableUpload::buildContentRangeHeader(uint64_t start, uint64_t endInclusive, uint64_t totalSize) {
        char buf[96];
        std::snprintf(
            buf,
            sizeof(buf),
            "Content-Range: bytes %llu-%llu/%llu",
            static_cast<unsigned long long>(start),
            static_cast<unsigned long long>(endInclusive),
            static_cast<unsigned long long>(totalSize)
        );
        return std::string(buf);
    }

    std::string ResumableUpload::buildStatusQueryRangeHeader(uint64_t totalSize) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Content-Range: bytes */%llu", static_cast<unsigned long long>(totalSize));
        return std::string(buf);
    }

    std::string ResumableUpload::extractHeaderCaseInsensitive(std::string_view rawHeaders, std::string_view headerName) {
        std::string lastValue;
        size_t pos = 0;
        while (pos < rawHeaders.size()) {
            size_t nl = rawHeaders.find('\n', pos);
            std::string_view line = (nl == std::string_view::npos)
                ? rawHeaders.substr(pos)
                : rawHeaders.substr(pos, nl - pos);
            pos = (nl == std::string_view::npos) ? rawHeaders.size() : (nl + 1);

            line = trimView(line);
            if (line.empty()) continue;

            size_t colon = line.find(':');
            if (colon == std::string_view::npos) continue;

            std::string_view name = trimView(line.substr(0, colon));
            if (iequalsAscii(name, headerName)) {
                lastValue = std::string(trimView(line.substr(colon + 1)));
            }
        }
        return lastValue;
    }

    bool ResumableUpload::parseRangeAckOffset(std::string_view rangeHeader, uint64_t& outNextOffset) noexcept {
        std::string_view s = trimView(rangeHeader);
        if (s.empty()) return false;

        // Suporta formatos "bytes=0-12345" ou "0-12345" (case-insensitive)
        constexpr std::string_view kPrefix = "bytes=";
        if (s.size() >= kPrefix.size() && iequalsAscii(s.substr(0, kPrefix.size()), kPrefix)) {
            s.remove_prefix(kPrefix.size());
        } else {
            size_t eq = s.find('=');
            if (eq != std::string_view::npos) {
                s.remove_prefix(eq + 1);
            }
        }
        s = trimView(s);

        size_t dash = s.find('-');
        if (dash == std::string_view::npos || dash + 1 >= s.size()) {
            return false;
        }

        std::string_view startStr = trimView(s.substr(0, dash));
        std::string_view endStr = trimView(s.substr(dash + 1));
        if (startStr.empty() || endStr.empty()) return false;

        for (char c : startStr) {
            if (c < '0' || c > '9') return false;
        }
        uint64_t endVal = 0;
        size_t digits = 0;
        for (char c : endStr) {
            if (c < '0' || c > '9') break;
            endVal = endVal * 10ULL + static_cast<uint64_t>(c - '0');
            ++digits;
        }
        if (digits == 0) return false;

        outNextOffset = endVal + 1ULL;
        return true;
    }

    std::string ResumableUpload::extractJsonStringField(std::string_view json, std::string_view key) {
        std::string pattern = "\"" + std::string(key) + "\"";
        size_t pos = json.find(pattern);
        if (pos == std::string_view::npos) return "";

        size_t colon = json.find(':', pos + pattern.size());
        if (colon == std::string_view::npos) return "";

        size_t start = json.find_first_not_of(" \t\r\n", colon + 1);
        if (start == std::string_view::npos || json[start] != '"') return "";

        size_t end = json.find('"', start + 1);
        if (end == std::string_view::npos) return "";
        return std::string(json.substr(start + 1, end - start - 1));
    }

    ResumableUploadResult ResumableUpload::execute(
        std::string_view filePath,
        const ResumableInitRequest& initReq,
        IResumableTransport& transport,
        const std::atomic<bool>* cancelToken,
        ProgressFn onProgress,
        size_t chunkSizeBytes
    ) {
        ResumableUploadResult result;
        if (chunkSizeBytes == 0) {
            chunkSizeBytes = kResumableChunkSizeBytes;
        }

        std::string fileStr(filePath);
        Core::UniqueFile fp = Core::openFile(fileStr.c_str(), "rb");
        if (!fp) {
            result.errorMessage = "Arquivo ZIP local inacessível para upload resumível.";
            return result;
        }

        if (std::fseek(fp.get(), 0, SEEK_END) != 0) {
            result.errorMessage = "Falha ao determinar tamanho do arquivo para upload resumível.";
            return result;
        }
        long rawLen = std::ftell(fp.get());
        if (rawLen <= 0) {
            result.errorMessage = "Arquivo vazio não suportado no upload resumível.";
            return result;
        }
        std::fseek(fp.get(), 0, SEEK_SET);
        uint64_t totalSize = static_cast<uint64_t>(rawLen);

        ResumableInitRequest effectiveInit = initReq;
        if (effectiveInit.totalBytes == 0) {
            effectiveInit.totalBytes = totalSize;
        }

        // 1. Inicia sessão resumível
        ResumableHttpResponse initResp = transport.initiateSession(effectiveInit, cancelToken);
        if (initResp.aborted || (cancelToken && cancelToken->load(std::memory_order_relaxed))) {
            result.errorMessage = "Upload cancelado.";
            return result;
        }
        if (initResp.networkError || initResp.httpStatus < 200 || initResp.httpStatus >= 300) {
            result.errorMessage = initResp.errorText.empty()
                ? ("Falha ao iniciar sessão resumível (HTTP " + std::to_string(initResp.httpStatus) + ")")
                : initResp.errorText;
            return result;
        }

        result.sessionUri = extractHeaderCaseInsensitive(initResp.rawHeaders, "Location");
        if (result.sessionUri.empty()) {
            result.errorMessage = "Servidor não retornou cabeçalho Location na sessão resumível.";
            return result;
        }

        // 2. Streaming em chunks do disco
        std::vector<char> chunkBuf(std::min<size_t>(chunkSizeBytes, static_cast<size_t>(totalSize)));
        uint64_t offset = 0;
        int consecutiveFailures = 0;

        while (offset < totalSize) {
            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                result.errorMessage = "Upload cancelado.";
                result.bytesUploaded = offset;
                return result;
            }

            size_t toSend = static_cast<size_t>(std::min<uint64_t>(chunkBuf.size(), totalSize - offset));
            if (std::fseek(fp.get(), static_cast<long>(offset), SEEK_SET) != 0) {
                result.errorMessage = "Falha ao posicionar leitura do arquivo no offset.";
                result.bytesUploaded = offset;
                return result;
            }
            size_t bytesRead = std::fread(chunkBuf.data(), 1, toSend, fp.get());
            if (bytesRead != toSend) {
                result.errorMessage = "Falha de leitura do bloco de upload no disco.";
                result.bytesUploaded = offset;
                return result;
            }

            ResumableHttpResponse chunkResp = transport.uploadChunk(
                result.sessionUri,
                chunkBuf.data(),
                bytesRead,
                offset,
                totalSize,
                cancelToken
            );

            if (chunkResp.aborted || (cancelToken && cancelToken->load(std::memory_order_relaxed))) {
                result.errorMessage = "Upload cancelado.";
                result.bytesUploaded = offset;
                return result;
            }

            if (!chunkResp.networkError && isSuccessStatus(chunkResp.httpStatus)) {
                result.success = true;
                result.bytesUploaded = totalSize;
                result.fileId = extractJsonStringField(chunkResp.body, "id");
                if (onProgress) {
                    onProgress(1.0f, static_cast<size_t>(totalSize), static_cast<size_t>(totalSize));
                }
                return result;
            }

            if (!chunkResp.networkError && chunkResp.httpStatus == 308) {
                std::string rangeHdr = extractHeaderCaseInsensitive(chunkResp.rawHeaders, "Range");
                uint64_t nextOffset = offset;
                if (parseRangeAckOffset(rangeHdr, nextOffset) && nextOffset > offset && nextOffset <= totalSize) {
                    offset = nextOffset;
                    consecutiveFailures = 0;
                    if (onProgress) {
                        float frac = static_cast<float>(offset) / static_cast<float>(totalSize);
                        onProgress(frac, static_cast<size_t>(offset), static_cast<size_t>(totalSize));
                    }
                    continue;
                }
            }

            bool canRetry = chunkResp.networkError || isRetryableStatus(chunkResp.httpStatus) || chunkResp.httpStatus == 308;
            if (!canRetry) {
                result.errorMessage = chunkResp.errorText.empty()
                    ? ("Erro HTTP fatal durante upload resumível (" + std::to_string(chunkResp.httpStatus) + ")")
                    : chunkResp.errorText;
                result.bytesUploaded = offset;
                return result;
            }

            if (consecutiveFailures >= kResumableMaxRetriesPerChunk) {
                result.errorMessage = "Limite de tentativas excedido durante upload resumível (HTTP " +
                                      std::to_string(chunkResp.httpStatus) + ").";
                result.bytesUploaded = offset;
                return result;
            }

            int backoffMs = 150 * (1 << consecutiveFailures);
            ++consecutiveFailures;
            ++result.retriesPerformed;
            transport.sleepBackoffMs(backoffMs);

            if (cancelToken && cancelToken->load(std::memory_order_relaxed)) {
                result.errorMessage = "Upload cancelado.";
                result.bytesUploaded = offset;
                return result;
            }

            ResumableHttpResponse probeResp = transport.queryStatus(result.sessionUri, totalSize, cancelToken);
            if (probeResp.aborted || (cancelToken && cancelToken->load(std::memory_order_relaxed))) {
                result.errorMessage = "Upload cancelado.";
                result.bytesUploaded = offset;
                return result;
            }

            if (!probeResp.networkError && isSuccessStatus(probeResp.httpStatus)) {
                result.success = true;
                result.bytesUploaded = totalSize;
                result.fileId = extractJsonStringField(probeResp.body, "id");
                if (onProgress) {
                    onProgress(1.0f, static_cast<size_t>(totalSize), static_cast<size_t>(totalSize));
                }
                return result;
            }

            if (!probeResp.networkError && probeResp.httpStatus == 308) {
                std::string rangeHdr = extractHeaderCaseInsensitive(probeResp.rawHeaders, "Range");
                uint64_t serverOffset = 0;
                if (parseRangeAckOffset(rangeHdr, serverOffset) && serverOffset <= totalSize) {
                    offset = serverOffset;
                    if (onProgress) {
                        float frac = static_cast<float>(offset) / static_cast<float>(totalSize);
                        onProgress(frac, static_cast<size_t>(offset), static_cast<size_t>(totalSize));
                    }
                }
                // Se não há Range na sonda 308, servidor recebeu 0 bytes -> retoma do offset 0 (ou atual)
            } else if (!probeResp.networkError && probeResp.httpStatus >= 400 && !isRetryableStatus(probeResp.httpStatus)) {
                result.errorMessage = "Sessão de upload resumível expirada ou rejeitada (HTTP " +
                                      std::to_string(probeResp.httpStatus) + ").";
                result.bytesUploaded = offset;
                return result;
            }
        }

        result.errorMessage = "Loop de upload resumível encerrado sem confirmação HTTP 200.";
        result.bytesUploaded = offset;
        return result;
    }

} // namespace Network
