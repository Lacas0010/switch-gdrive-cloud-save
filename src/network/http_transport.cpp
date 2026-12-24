#include "http_transport.hpp"
#include "curl_session.hpp"
#include "../utils/json.hpp"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <mutex>
#include <thread>

namespace Network {

    std::string describeHttpFailure(const HttpResponse& r) {
        if (r.aborted) return "Operação cancelada";
        if (!r.completed) return r.transportError.empty() ? "Sem conexão com o servidor" : r.transportError;

        // Formato Google: {"error": {"message": "...", "errors": [{"reason": "..."}]}}
        const std::string_view error = Utils::Json::member(r.body, "error");
        std::string message = Utils::Json::memberText(error, "message");
        std::string reason;
        Utils::Json::forEachElement(Utils::Json::member(error, "errors"), [&](std::string_view e) {
            if (reason.empty()) reason = Utils::Json::memberText(e, "reason");
        });

        std::string text;
        if (reason == "storageQuotaExceeded" || r.status == 507) text = "Google Drive sem espaço disponível";
        else if (r.status == 401) text = "Login do Google expirado ou revogado; vincule a conta novamente";
        else if (r.status == 429 || reason == "userRateLimitExceeded" || reason == "rateLimitExceeded") text = "Muitas requisições ao Google Drive; tente em alguns minutos";
        else if (r.status == 403) text = "Google Drive recusou o acesso";
        else if (r.status == 404) text = "Arquivo não encontrado no Google Drive";
        else if (r.status >= 500) text = "Google Drive indisponível no momento";
        else text = "Resposta inesperada do servidor";

        text += " (HTTP " + std::to_string(r.status) + ")";
        if (!message.empty() && r.status != 401) text += ": " + message.substr(0U, 160U);
        return text;
    }

#ifdef HAS_LIBCURL_HEADER
    namespace {
        constexpr size_t kMaxBodyInMemory = 2U * 1024U * 1024U;
        constexpr size_t kMaxHeadersInMemory = 32U * 1024U;

        struct Exchange {
            const HttpRequest* request = nullptr;
            HttpResponse* response = nullptr;
            CURL* curl = nullptr;
            size_t prefixSent = 0;
            uint64_t fileRemaining = 0;
            size_t suffixSent = 0;
            bool uploadReadFailed = false;
            bool diskWriteFailed = false;

            bool cancelled() const noexcept {
                return request->cancelToken && request->cancelToken->load(std::memory_order_relaxed);
            }
        };

        int onProgress(void* userp, curl_off_t dlTotal, curl_off_t dlNow, curl_off_t ulTotal, curl_off_t ulNow) {
            auto* ex = static_cast<Exchange*>(userp);
            if (ex->cancelled()) return 1;
            if (!ex->request->onProgress) return 0;
            const bool download = (ex->request->downloadFile != nullptr);
            const curl_off_t total = download ? dlTotal : ulTotal;
            const curl_off_t now = download ? dlNow : ulNow;
            // Sem Content-Length o total é 0, mas os bytes recebidos ainda servem a quem sabe o tamanho
            if (total > 0 || (download && now > 0)) {
                ex->request->onProgress(total > 0 ? static_cast<float>(now) / static_cast<float>(total) : 0.0f,
                                        static_cast<size_t>(now), static_cast<size_t>(total));
            }
            return 0;
        }

        size_t onBody(void* data, size_t size, size_t count, void* userp) {
            auto* ex = static_cast<Exchange*>(userp);
            const size_t bytes = size * count;
            if (ex->request->downloadFile) {
                long status = 0;
                curl_easy_getinfo(ex->curl, CURLINFO_RESPONSE_CODE, &status);
                if (status >= 200 && status < 300) {
                    const size_t written = std::fwrite(data, 1, bytes, ex->request->downloadFile);
                    if (written != bytes) ex->diskWriteFailed = true;
                    return written;
                }
            }
            if (ex->response->body.size() + bytes > kMaxBodyInMemory) return 0;
            ex->response->body.append(static_cast<const char*>(data), bytes);
            return bytes;
        }

        size_t onHeader(char* data, size_t size, size_t count, void* userp) {
            auto* ex = static_cast<Exchange*>(userp);
            const size_t bytes = size * count;
            if (ex->response->headers.size() + bytes <= kMaxHeadersInMemory) ex->response->headers.append(data, bytes);
            return bytes;
        }

        size_t copyPart(std::string_view part, size_t& sent, char* dest, size_t room) {
            const size_t take = std::min(room, part.size() - sent);
            std::memcpy(dest, part.data() + sent, take);
            sent += take;
            return take;
        }

