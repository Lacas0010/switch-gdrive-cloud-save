#pragma once
#include "../common.hpp"
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace Network {

    using HttpProgressFn = std::function<void(float progress, size_t currentBytes, size_t totalBytes)>;

    struct HttpRequest {
        std::string method = "GET";
        std::string url;
        std::vector<std::string> headers;

        // Corpo = body + (arquivo em streaming) + bodySuffix, ou apenas bodyView quando preenchido
        std::string body;
        std::string_view bodyView{};
        FILE* uploadFile = nullptr;
        uint64_t uploadFileBytes = 0;
        std::string bodySuffix;

        // Se preenchido, uma resposta 2xx é gravada direto no arquivo, sem passar pela memória
        FILE* downloadFile = nullptr;

        const std::atomic<bool>* cancelToken = nullptr;
        HttpProgressFn onProgress;
    };

    struct HttpResponse {
        bool completed = false; // Houve resposta HTTP completa (qualquer status)
        bool aborted = false;   // Cancelado pelo usuário
        long status = 0;
        std::string body;
        std::string headers;
        std::string transportError;

        bool ok() const noexcept { return completed && status >= 200 && status < 300; }
    };

    class IHttpTransport {
    public:
        virtual ~IHttpTransport() = default;
        virtual HttpResponse perform(const HttpRequest& request) = 0;
        virtual void sleepMs(int ms) = 0;
    };

    std::unique_ptr<IHttpTransport> makeCurlTransport();

    // Mensagem curta em português para uma resposta que não é 2xx
    std::string describeHttpFailure(const HttpResponse& response);

} // namespace Network
