#include "oauth_manager.hpp"
#include "../utils/json.hpp"
#include "../utils/log.hpp"
#include <algorithm>
#include <chrono>
#include <cstdlib>

namespace Network {

    namespace Json = Utils::Json;

    OAuthManager::OAuthManager(DriveClient& client) : m_client(client) {}

    OAuthManager::~OAuthManager() {
        m_cancel.store(true, std::memory_order_relaxed);
        if (m_thread.joinable()) m_thread.join();
    }

    OAuthStatus OAuthManager::getStatus() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_status;
    }

    void OAuthManager::publish(OAuthStatus status) {
        std::lock_guard<std::mutex> lock(m_mutex);
        // Depois de um cancelamento a thread não altera mais o que a interface mostra
        if (!m_cancel.load(std::memory_order_relaxed)) m_status = std::move(status);
    }

    void OAuthManager::fail(std::string message) {
        Utils::Logger::log("AUTH", message);
        OAuthStatus s;
        s.state = OAuthState::FAILED;
        s.errorMessage = std::move(message);
        publish(std::move(s));
    }

    void OAuthManager::startDeviceAuth() {
        OAuthStatus s;
        s.state = OAuthState::REQUESTING_CODE;
        if (m_running.load(std::memory_order_acquire)) {
            // Encerra o pedido atual sem esperar; poll() inicia o novo
            cancelAuth();
            m_restartPending = true;
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status = std::move(s);
            return;
        }
        if (m_thread.joinable()) m_thread.join();
        m_restartPending = false;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_status = std::move(s);
        }
        m_cancel.store(false, std::memory_order_relaxed);
        m_running.store(true, std::memory_order_release);
        m_thread = std::thread(&OAuthManager::worker, this);
    }

    void OAuthManager::cancelAuth() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_cancel.store(true, std::memory_order_relaxed);
        m_restartPending = false;
        m_status = OAuthStatus{};
    }

    void OAuthManager::poll() {
        if (!m_running.load(std::memory_order_acquire) && m_thread.joinable()) {
            m_thread.join();
            if (m_restartPending) startDeviceAuth();
        }
    }

    void OAuthManager::worker() {
        auto done = Core::makeScopeGuard([this]() { m_running.store(false, std::memory_order_release); });

        if (m_client.getClientId().empty()) {
            fail("Client ID ausente em sdmc:/config/gdrive-sync/config.json");
            return;
        }
        const std::string clientId = "client_id=" + DriveClient::urlEncode(m_client.getClientId());
        const HttpResponse start = m_client.postForm(
            "https://oauth2.googleapis.com/device/code",
            clientId + "&scope=" + DriveClient::urlEncode("https://www.googleapis.com/auth/drive.file"), &m_cancel);

        const std::string deviceCode = Json::memberText(start.body, "device_code");
        OAuthStatus status;
        status.state = OAuthState::AWAITING_USER_CODE;
        status.userCode = Json::memberText(start.body, "user_code");
        status.verificationUrl = Json::memberText(start.body, "verification_url");
        if (status.verificationUrl.empty()) status.verificationUrl = "https://www.google.com/device";
        if (!start.ok() || deviceCode.empty() || status.userCode.empty()) {
            const std::string desc = Json::memberText(start.body, "error_description");
            fail(!desc.empty() ? "Google OAuth2: " + desc
                 : start.ok()  ? "Resposta inválida do servidor OAuth2 (verifique o tipo do Client ID: TVs e dispositivos)"
                               : describeHttpFailure(start));
            return;
        }
        publish(status);
        Utils::Logger::log("AUTH", "Device Flow iniciado: código gerado para " + status.verificationUrl);

        int interval = std::clamp(std::atoi(Json::memberText(start.body, "interval").c_str()), 5, 60);
        const int lifetime = std::atoi(Json::memberText(start.body, "expires_in").c_str());
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(lifetime > 0 ? lifetime : 1800);
        const std::string tokenForm = clientId + "&client_secret=" + DriveClient::urlEncode(m_client.getClientSecret()) +
                                      "&device_code=" + DriveClient::urlEncode(deviceCode) +
                                      "&grant_type=urn:ietf:params:oauth:grant-type:device_code";

        while (std::chrono::steady_clock::now() < deadline) {
            for (int tick = 0; tick < interval * 10; ++tick) {
                if (m_cancel.load(std::memory_order_relaxed)) return;
                m_client.sleepMs(100);
            }
            const HttpResponse resp = m_client.postForm("https://oauth2.googleapis.com/token", tokenForm, &m_cancel);
            if (m_cancel.load(std::memory_order_relaxed)) return;
            if (!resp.completed) continue; // Rede instável: o código continua válido

            const std::string refresh = Json::memberText(resp.body, "refresh_token");
            if (resp.ok() && !refresh.empty()) {
                m_client.setCredentials(Json::memberText(resp.body, "access_token"), refresh);
                Utils::Logger::log("AUTH", "Conta Google vinculada com sucesso via OAuth 2.0");
                OAuthStatus ok;
                ok.state = OAuthState::AUTHORIZED;
                publish(std::move(ok));
                return;
            }
            const std::string error = Json::memberText(resp.body, "error");
            if (error == "authorization_pending" || resp.status >= 500) continue;
            if (error == "slow_down") {
                interval += 5;
                continue;
            }
            fail(error == "access_denied"   ? "Acesso negado pelo usuário no navegador"
                 : error == "expired_token" ? "O código expirou; gere um novo"
                                            : "Erro de autenticação: " + (error.empty() ? describeHttpFailure(resp) : error));
            return;
        }
        fail("O código expirou; gere um novo");
    }

} // namespace Network
