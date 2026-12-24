#include "drive_client.hpp"
#include "resumable_upload.hpp"
#include "../storage/sha256.hpp"
#include "../utils/app_paths.hpp"
#include "../utils/atomic_file.hpp"
#include "../utils/json.hpp"
#include "../utils/log.hpp"
#include "../utils/time_util.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sys/stat.h>

namespace Network {

    namespace Json = Utils::Json;

    namespace {
        constexpr char kFilesUrl[] = "https://www.googleapis.com/drive/v3/files";
        constexpr char kUploadUrl[] = "https://www.googleapis.com/upload/drive/v3/files";
        constexpr char kFolderMime[] = "application/vnd.google-apps.folder";
        constexpr char kBoundary[] = "gdrive_sync_part";
        constexpr int kTransientRetries = 2;
        constexpr int kMaxPages = 200;
        constexpr size_t kMaxConfigBytes = 256U * 1024U;

        bool isCancelled(const std::atomic<bool>* token) noexcept {
            return token && token->load(std::memory_order_relaxed);
        }

        void setError(std::string* out, std::string message) {
            if (out) *out = std::move(message);
        }

        bool parseHex(std::string_view s, size_t maxDigits, u64& out) noexcept {
            if (s.empty() || s.size() > maxDigits) return false;
            u64 value = 0;
            for (char c : s) {
                value <<= 4U;
                if (c >= '0' && c <= '9') value |= static_cast<u64>(c - '0');
                else if (c >= 'a' && c <= 'f') value |= static_cast<u64>(c - 'a' + 10);
                else if (c >= 'A' && c <= 'F') value |= static_cast<u64>(c - 'A' + 10);
                else return false;
            }
            out = value;
            return true;
        }

        std::string hex(u64 value, int digits) {
            char buf[24];
            std::snprintf(buf, sizeof(buf), "%0*llX", digits, static_cast<unsigned long long>(value));
            return buf;
        }

        // Aspas e barras em nomes quebrariam a consulta q= do Drive
        std::string quoteQuery(std::string_view value) {
            std::string out = "'";
            for (char c : value) {
                if (c == '\'' || c == '\\') out.push_back('\\');
                out.push_back(c);
            }
            out.push_back('\'');
            return out;
        }

        bool parseNumber(const std::string& s, double& out) {
            if (s.empty()) return false;
            char* end = nullptr;
            out = std::strtod(s.c_str(), &end);
            return end != s.c_str();
        }

        int toCount(double v) { return v <= 0.0 ? 0 : static_cast<int>(std::min(v, 1000.0)); }
        bool isTrue(std::string_view s) { return s == "true" || s == "1"; }

        // Nomes: save_<TID>.zip (legado) ou save_<TID>_<dono>.zip
        void parseRootName(DriveFileInfo& info) {
            const std::string_view name = info.name;
            if (name.size() < 25U || name.substr(0U, 5U) != "save_" || name.substr(name.size() - 4U) != ".zip") return;
            const std::string_view body = name.substr(5U, name.size() - 9U);
            u64 tid = 0;
            if (!parseHex(body.substr(0U, 16U), 16U, tid)) return;
            if (body.size() > 16U) {
                if (body[16] != '_' || body.size() == 17U) return;
                info.owner = std::string(body.substr(17U));
            }
            info.titleId = tid;
        }

        DriveFileInfo parseFile(std::string_view obj) {
            DriveFileInfo info;
            info.id = Json::memberText(obj, "id");
            info.name = Json::memberText(obj, "name");
            info.modifiedTime = Utils::TimeUtil::parseIso8601ToUnixTime(Json::memberText(obj, "modifiedTime"));
            info.size = static_cast<size_t>(std::strtoull(Json::memberText(obj, "size").c_str(), nullptr, 10));

            const std::string_view props = Json::member(obj, "appProperties");
            u64 crc = 0;
            if (parseHex(Json::memberText(props, "crc32"), 8U, crc)) {
                info.appCrc32 = static_cast<u32>(crc);
                info.hasAppCrc32 = true;
            }
            const std::string sha = Json::memberText(props, "sha256");
            if (Storage::Sha256::isValidSha256Hex(sha)) {
                info.appSha256 = Storage::Sha256::normalizeHexLower(sha);
                info.hasAppSha256 = true;
            }
            info.appUncompressedSize = std::strtoull(Json::memberText(props, "uncompressed_size").c_str(), nullptr, 10);
            info.appSourceDevice = Json::memberText(props, "source_device");
            parseRootName(info);
            return info;
        }

