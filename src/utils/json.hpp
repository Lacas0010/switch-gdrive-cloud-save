#pragma once
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Leitor JSON mínimo que trabalha sobre o próprio texto recebido, sem montar árvore em memória.
// Só enxerga membros do nível pedido: chaves aninhadas homônimas nunca se confundem.
namespace Utils::Json {

    // Valor bruto (com aspas, chaves ou colchetes) de um membro direto do objeto; vazio se não existir
    std::string_view member(std::string_view object, std::string_view key);

    // Texto de um valor bruto: strings são decodificadas, números e booleanos voltam como estão
    std::string text(std::string_view rawValue);

    // Atalho: text(member(object, key))
    std::string memberText(std::string_view object, std::string_view key);

    // Percorre os elementos de um array bruto; retorna false se o array estiver malformado
    bool forEachElement(std::string_view array, const std::function<void(std::string_view)>& fn);

    // Membros diretos na ordem original, com valores brutos; retorna false se malformado
    bool members(std::string_view object, std::vector<std::pair<std::string, std::string>>& out);

    // Escapa e coloca entre aspas
    std::string quote(std::string_view value);

} // namespace Utils::Json
