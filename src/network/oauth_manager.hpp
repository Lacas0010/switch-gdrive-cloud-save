#pragma once
#include "drive_client.hpp"
#include <atomic>
#include <mutex>
#include <string>
#include <thread>

namespace Network {

    enum class OAuthState {
        UNAUTHENTICATED,
        REQUESTING_CODE,
        AWAITING_USER_CODE,
        AUTHORIZED,
        FAILED
    };

    struct OAuthStatus {
        OAuthState state = OAuthState::UNAUTHENTICATED;
        std::string userCode;
        std::string verificationUrl;
        std::string errorMessage;
    };

    // Pareamento OAuth 2.0 (Device Flow). Toda a rede roda em uma thread própria:
    // nenhum método chamado pela interface espera resposta do servidor.
    class OAuthManager {
    public:
        explicit OAuthManager(DriveClient& client);
        ~OAuthManager();

        void startDeviceAuth();
        void cancelAuth();
        // Chamado a cada quadro: recolhe a thread encerrada e inicia o pedido que estava na fila
        void poll();

        OAuthStatus getStatus() const;

        OAuthManager(const OAuthManager&) = delete;
        OAuthManager& operator=(const OAuthManager&) = delete;

    private:
        void worker();
        void publish(OAuthStatus status);
        void fail(std::string message);

        DriveClient& m_client;
        mutable std::mutex m_mutex;
        OAuthStatus m_status;
        std::thread m_thread;
        std::atomic<bool> m_running{false};
        std::atomic<bool> m_cancel{false};
        bool m_restartPending = false; // Usado só pela thread da interface
    };

} // namespace Network
