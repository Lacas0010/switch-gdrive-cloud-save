#pragma once
#include <string>
#include <string_view>

// Escrita segura para o cartão SD: uma queda de energia deixa o arquivo antigo ou o novo, nunca um pela metade.
namespace Utils::AtomicFile {

    // Lê o arquivo inteiro (até maxBytes). Se ele sumiu no meio de uma troca, recupera a cópia ".bak".
    // outExists indica se havia algo para ler, mesmo que a leitura tenha falhado.
    bool read(const std::string& path, std::string& out, size_t maxBytes, bool* outExists = nullptr);

    bool write(const std::string& path, std::string_view content);

} // namespace Utils::AtomicFile