        std::string metadataJson(const SaveUpload& up, std::string_view name, std::string_view parentId) {
            std::string json = "{\"name\": " + Json::quote(name);
            if (!parentId.empty()) json += ", \"parents\": [" + Json::quote(parentId) + "]";
            json += ", \"appProperties\": {\"crc32\": \"" + hex(up.crc32, 8) +
                    "\", \"uncompressed_size\": \"" + std::to_string(up.uncompressedSize) + "\"";
            if (Storage::Sha256::isValidSha256Hex(up.sha256Hex)) {
                json += ", \"sha256\": \"" + Storage::Sha256::normalizeHexLower(up.sha256Hex) + "\"";
            }
            return json + ", \"source_device\": \"NintendoSwitch\"}}";
        }

        // Liga o upload resumível à camada HTTP comum
        class ResumableOverHttp final : public IResumableTransport {
        public:
            explicit ResumableOverHttp(IHttpTransport& http) : m_http(http) {}

            ResumableHttpResponse initiateSession(const ResumableInitRequest& req, const std::atomic<bool>* cancel) override {
                HttpRequest r;
                r.method = req.method;
                r.url = req.url;
                r.headers = {
                    "Authorization: Bearer " + req.bearerToken,
                    "Content-Type: application/json; charset=UTF-8",
                    "X-Upload-Content-Type: " + req.contentType,
                    "X-Upload-Content-Length: " + std::to_string(req.totalBytes)
                };
                r.bodyView = req.metadataJson;
                return send(r, cancel);
            }

            ResumableHttpResponse uploadChunk(std::string_view uri, const char* data, size_t len, uint64_t offset,
                                              uint64_t total, const std::atomic<bool>* cancel) override {
                HttpRequest r;
                r.method = "PUT";
                r.url = std::string(uri);
                r.headers = {ResumableUpload::buildContentRangeHeader(offset, offset + len - 1ULL, total)};
                r.bodyView = std::string_view(data, len);
                return send(r, cancel);
            }

            ResumableHttpResponse queryStatus(std::string_view uri, uint64_t total, const std::atomic<bool>* cancel) override {
                HttpRequest r;
                r.method = "PUT";
                r.url = std::string(uri);
                r.headers = {ResumableUpload::buildStatusQueryRangeHeader(total)};
                return send(r, cancel);
            }

            void sleepBackoffMs(int ms) override { m_http.sleepMs(ms); }

        private:
            ResumableHttpResponse send(HttpRequest& r, const std::atomic<bool>* cancel) {
                r.cancelToken = cancel;
                HttpResponse resp = m_http.perform(r);
                ResumableHttpResponse out;
                out.httpStatus = resp.status;
                out.networkError = !resp.completed && !resp.aborted;
                out.aborted = resp.aborted;
                // 308 é o "continue" do protocolo resumível, não um erro
                if (!resp.ok() && resp.status != 308) out.errorText = describeHttpFailure(resp);
                out.rawHeaders = std::move(resp.headers);
                out.body = std::move(resp.body);
                return out;
            }

            IHttpTransport& m_http;
        };
    } // namespace

    // ------------------------------------------------------------------ Configuração

    DriveClient::DriveClient(std::unique_ptr<IHttpTransport> transport)
        : m_transport(std::move(transport)),
          m_folderName("Switch Saves"),
          m_configFilePath(Utils::AppPaths::file("config.json")) {
        if (!loadConfig() && !m_configUnreadable) {
            saveConfig(); // Primeiro uso: deixa um modelo para o usuário preencher
        }
        applyEnvironmentOverrides();
    }

    bool DriveClient::loadConfig() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_configFields.clear();
        std::string content;
        bool exists = false;
        const bool readOk = Utils::AtomicFile::read(m_configFilePath, content, kMaxConfigBytes, &exists);
        if (!readOk || !Json::members(content, m_configFields)) {
            m_configFields.clear();
            m_configUnreadable = exists;
            if (exists) {
                Utils::Logger::log("CONFIG", "config.json ilegível ou com erro de sintaxe; o arquivo não será alterado pelo app.");
            }
            return false;
        }
        m_configUnreadable = false;

        auto value = [&](std::string_view key) {
            for (const auto& [name, raw] : m_configFields) {
                if (name == key) return Json::text(raw);
            }
            return std::string();
        };
        const std::string folder = value("folder_name");
        if (!folder.empty()) m_folderName = folder;
        m_folderId = value("folder_id");
        m_clientId = value("client_id");
        m_clientSecret = value("client_secret");
        m_accessToken = value("access_token");
        m_refreshToken = value("refresh_token");