        size_t onUpload(char* dest, size_t size, size_t count, void* userp) {
            auto* ex = static_cast<Exchange*>(userp);
            if (ex->cancelled()) return CURL_READFUNC_ABORT;
            const size_t room = size * count;
            size_t done = copyPart(ex->request->body, ex->prefixSent, dest, room);
            if (done < room && ex->fileRemaining > 0U) {
                const size_t want = static_cast<size_t>(std::min<uint64_t>(room - done, ex->fileRemaining));
                const size_t got = std::fread(dest + done, 1, want, ex->request->uploadFile);
                if (got == 0U) {
                    ex->uploadReadFailed = true;
                    return CURL_READFUNC_ABORT;
                }
                ex->fileRemaining -= got;
                done += got;
            }
            if (done < room && ex->fileRemaining == 0U) {
                done += copyPart(ex->request->bodySuffix, ex->suffixSent, dest + done, room - done);
            }
            return done;
        }

        // Uma conexão reaproveitada pode ter caído: a libcurl reenvia do início em vez de falhar
        int onUploadSeek(void* userp, curl_off_t offset, int origin) {
            auto* ex = static_cast<Exchange*>(userp);
            if (offset != 0 || origin != SEEK_SET || std::fseek(ex->request->uploadFile, 0, SEEK_SET) != 0) return CURL_SEEKFUNC_CANTSEEK;
            ex->prefixSent = 0;
            ex->suffixSent = 0;
            ex->fileRemaining = ex->request->uploadFileBytes;
            return CURL_SEEKFUNC_OK;
        }

        // Um único handle reaproveitado: mantém a conexão TLS aberta entre requisições
        class CurlTransport final : public IHttpTransport {
        public:
            CurlTransport() { curl_global_init(CURL_GLOBAL_DEFAULT); }
            ~CurlTransport() override {
                m_curl.reset();
                curl_global_cleanup();
            }

            HttpResponse perform(const HttpRequest& request) override {
                std::lock_guard<std::mutex> lock(m_mutex);
                HttpResponse response;
                if (!m_curl) m_curl.reset(curl_easy_init());
                else curl_easy_reset(m_curl.get());
                CURL* curl = m_curl.get();
                if (!curl) {
                    response.transportError = "libcurl indisponível";
                    return response;
                }
                if (!applyReusableCurlDefaults(curl, &response.transportError)) return response;

                Exchange ex;
                ex.request = &request;
                ex.response = &response;
                ex.curl = curl;
                ex.fileRemaining = request.uploadFile ? request.uploadFileBytes : 0U;

                Core::UniqueCurlSlist headers;
                for (const auto& h : request.headers) headers.reset(curl_slist_append(headers.release(), h.c_str()));
                headers.reset(curl_slist_append(headers.release(), "Expect:"));

                curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers.get());
                if (request.method != "GET") {
                    curl_easy_setopt(curl, CURLOPT_POST, 1L);
                    if (request.method != "POST") curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
                    if (request.uploadFile) {
                        const uint64_t total = request.body.size() + request.uploadFileBytes + request.bodySuffix.size();
                        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, nullptr);
                        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(total));
                        curl_easy_setopt(curl, CURLOPT_READFUNCTION, onUpload);
                        curl_easy_setopt(curl, CURLOPT_READDATA, &ex);
                        curl_easy_setopt(curl, CURLOPT_SEEKFUNCTION, onUploadSeek);
                        curl_easy_setopt(curl, CURLOPT_SEEKDATA, &ex);
                    } else {
                        const std::string_view payload = request.bodyView.empty() ? std::string_view(request.body) : request.bodyView;
                        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload.empty() ? "" : payload.data());
                        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(payload.size()));
                    }
                }
                curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onBody);
                curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ex);
                curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, onHeader);
                curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ex);
                curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
                curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ex);
                curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);

                const CURLcode rc = curl_easy_perform(curl);
                if (rc == CURLE_OK) {
                    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
                    response.completed = response.status > 0;
                } else if (ex.cancelled()) {
                    response.aborted = true;
                } else if (ex.diskWriteFailed) {
                    response.transportError = "Não foi possível gravar no cartão SD";
                } else if (ex.uploadReadFailed) {
                    response.transportError = "Não foi possível ler o arquivo local";
                } else {
                    response.transportError = std::string("Falha de rede: ") + curl_easy_strerror(rc);
                }
                return response;
            }

            void sleepMs(int ms) override {
                if (ms > 0) std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            }

        private:
            std::mutex m_mutex;
            Core::UniqueCurl m_curl;
        };
    } // namespace

    std::unique_ptr<IHttpTransport> makeCurlTransport() { return std::make_unique<CurlTransport>(); }
#else
    namespace {
        class OfflineTransport final : public IHttpTransport {
        public:
            HttpResponse perform(const HttpRequest&) override { return {}; }
            void sleepMs(int) override {}
        };
    } // namespace
    std::unique_ptr<IHttpTransport> makeCurlTransport() { return std::make_unique<OfflineTransport>(); }
#endif

} // namespace Network
