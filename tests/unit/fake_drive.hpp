#pragma once
#include "test_mem.hpp"
// Google Drive v3 em memória, ligado no lugar da libcurl: o código do app roda inteiro contra ele.
#include "network/http_transport.hpp"
#include "utils/json.hpp"
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace TestFs {

    struct FakeDrive {
        struct File {
            std::string id, name, parent, mime, props, content;
            bool trashed = false;
            long long modified = 0;
        };

        std::recursive_mutex mutex;
        std::deque<File> files; // Ordem de criação
        std::vector<std::string> log;                                   // "MÉTODO url"
        std::function<int(const Network::HttpRequest&)> fault;          // 0 = normal, -1 = sem rede, outro = status HTTP
        std::function<void(const Network::HttpRequest&)> onRequest;
        std::map<std::string, std::string> sessions;                    // Uploads resumíveis em andamento
        std::map<std::string, std::string> sessionMeta;
        long long clock = 1790000000;
        size_t pageSize = 100;
        size_t uploadedBytes = 0;
        int nextId = 1;
        std::string validToken = "token-1";
        bool tokenRevoked = false;
        int devicePending = 2;           // Consultas "aguardando" antes de o usuário autorizar
        std::string deviceError;         // Ex.: access_denied
        std::function<bool(const Network::HttpRequest&)> loseResponse; // O servidor executa, mas a resposta não chega
        bool truncateDownloads = false;
        bool hideLength = false;             // Resposta sem Content-Length
        std::function<void()> midDownload;   // No meio de um download
        std::atomic<bool> hold{false};   // Segura a resposta de toda requisição

        File* byId(const std::string& id) {
            for (auto& f : files) if (f.id == id) return &f;
            return nullptr;
        }
        File& add(const std::string& name, const std::string& parent, const std::string& content,
                  const std::string& props = "{}", const std::string& mime = "application/zip") {
            files.push_back({"id" + std::to_string(nextId++), name, parent, mime, props, content, false, ++clock});
            return files.back();
        }
        std::string folder(const std::string& name, const std::string& parent = "root") {
            for (auto& f : files) if (f.name == name && f.parent == parent && !f.trashed) return f.id;
            return add(name, parent, "", "{}", "application/vnd.google-apps.folder").id;
        }
        File* find(const std::string& name) {
            for (auto& f : files) if (f.name == name && !f.trashed) return &f;
            return nullptr;
        }
        size_t countNamed(const std::string& name) {
            size_t n = 0;
            for (auto& f : files) n += (f.name == name && !f.trashed) ? 1U : 0U;
            return n;
        }
        std::vector<File*> children(const std::string& parentId) {
            std::vector<File*> out;
            for (auto& f : files) if (f.parent == parentId && !f.trashed) out.push_back(&f);
            return out;
        }
        size_t requests(const std::string& needle) {
            size_t n = 0;
            for (auto& l : log) n += l.find(needle) != std::string::npos ? 1U : 0U;
            return n;
        }

        Network::HttpResponse handle(const Network::HttpRequest& r);

    private:
        static Network::HttpResponse reply(long status, std::string body, std::string headers = "") {
            Network::HttpResponse resp;
            resp.completed = true;
            resp.status = status;
            resp.body = std::move(body);
            resp.headers = std::move(headers);
            return resp;
        }
        static std::string decode(const std::string& s) {
            std::string out;
            for (size_t i = 0; i < s.size(); ++i) {
                if (s[i] == '%' && i + 2U < s.size()) {
                    out.push_back(static_cast<char>(std::strtol(s.substr(i + 1U, 2U).c_str(), nullptr, 16)));
                    i += 2U;
                } else {
                    out.push_back(s[i]);
                }
            }
            return out;
        }
        static std::string param(const std::string& url, const std::string& key) {
            size_t p = url.find("?" + key + "=");
            if (p == std::string::npos) p = url.find("&" + key + "=");
            if (p == std::string::npos) return "";
            p += key.size() + 2U;
            return decode(url.substr(p, url.find('&', p) - p));
        }
        static std::string quotedAfter(const std::string& q, const std::string& marker) {
            size_t p = q.find(marker);
            if (p == std::string::npos) return "";
            p += marker.size();
            std::string out;
            for (; p < q.size() && q[p] != '\''; ++p) {
                if (q[p] == '\\') ++p;
                out.push_back(q[p]);
            }
            return out;
        }
        static std::string iso(long long t) {
            const std::time_t v = static_cast<std::time_t>(t);
            std::tm tm{};
#if defined(_WIN32)
            gmtime_s(&tm, &v);
#else
            gmtime_r(&v, &tm);
#endif
            char buf[40];
            (void)std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S.000Z", &tm);
            return buf;
        }
        void applyMeta(File& f, std::string_view meta) {
            namespace J = Utils::Json;
            if (!J::member(meta, "name").empty()) f.name = J::memberText(meta, "name");
            if (!J::member(meta, "mimeType").empty()) f.mime = J::memberText(meta, "mimeType");
            if (!J::member(meta, "appProperties").empty()) f.props = std::string(J::member(meta, "appProperties"));
            J::forEachElement(J::member(meta, "parents"), [&](std::string_view p) { f.parent = J::text(p); });
            if (!J::member(meta, "trashed").empty()) f.trashed = J::memberText(meta, "trashed") == "true";
        }
        std::string store(const std::string& existingId, const std::string& meta, std::string content) {
            File* f = existingId.empty() ? &add("", "root", "") : byId(existingId);
            applyMeta(*f, meta);
            uploadedBytes += content.size();
            f->content = std::move(content);
            f->modified = ++clock;
            return "{\"id\": \"" + f->id + "\"}";
        }
        Network::HttpResponse list(const std::string& url);
    };

    inline Network::HttpResponse FakeDrive::list(const std::string& url) {
        const std::string q = param(url, "q");
        const std::string name = quotedAfter(q, "name='");
        const size_t in = q.find("' in parents");
        const size_t open = q.rfind('\'', in - 1U);
        const std::string parent = q.substr(open + 1U, in - open - 1U);
        const bool trashed = q.find("trashed=true") != std::string::npos;
        const bool onlyFolders = q.find("mimeType='") != std::string::npos;
        const bool noFolders = q.find("mimeType!='") != std::string::npos;
        std::vector<File*> hits;
        for (auto& f : files) {
            const bool isFolder = f.mime == "application/vnd.google-apps.folder";
            if (f.parent == parent && f.trashed == trashed && (name.empty() || f.name == name) &&
                !(onlyFolders && !isFolder) && !(noFolders && isFolder)) hits.push_back(&f);
        }
        const size_t start = static_cast<size_t>(std::strtoul(param(url, "pageToken").c_str(), nullptr, 10));
        const size_t end = std::min(hits.size(), start + pageSize);
        std::string body = "{\"kind\": \"drive#fileList\"";
        if (end < hits.size()) body += ", \"nextPageToken\": \"" + std::to_string(end) + "\"";
        body += ", \"files\": [";
        for (size_t i = start; i < end; ++i) {
            const File& f = *hits[i];
            body += (i > start ? ", " : "");
            body += "{\"id\": \"" + f.id + "\", \"name\": " + Utils::Json::quote(f.name) + ", \"modifiedTime\": \"" + iso(f.modified) +
                    "\", \"size\": \"" + std::to_string(f.content.size()) + "\", \"appProperties\": " + f.props + "}";
        }
        return reply(200, body + "]}");
    }

    inline Network::HttpResponse FakeDrive::handle(const Network::HttpRequest& r) {
        while (hold.load() && !(r.cancelToken && r.cancelToken->load())) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        std::lock_guard<std::recursive_mutex> lock(mutex);
        log.push_back(r.method + " " + r.url);
        if (onRequest) onRequest(r);
        if (r.cancelToken && r.cancelToken->load()) {
            Network::HttpResponse aborted;
            aborted.aborted = true;
            return aborted;
        }
        const int forced = fault ? fault(r) : 0;
        if (forced == -1) {
            Network::HttpResponse down;
            down.transportError = "Falha de rede: simulada";
            return down;
        }
        if (forced > 0) return reply(forced, "{\"error\": {\"code\": " + std::to_string(forced) + ", \"message\": \"simulado\"}}");

        std::string body(r.bodyView.empty() ? std::string_view(r.body) : r.bodyView);
        if (r.url.find("oauth2.googleapis.com/device/code") != std::string::npos) {
            return reply(200, "{\"device_code\": \"dev\", \"user_code\": \"ABCD-WXYZ\", \"verification_url\": \"https:\\/\\/www.google.com\\/device\", \"expires_in\": 1800, \"interval\": 5}");
        }
        if (body.find("device_code=dev") != std::string::npos) {
            if (!deviceError.empty()) return reply(403, "{\"error\": \"" + deviceError + "\"}");
            if (devicePending-- > 0) return reply(428, "{\"error\": \"authorization_pending\"}");
            return reply(200, "{\"access_token\": \"" + validToken + "\", \"refresh_token\": \"novo-refresh\", \"expires_in\": 3599}");
        }
        if (r.url.find("oauth2.googleapis.com/token") != std::string::npos) {
            if (tokenRevoked) return reply(400, "{\"error\": \"invalid_grant\", \"error_description\": \"Token has been expired or revoked.\"}");
            return reply(200, "{\"access_token\": \"" + validToken + "\", \"expires_in\": 3599}");
        }
        const bool session = r.url.rfind("https://session/", 0) == 0;
        bool authorized = session;
        for (const auto& h : r.headers) authorized = authorized || h == "Authorization: Bearer " + validToken;
        if (!authorized) return reply(401, "{\"error\": {\"code\": 401, \"message\": \"Invalid Credentials\"}}");

        if (session) {
            const std::string key = r.url.substr(16);
            std::string& got = sessions[key];
            got += body;
            const std::string range = r.headers.front();
            const size_t total = static_cast<size_t>(std::strtoull(range.substr(range.rfind('/') + 1U).c_str(), nullptr, 10));
            if (got.size() < total) {
                return reply(308, "", got.empty() ? "" : "Range: bytes=0-" + std::to_string(got.size() - 1U) + "\r\n");
            }
            return reply(200, store(key.substr(key.find('_') + 1U), sessionMeta[key], got));
        }

        if (r.url.find("/about") != std::string::npos) return reply(200, "{\"user\": {\"displayName\": \"Teste\"}}");
        const size_t at = r.url.find("/drive/v3/files");
        std::string id = r.url.substr(at + 15U);
        id = id.substr(0U, id.find('?'));
        if (!id.empty()) id.erase(0U, 1U);

        if (r.url.find("/upload/") != std::string::npos) {
            if (!id.empty() && !byId(id)) return reply(404, "{\"error\": {\"code\": 404, \"message\": \"File not found\"}}");
            if (param(r.url, "uploadType") == "resumable") {
                const std::string key = std::to_string(sessions.size()) + "_" + id;
                sessions[key].clear();
                sessionMeta[key] = body;
                return reply(200, "", "Location: https://session/" + key + "\r\n");
            }
            std::string content(static_cast<size_t>(r.uploadFileBytes), '\0');
            if (std::fread(content.data(), 1, content.size(), r.uploadFile) != content.size()) return reply(400, "{}");
            const size_t json = body.find('{');
            return reply(200, store(id, body.substr(json, body.find("\r\n--", json) - json), std::move(content)));
        }
        if (id.size() > 5U && id.substr(id.size() - 5U) == "/copy") {
            const File* src = byId(id.substr(0U, id.size() - 5U));
            if (!src) return reply(404, "{}");
            const std::string content = src->content;
            File& copy = add("", "root", content);
            applyMeta(copy, body);
            return reply(200, "{\"id\": \"" + copy.id + "\"}");
        }
        if (id.empty() && r.method == "GET") return list(r.url);
        if (id.empty() && r.method == "POST") {
            File& f = add("", "root", "");
            applyMeta(f, body);
            return reply(200, "{\"id\": \"" + f.id + "\"}");
        }
        File* f = byId(id);
        if (!f) return reply(404, "{\"error\": {\"code\": 404, \"message\": \"File not found\"}}");
        if (r.method == "PATCH") {
            applyMeta(*f, body);
            return reply(200, "{\"id\": \"" + f->id + "\"}");
        }
        if (param(r.url, "alt") == "media") {
            if (r.onProgress && !f->content.empty()) {
                const size_t half = f->content.size() / 2U;
                r.onProgress(hideLength ? 0.0f : 0.5f, half, hideLength ? 0U : f->content.size());
                if (midDownload) midDownload();
                if (r.cancelToken && r.cancelToken->load()) {
                    Network::HttpResponse aborted;
                    aborted.aborted = true;
                    return aborted;
                }
                r.onProgress(1.0f, f->content.size(), f->content.size());
            }
            const size_t n = truncateDownloads ? f->content.size() / 2U : f->content.size();
            if (std::fwrite(f->content.data(), 1, n, r.downloadFile) != n) return reply(500, "");
            return reply(200, "");
        }
        return reply(200, "{\"id\": \"" + f->id + "\", \"trashed\": " + (f->trashed ? "true" : "false") + "}");
    }

    class FakeDriveTransport final : public Network::IHttpTransport {
    public:
        explicit FakeDriveTransport(FakeDrive& drive) : m_drive(drive) {}
        Network::HttpResponse perform(const Network::HttpRequest& r) override {
            const TestMem::Pause serverSide;
            Network::HttpResponse resp = m_drive.handle(r);
            if (m_drive.loseResponse && m_drive.loseResponse(r)) {
                resp = Network::HttpResponse{};
                resp.transportError = "Falha de rede: conexão perdida";
            }
            return resp;
        }
        void sleepMs(int) override {}

    private:
        FakeDrive& m_drive;
    };

} // namespace TestFs