        double number = 0.0;
        if (parseNumber(value("max_snapshots"), number)) m_maxSnapshots = toCount(number);
        if (parseNumber(value("max_weekly_snapshots"), number)) m_maxWeeklySnapshots = toCount(number);
        if (parseNumber(value("max_size_drop_percent"), number)) m_maxSizeDropRatio = std::clamp(number, 0.0, 100.0) / 100.0;
        m_forceUpload = isTrue(value("force_upload"));
        m_dryRun = isTrue(value("dry_run"));

        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
        return true;
    }

    void DriveClient::applyEnvironmentOverrides() {
        auto env = [](const char* name) {
            const char* v = std::getenv(name);
            return std::string(v ? v : "");
        };
        double number = 0.0;
        if (parseNumber(env("GDRIVE_SYNC_MAX_SIZE_DROP_PERCENT"), number)) m_maxSizeDropRatio = std::clamp(number, 0.0, 100.0) / 100.0;
        if (parseNumber(env("GDRIVE_SYNC_MAX_WEEKLY_SNAPSHOTS"), number)) m_maxWeeklySnapshots = toCount(number);
        if (isTrue(env("GDRIVE_SYNC_FORCE"))) m_forceUpload = true;
        if (isTrue(env("GDRIVE_SYNC_DRY_RUN"))) m_dryRun = true;
    }

    bool DriveClient::saveConfig() {
        std::lock_guard<std::mutex> lock(m_mutex);
        return saveConfigLocked();
    }

    bool DriveClient::saveConfigLocked() {
        // Um arquivo que não conseguimos ler pode conter credenciais válidas: nunca sobrescrever
        if (m_configUnreadable) return false;
        Utils::AppPaths::ensure();

        auto set = [&](std::string_view key, std::string raw, bool overwrite) {
            for (auto& [name, current] : m_configFields) {
                if (name == key) {
                    if (overwrite) current = std::move(raw);
                    return;
                }
            }
            m_configFields.emplace_back(std::string(key), std::move(raw));
        };
        // O app só altera pasta e tokens; todo o resto pertence ao usuário e é preservado como está
        set("folder_name", Json::quote(m_folderName), false);
        set("folder_id", Json::quote(m_folderId), true);
        set("client_id", Json::quote(m_clientId), false);
        set("client_secret", Json::quote(m_clientSecret), false);
        set("access_token", Json::quote(m_accessToken), true);
        set("refresh_token", Json::quote(m_refreshToken), true);
        set("max_snapshots", std::to_string(m_maxSnapshots), false);
        set("max_weekly_snapshots", std::to_string(m_maxWeeklySnapshots), false);
        set("max_size_drop_percent", std::to_string(static_cast<int>(m_maxSizeDropRatio * 100.0 + 0.5)), false);

        std::string out = "{\n";
        for (size_t i = 0; i < m_configFields.size(); ++i) {
            out += "  " + Json::quote(m_configFields[i].first) + ": " + m_configFields[i].second;
            out += (i + 1U < m_configFields.size()) ? ",\n" : "\n";
        }
        out += "}\n";
        const bool ok = Utils::AtomicFile::write(m_configFilePath, out);
        if (!ok) Utils::Logger::log("CONFIG", "Falha ao gravar config.json no cartão SD.");
        return ok;
    }

    bool DriveClient::isConfigured() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return !m_clientId.empty() && !m_refreshToken.empty();
    }

    std::string DriveClient::accessToken() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_accessToken;
    }

    void DriveClient::forgetFolders() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_rootFolderVerified = false;
        m_folderCache.clear();
    }

    void DriveClient::setCredentials(std::string_view accessToken, std::string_view refreshToken) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!accessToken.empty()) m_accessToken = accessToken;
        if (!refreshToken.empty()) m_refreshToken = refreshToken;
        m_tokenExpiresAt.store(0, std::memory_order_relaxed);
        m_rootFolderVerified = false;
        m_folderCache.clear();
        saveConfigLocked();
    }

    // ------------------------------------------------------------------ HTTP e autenticação

    std::string DriveClient::urlEncode(std::string_view value) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        std::string result;
        result.reserve(value.size() + value.size() / 4U);
        for (unsigned char c : value) {
            if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '_' || c == '.' || c == '~') {
                result.push_back(static_cast<char>(c));
            } else {
                result.push_back('%');
                result.push_back(kHex[(c >> 4U) & 0x0FU]);
                result.push_back(kHex[c & 0x0FU]);
            }
        }
        return result;
    }

    HttpResponse DriveClient::postForm(std::string_view url, std::string body, const std::atomic<bool>* cancelToken) {
        HttpRequest r;
        r.method = "POST";
        r.url = std::string(url);
        r.headers = {"Content-Type: application/x-www-form-urlencoded"};
        r.body = std::move(body);
        r.cancelToken = cancelToken;
        return m_transport->perform(r);
    }

    bool DriveClient::refreshAccessToken(std::string* outError, const std::atomic<bool>* cancelToken, bool forceRefresh) {
        std::lock_guard<std::mutex> refreshLock(m_refreshMutex);
        std::string form;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const std::time_t exp = m_tokenExpiresAt.load(std::memory_order_relaxed);
            if (!forceRefresh && !m_accessToken.empty() && std::time(nullptr) + 120 < exp) return true;
            if (m_refreshToken.empty()) {
                setError(outError, m_configUnreadable ? "config.json ilegível: corrija ou refaça o arquivo no cartão SD"
                                                      : "Conta Google não vinculada");
                return false;
            }
            form = "client_id=" + urlEncode(m_clientId) + "&client_secret=" + urlEncode(m_clientSecret) +
                   "&refresh_token=" + urlEncode(m_refreshToken) + "&grant_type=refresh_token";
        }

        const HttpResponse resp = postForm("https://oauth2.googleapis.com/token", std::move(form), cancelToken);
        const std::string token = resp.ok() ? Json::memberText(resp.body, "access_token") : "";
        if (token.empty()) {
            m_tokenExpiresAt.store(0, std::memory_order_relaxed);
            // O endpoint OAuth usa {"error": "codigo", "error_description": "..."}
            const std::string code = resp.completed ? Json::memberText(resp.body, "error") : "";
            if (code == "invalid_grant") {
                setError(outError, "Login do Google expirado ou revogado; vincule a conta novamente");
            } else if (!code.empty()) {
                const std::string desc = Json::memberText(resp.body, "error_description");
                setError(outError, "Google recusou o login: " + (desc.empty() ? code : desc));
            } else {
                setError(outError, describeHttpFailure(resp));
            }
            return false;
        }

        const long parsed = std::strtol(Json::memberText(resp.body, "expires_in").c_str(), nullptr, 10);
        const long expiresIn = (parsed >= 60L && parsed <= 86400L) ? parsed : 3600L;
        std::lock_guard<std::mutex> lock(m_mutex);
        m_tokenExpiresAt.store(std::time(nullptr) + static_cast<std::time_t>(expiresIn), std::memory_order_relaxed);
        if (m_accessToken != token) {
            m_accessToken = token;
            saveConfigLocked();
        }
        return true;
    }

    HttpResponse DriveClient::api(HttpRequest request, const std::atomic<bool>* cancelToken) {
        HttpResponse resp;
        if (!refreshAccessToken(&resp.transportError, cancelToken)) {
            resp.aborted = isCancelled(cancelToken);
            return resp;
        }
        request.cancelToken = cancelToken;
        request.headers.emplace_back();

        bool tokenRenewed = false;
        for (int attempt = 0;;) {
            request.headers.back() = "Authorization: Bearer " + accessToken();
            if (request.uploadFile && std::fseek(request.uploadFile, 0, SEEK_SET) != 0) {
                resp = HttpResponse{};
                resp.transportError = "Não foi possível ler o arquivo local";
                return resp;
            }
            resp = m_transport->perform(request);
            if (resp.ok() || !resp.completed) return resp;

            if (resp.status == 401 && !tokenRenewed) {
                tokenRenewed = true;
                if (!refreshAccessToken(nullptr, cancelToken, true)) return resp;
                continue;
            }
            // POST cria arquivos: repetir após 5xx poderia duplicá-los
            const bool transient = resp.status == 429 || (resp.status >= 500 && request.method != "POST");
            if (!transient || attempt >= kTransientRetries || isCancelled(cancelToken)) return resp;
            m_transport->sleepMs(500 << attempt);
            ++attempt;
        }
    }

    HttpResponse DriveClient::apiJson(std::string method, std::string url, std::string json, const std::atomic<bool>* cancelToken) {
        HttpRequest r;
        r.method = std::move(method);
        r.url = std::move(url);
        if (!json.empty()) r.headers = {"Content-Type: application/json; charset=UTF-8"};
        r.body = std::move(json);
        return api(std::move(r), cancelToken);
    }

    bool DriveClient::testConnection(std::string* outError, const std::atomic<bool>* cancelToken) {
        if (!refreshAccessToken(outError, cancelToken, true)) return false;
        const HttpResponse resp = apiJson("GET", "https://www.googleapis.com/drive/v3/about?fields=user", "", cancelToken);
        if (!resp.ok()) {
            setError(outError, describeHttpFailure(resp));
            return false;
        }
        return true;
    }

    // ------------------------------------------------------------------ Pastas

    DriveClient::Lookup DriveClient::findByName(
        std::string_view name, std::string_view parentId, bool folder, bool trashed,
        std::string& outId, std::string* outError, const std::atomic<bool>* cancelToken
    ) {
        outId.clear();
        const std::string q = "name=" + quoteQuery(name) + " and " + quoteQuery(parentId) + " in parents and mimeType" +
                              (folder ? "='" : "!='") + kFolderMime + "' and trashed=" + (trashed ? "true" : "false");
        // orderBy=createdTime: com duplicatas antigas, sempre escolhe a mesma
        const HttpResponse resp = apiJson("GET", std::string(kFilesUrl) + "?q=" + urlEncode(q) + "&fields=" +
                                          urlEncode("files(id)") + "&orderBy=createdTime&pageSize=1", "", cancelToken);
        if (!resp.ok()) {
            setError(outError, describeHttpFailure(resp));
            return Lookup::FAILED;
        }
        const bool parsed = Json::forEachElement(Json::member(resp.body, "files"), [&](std::string_view f) {
            if (outId.empty()) outId = Json::memberText(f, "id");
        });
        if (!parsed) {
            setError(outError, "Resposta inválida do Google Drive");
            return Lookup::FAILED;
        }
        return outId.empty() ? Lookup::NOT_FOUND : Lookup::FOUND;
    }

    bool DriveClient::restoreFromTrash(std::string_view fileId, std::string* outError, const std::atomic<bool>* cancelToken) {
        const HttpResponse resp = apiJson("PATCH", std::string(kFilesUrl) + "/" + std::string(fileId) + "?fields=id",
                                          "{\"trashed\": false}", cancelToken);
        if (!resp.ok()) setError(outError, describeHttpFailure(resp));
        return resp.ok();
    }

    bool DriveClient::createFolder(std::string_view name, std::string_view parentId, std::string& outId,
                                   std::string* outError, const std::atomic<bool>* cancelToken) {
        std::string json = "{\"name\": " + Json::quote(name) + ", \"mimeType\": \"" + kFolderMime + "\"";
        if (parentId != "root") json += ", \"parents\": [" + Json::quote(parentId) + "]";
        const HttpResponse resp = apiJson("POST", std::string(kFilesUrl) + "?fields=id", json + "}", cancelToken);
        outId = resp.ok() ? Json::memberText(resp.body, "id") : "";
        if (outId.empty()) setError(outError, describeHttpFailure(resp));
        return !outId.empty();
    }

    DriveClient::Lookup DriveClient::resolveRootFolder(bool create, std::string& outId, std::string* outError,
                                                       const std::atomic<bool>* cancelToken) {
        std::string savedId;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            savedId = m_folderId;
            if (m_rootFolderVerified && !savedId.empty()) {
                outId = savedId;
                return Lookup::FOUND;
            }
        }

        auto accept = [&](const std::string& id) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_rootFolderVerified = true;
            m_folderCache.clear();
            if (m_folderId != id) {
                m_folderId = id;
                saveConfigLocked();
            }
            outId = id;
            return Lookup::FOUND;
        };

        // 1. Pasta já conhecida
        if (!savedId.empty()) {
            const HttpResponse resp = apiJson("GET", std::string(kFilesUrl) + "/" + savedId + "?fields=" + urlEncode("id,trashed"), "", cancelToken);
            if (resp.ok()) {
                if (Json::memberText(resp.body, "trashed") == "true" && !restoreFromTrash(savedId, outError, cancelToken)) {
                    return Lookup::FAILED;
                }
                return accept(savedId);
            }
            // Só 404 prova que ela não existe para esta conta; outra falha não autoriza procurar ou criar outra
            if (resp.status != 404) {
                setError(outError, describeHttpFailure(resp));
                return Lookup::FAILED;
            }
        }

        // 2. Busca pelo nome, inclusive na lixeira
        std::string id;
        Lookup found = findByName(m_folderName, "root", true, false, id, outError, cancelToken);
        if (found == Lookup::NOT_FOUND) {
            found = findByName(m_folderName, "root", true, true, id, outError, cancelToken);
            if (found == Lookup::FOUND && !restoreFromTrash(id, outError, cancelToken)) return Lookup::FAILED;
        }
        if (found == Lookup::FAILED) return found;
        if (found == Lookup::FOUND) return accept(id);

        // 3. Comprovadamente não existe
        if (!create) return Lookup::NOT_FOUND;
        if (!createFolder(m_folderName, "root", id, outError, cancelToken)) return Lookup::FAILED;
        return accept(id);
    }

    DriveClient::Lookup DriveClient::resolveSubFolder(std::string_view name, std::string_view parentId, bool create,
                                                      std::string& outId, std::string* outError, const std::atomic<bool>* cancelToken) {
        const std::string cacheKey = std::string(parentId) + "/" + std::string(name);
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            const auto it = m_folderCache.find(cacheKey);
            if (it != m_folderCache.end()) {
                outId = it->second;
                return Lookup::FOUND;
            }
        }
        Lookup found = findByName(name, parentId, true, false, outId, outError, cancelToken);
        if (found == Lookup::NOT_FOUND && create) {
            found = createFolder(name, parentId, outId, outError, cancelToken) ? Lookup::FOUND : Lookup::FAILED;
        }
        if (found == Lookup::FOUND) {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_folderCache[cacheKey] = outId;
        }
        return found;
    }

    // ------------------------------------------------------------------ Envio e download

    std::string DriveClient::rootFileName(u64 titleId, std::string_view owner) {
        std::string name = "save_" + hex(titleId, 16);
        if (!owner.empty()) name += "_" + std::string(owner);
        return name + ".zip";
    }

    bool DriveClient::sendFile(const std::string& zipPath, std::string_view existingId, const std::string& metadata,
                               const ProgressCallback& onProgress, std::string& outId, std::string& outError,
                               const std::atomic<bool>* cancelToken) {
        struct stat st{};
        if (stat(zipPath.c_str(), &st) != 0 || st.st_size <= 0) {
            outError = "Arquivo ZIP local inacessível para upload";
            return false;
        }
        const uint64_t size = static_cast<uint64_t>(st.st_size);
        const std::string base = std::string(kUploadUrl) + (existingId.empty() ? "" : "/" + std::string(existingId));

        if (size >= kResumableUploadThresholdBytes) {
            if (!refreshAccessToken(&outError, cancelToken)) return false;
            ResumableInitRequest init;
            init.url = base + "?uploadType=resumable&fields=id";
            init.method = existingId.empty() ? "POST" : "PATCH";
            init.metadataJson = metadata;
            init.bearerToken = accessToken();
            init.totalBytes = size;
            ResumableOverHttp transport(*m_transport);
            const ResumableUploadResult r = ResumableUpload::execute(zipPath, init, transport, cancelToken, onProgress);
            outId = r.fileId.empty() ? std::string(existingId) : r.fileId;
            outError = r.success ? "" : r.errorMessage;
            return r.success && !outId.empty();
        }

        auto fp = Core::openFile(zipPath.c_str(), "rb");
        if (!fp) {
            outError = "Arquivo ZIP local inacessível para upload";
            return false;
        }
        HttpRequest r;
        r.method = existingId.empty() ? "POST" : "PATCH";
        r.url = base + "?uploadType=multipart&fields=id";
        r.headers = {"Content-Type: multipart/related; boundary=\"" + std::string(kBoundary) + "\""};
        r.body = "--" + std::string(kBoundary) + "\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n" + metadata +
                 "\r\n--" + kBoundary + "\r\nContent-Type: application/zip\r\n\r\n";
        r.uploadFile = fp.get();
        r.uploadFileBytes = size;
        r.bodySuffix = "\r\n--" + std::string(kBoundary) + "--";
        r.onProgress = onProgress;

        const HttpResponse resp = api(std::move(r), cancelToken);
        outId = resp.ok() ? Json::memberText(resp.body, "id") : "";
        if (outId.empty()) {
            outError = describeHttpFailure(resp);
            return false;
        }
        return true;
    }

    SaveUploadResult DriveClient::uploadSave(const SaveUpload& up, const std::atomic<bool>* cancelToken, ProgressCallback onProgress) {
        SaveUploadResult result;
        // Uma pasta pode ter sido apagada durante a sessão: após qualquer falha, tudo é consultado de novo
        auto forget = Core::makeScopeGuard([&]() { if (!result.success()) forgetFolders(); });
        std::string& err = result.errorMessage;
        const std::string tid = hex(up.titleId, 16);

        // Tudo que pode falhar sem alterar a nuvem vem antes do primeiro envio
        std::string rootId;
        std::string titleFolder;
        std::string historyFolder;
        if (resolveRootFolder(true, rootId, &err, cancelToken) != Lookup::FOUND ||
            resolveSubFolder(tid, rootId, true, titleFolder, &err, cancelToken) != Lookup::FOUND ||
            resolveSubFolder(up.owner, titleFolder, true, historyFolder, &err, cancelToken) != Lookup::FOUND) {
            return result;
        }
        const std::string rootName = rootFileName(up.titleId, up.owner);
        std::string existingId;
        if (findByName(rootName, rootId, false, false, existingId, &err, cancelToken) == Lookup::FAILED) return result;

        // 1. Arquivo principal
        if (!sendFile(up.zipPath, existingId, metadataJson(up, rootName, existingId.empty() ? rootId : ""),
                      onProgress, result.rootFileId, err, cancelToken)) {
            return result;
        }
        result.rootUploaded = true;

        // 2. Histórico: cópia feita pelo próprio Drive, sem enviar o arquivo pela segunda vez
        const std::string snapName = tid + "_" + up.owner + "_" + std::to_string(static_cast<long long>(up.timestampUtc)) +
                                     "_" + hex(up.crc32, 8) + ".zip";
        const std::string snapMeta = metadataJson(up, snapName, historyFolder);
        const HttpResponse copy = apiJson("POST", std::string(kFilesUrl) + "/" + result.rootFileId + "/copy?fields=id", snapMeta, cancelToken);
        result.snapshotFileId = copy.ok() ? Json::memberText(copy.body, "id") : "";
        if (result.snapshotFileId.empty() && copy.completed && !isCancelled(cancelToken)) {
            sendFile(up.zipPath, "", snapMeta, nullptr, result.snapshotFileId, err, cancelToken);
        }
        result.historyUploaded = !result.snapshotFileId.empty();
        if (!result.historyUploaded && err.empty()) err = describeHttpFailure(copy);
        return result;
    }

    bool DriveClient::trashFile(std::string_view fileId, const std::atomic<bool>* cancelToken) {
        if (fileId.empty()) return false;
        return apiJson("PATCH", std::string(kFilesUrl) + "/" + std::string(fileId) + "?fields=id",
                       "{\"trashed\": true}", cancelToken).ok();
    }

    bool DriveClient::downloadFile(std::string_view fileId, std::string_view destinationPath,
                                   const std::atomic<bool>* cancelToken, ProgressCallback onProgress, std::string* outError) {
        const std::string dest(destinationPath);
        auto fp = Core::openFile(dest.c_str(), "wb");
        if (!fp) {
            setError(outError, "Falha ao criar arquivo de destino local");
            return false;
        }
        HttpRequest r;
        r.url = std::string(kFilesUrl) + "/" + std::string(fileId) + "?alt=media";
        r.downloadFile = fp.get();
        r.onProgress = std::move(onProgress);
        const HttpResponse resp = api(std::move(r), cancelToken);
        const bool closed = std::fclose(fp.release()) == 0;
        if (!resp.ok() || !closed) {
            std::remove(dest.c_str());
            setError(outError, resp.ok() ? "Não foi possível gravar no cartão SD" : describeHttpFailure(resp));
            return false;
        }
        return true;
    }

    // ------------------------------------------------------------------ Listagens

    std::string DriveClient::extractNextPageToken(std::string_view json) {
        return Json::memberText(json, "nextPageToken");
    }

    std::vector<DriveFileInfo> DriveClient::parseDriveFilesListResponse(std::string_view json) {
        std::vector<DriveFileInfo> out;
        Json::forEachElement(Json::member(json, "files"), [&](std::string_view f) {
            DriveFileInfo info = parseFile(f);
            if (!info.id.empty() && !info.name.empty()) out.push_back(std::move(info));
        });
        return out;
    }

    bool DriveClient::listFolder(std::string_view folderId, std::string_view orderBy, std::vector<DriveFileInfo>& out,
                                 std::string* outError, const std::atomic<bool>* cancelToken) {
        const std::string q = quoteQuery(folderId) + " in parents and mimeType!='" + kFolderMime + "' and trashed=false";
        const std::string base = std::string(kFilesUrl) + "?q=" + urlEncode(q) +
                                 "&fields=" + urlEncode("nextPageToken,files(id,name,modifiedTime,size,appProperties)") +
                                 "&pageSize=100&orderBy=" + urlEncode(orderBy);
        std::string pageToken;
        for (int page = 0; page < kMaxPages; ++page) {
            const HttpResponse resp = apiJson("GET", base + (pageToken.empty() ? "" : "&pageToken=" + urlEncode(pageToken)), "", cancelToken);
            const std::string_view files = resp.ok() ? Json::member(resp.body, "files") : std::string_view();
            const bool parsed = Json::forEachElement(files, [&](std::string_view f) {
                DriveFileInfo info = parseFile(f);
                if (!info.id.empty() && !info.name.empty()) out.push_back(std::move(info));
            });
            if (!parsed) {
                out.clear();
                setError(outError, resp.ok() ? "Resposta inválida do Google Drive" : describeHttpFailure(resp));
                return false;
            }
            std::string next = extractNextPageToken(resp.body);
            if (next.empty()) return true;
            pageToken = std::move(next);
        }
        out.clear();
        setError(outError, "Listagem do Google Drive não terminou");
        return false;
    }

    bool DriveClient::listDriveSaves(std::vector<DriveFileInfo>& out, std::string* outError, const std::atomic<bool>* cancelToken) {
        out.clear();
        std::string rootId;
        const Lookup root = resolveRootFolder(false, rootId, outError, cancelToken);
        if (root != Lookup::FOUND) return root == Lookup::NOT_FOUND;
        if (!listFolder(rootId, "modifiedTime desc", out, outError, cancelToken)) return false;
        // Outros arquivos na mesma pasta não são saves deste app
        out.erase(std::remove_if(out.begin(), out.end(), [](const DriveFileInfo& f) { return f.titleId == 0U; }), out.end());
        return true;
    }

    bool DriveClient::listGameVersions(u64 titleId, std::string_view owner, std::vector<DriveSnapshotVersion>& out,
                                       std::string* outError, const std::atomic<bool>* cancelToken) {
        out.clear();
        std::string rootId;
        std::string titleFolder;
        std::string historyFolder;
        Lookup found = resolveRootFolder(false, rootId, outError, cancelToken);
        if (found == Lookup::FOUND) found = resolveSubFolder(hex(titleId, 16), rootId, false, titleFolder, outError, cancelToken);
        if (found == Lookup::FOUND) found = resolveSubFolder(owner, titleFolder, false, historyFolder, outError, cancelToken);
        if (found != Lookup::FOUND) return found == Lookup::NOT_FOUND;

        std::vector<DriveFileInfo> files;
        if (!listFolder(historyFolder, "modifiedTime desc", files, outError, cancelToken)) return false;
        out.reserve(files.size());
        for (auto& f : files) {
            DriveSnapshotVersion v;
            v.titleId = titleId;
            v.accountUid = std::string(owner);
            v.sizeBytes = f.size;
            v.timestampUtc = f.modifiedTime;
            v.crc32 = f.appCrc32;

            // <TID>_<dono>_<timestamp>_<crc>.zip
            const size_t crcAt = f.name.rfind('_');
            const size_t tsAt = (crcAt != std::string::npos && crcAt > 0U) ? f.name.rfind('_', crcAt - 1U) : std::string::npos;
            if (tsAt != std::string::npos) {
                const long long ts = std::strtoll(f.name.c_str() + tsAt + 1U, nullptr, 10);
                if (ts > 0) v.timestampUtc = static_cast<std::time_t>(ts);
                u64 crc = 0;
                if (!f.hasAppCrc32 && f.name.size() > crcAt + 9U && parseHex(std::string_view(f.name).substr(crcAt + 1U, 8U), 8U, crc)) {
                    v.crc32 = static_cast<u32>(crc);
                }
            }
            v.fileId = std::move(f.id);
            v.fileName = std::move(f.name);
            v.formattedUtcTime = Utils::TimeUtil::formatUtcDateTime(v.timestampUtc);
            out.push_back(std::move(v));
        }
        std::sort(out.begin(), out.end(), [](const DriveSnapshotVersion& a, const DriveSnapshotVersion& b) {
            return a.timestampUtc > b.timestampUtc;
        });
        return true;
    }

} // namespace Network
