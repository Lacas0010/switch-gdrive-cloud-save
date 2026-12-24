# Plano de melhorias

Problemas e melhorias encontrados na revisão da v0.4.2, divididos em blocos. Um bloco só começa quando o anterior passa em toda a validação.

## Regras de todos os blocos

- **Leve:** o Switch tem 4 GB de RAM no total, e um homebrew aberto pelo Álbum recebe só uma fração disso. Nenhum save, ZIP ou download pode ser carregado inteiro na memória; leitura e escrita em blocos de até 64 KB (2 MB só no upload resumível).
- **Rápido:** nada de rede ou disco na thread da interface. Evitar leitura repetida do mesmo save.
- **Seguro:** na dúvida, não sobrescrever. Falha nunca vira "sucesso".

## Validação exigida em cada bloco

1. Compilação estrita de `src/` sem avisos (`-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror`).
2. Testes C++ e de integração, com testes novos que falhariam no código antigo.
3. Código exclusivo do Switch (`__SWITCH__`) conferido contra os headers da libnx 4.12.0.

A conferência 3 verifica tipos e chamadas, mas **não substitui a compilação ARM nem o teste no console**. O que depende do aparelho está em [Validação no console](#validação-no-console).

## Situação

| Bloco | Tema | Situação |
| :-- | :-- | :-- |
| 1 | Montagem de saves | Concluído |
| 2 | Decisão e confirmação da restauração | Concluído |
| 3 | Integridade do ZIP e da extração | Concluído |
| 4 | Upload confiável | Concluído |
| 5 | Perfis separados no Drive | Concluído |
| 6 | Configuração e envio forçado | Concluído |
| 7 | Interface sem travamentos | Concluído |
| 8 | Histórico e backups locais na interface | Concluído |
| 9 | Saves de dispositivo, limites de disco e repositório | Concluído |
| 10 | Testes que exercitam o código real | Concluído |
| 11 | Memória e desempenho | Concluído |

## Bloco 1: Montagem de saves

- [x] Nunca montar o save de outro perfil quando o ativo não tem save
- [x] Impedir que duas threads usem `save:` ao mesmo tempo
- [x] Montar somente leitura em backup e consulta
- [x] Cancelar a consulta em segundo plano ao sair da tela ou iniciar uma operação

## Bloco 2: Decisão e confirmação da restauração

- [x] "Restaurar Todos" decide pelo conteúdo do save, não pela data do último sync
- [x] "Restaurar Todos" nunca sobrescreve save local mais novo ou em conflito
- [x] Confirmação antes de toda restauração, por botão e por toque
- [x] Ignorar pastas e arquivos que não são save
- [x] Erro de rede na listagem aparece como erro, não como "Nenhum save encontrado"
- [x] Trava de relógio verifica o relógio atual do console

## Bloco 3: Integridade do ZIP e da extração

- [x] Validar o ZIP baixado (CRC32 por arquivo) antes de tocar no save
- [x] Conferir tamanho e CRC32 de cada arquivo extraído
- [x] Backup falha se algum arquivo não puder ser lido
- [x] Preservar pastas vazias
- [x] Restaurar saves maiores que o journal
- [x] Rollback informa o resultado real

## Bloco 4: Upload confiável

- [x] Tratar 4xx e 5xx como falha em todo upload e download
- [x] Falha ao enviar o histórico não é ignorada
- [x] Não atualizar o manifesto nem limpar versões antigas após falha
- [x] Falha de busca não cria arquivo duplicado

## Bloco 5: Perfis separados no Drive

- [x] Arquivo principal com identificação do perfil
- [x] Compatibilidade com os backups já existentes
- [x] Data do último sync separada por perfil

## Bloco 6: Configuração e envio forçado

- [x] Gravar `config.json` de forma atômica
- [x] Preservar `dry_run`, `force_upload` e campos desconhecidos
- [x] Não apagar credenciais se a leitura falhar
- [x] Tratar aspas e barras ao ler e gravar JSON
- [x] Opção na interface para forçar envio bloqueado por queda de tamanho

## Bloco 7: Interface sem travamentos

- [x] Login Google fora da thread da interface
- [x] Barra de progresso do download funcionando
- [x] Cancelamento mostrado como cancelamento
- [x] Resumo não afirma verificações que não ocorreram
- [x] Publicar o fim da operação só depois do estado final

## Bloco 8: Histórico e backups locais na interface

- [x] Ver e restaurar versões antigas de um jogo (prometido no README)
- [x] Ver e restaurar backups preventivos do cartão SD

## Bloco 9: Saves de dispositivo, limites de disco e repositório

- [x] Listar saves de dispositivo (ex.: Animal Crossing)
- [x] Limitar tamanho dos logs
- [x] Limitar quantidade de backups preventivos por jogo
- [ ] Retirar o `cacert.pem` sem verificação do pacote de release (pronto, falta enviar ao GitHub)
- [x] Adicionar o arquivo `LICENSE`
- [x] Retirar o ID real de pasta do Drive dos scripts
- [x] Corrigir README e harness

## Bloco 10: Testes que exercitam o código real

- [x] Restauração testada pelo código do app, não por uma cópia
- [x] Decisão de sync testada pelo código do app
- [x] Respostas 403, 500 e rede caída testadas
- [x] Remover código sem uso

## Bloco 11: Memória e desempenho

- [x] Medir pico de memória no backup e na restauração de um save grande
- [x] Não calcular o mesmo save duas vezes na tela de restauração
- [x] Revisar a espera dupla por quadro (vsync + 16 ms)

## Validação no console

Itens que só podem ser confirmados no aparelho. Antes de começar, faça uma cópia dos saves com o JKSV e use um jogo de teste.

**Compilação**

- [x] O `.nro` compila no GitHub Actions (v0.5.0)
- [ ] O app abre, e os acentos aparecem corretamente
- [ ] O atualizador instala uma versão nova (falhou da 0.4.2 para a 0.5.0; corrigido na 0.5.1, só dá para confirmar na atualização seguinte)

**Backup**

- [ ] Backup de um jogo e "Backup Completo"; repetir em seguida deve mostrar "Inalterado"
- [ ] Um save com mais de 5 MB é enviado por inteiro, com a barra avançando
- [ ] Animal Crossing (ou outro save do console) aparece como "(save do console)" e é enviado
- [ ] Desligar o Wi-Fi durante um envio mostra erro, e o backup seguinte funciona

**Restauração**

- [ ] Restaurar um jogo, abrir o jogo e conferir o progresso
- [ ] Restaurar uma versão antiga do Drive e uma cópia do cartão SD
- [ ] Restaurar um save grande (gravado em várias partes) e conferir no jogo
- [ ] Cancelar uma restauração no meio e conferir que o save original continua no jogo
- [ ] Restaurar um jogo instalado que ainda não tem save
- [ ] A data "Local (Switch)" bate com a última vez que o jogo salvou

**Conta e tela**

- [ ] Vincular a conta Google do zero, e cancelar o login no meio
- [ ] A navegação continua fluida, também durante um backup, no modo portátil e no dock

## Registro

### Bloco 1

- Nova camada `src/storage/save_fs.*`: todo acesso a saves passa por `ScopedSave`, exclusivo no processo inteiro. Antes, qualquer falha de montagem criava uma partição; agora só quando o save comprovadamente não existe.
- O save fica montado apenas durante a leitura, não durante o upload.
- A tela de restauração usa a data do último commit do save e reaproveita a leitura enquanto não houver commit novo.
- Um jogo não instalado (sem dados oficiais de tamanho) não recebe mais um save de tamanho inventado: o app pede para abrir o jogo uma vez.
- Validação: 46 testes C++, 17 de integração, 25/25 arquivos conferidos com a libnx. Cinco bugs reintroduzidos de propósito, todos pegos.

### Bloco 2

- "Restaurar Todos" compara o conteúdo do save com a última versão sincronizada. Só substitui o que comprovadamente já está na nuvem; o resto é preservado e listado como "save local preservado".
- Toda restauração, individual ou em lote, por botão ou toque, passa pela mesma confirmação, com o foco em Cancelar.
- Falha de rede, erro HTTP ou página perdida aparece como erro, nunca como lista vazia ou incompleta.
- Para testar isso de verdade, a camada de rede e o motor de sincronização foram reescritos com um transporte trocável. Isso adianta partes dos blocos 4 a 7, que ainda serão validadas cada uma no seu bloco.
- Os testes da interface agora usam o app inteiro com um Drive e um sistema de saves simulados; só o atualizador e as capas são substituídos.
- Validação: 59 testes C++ (927 asserções), 17 de integração (1 pulado), compilação estrita e conferência com a libnx sem erros. Dez bugs reintroduzidos de propósito, todos pegos (ver a correção no registro do bloco 8).

### Bloco 3

- Um único leitor de ZIP para inspecionar, validar e extrair. Tamanho e CRC32 são conferidos ao descompactar e de novo relendo o arquivo gravado.
- O ZIP é validado por inteiro antes de abrir o save. Arquivo estragado ou truncado: "nada foi alterado".
- Backup falha, com o nome do arquivo, se algo não puder ser lido. Antes o arquivo era pulado em silêncio. Pastas vazias entram no pacote.
- Se o conteúdo cabe no journal, a troca é um único commit (tudo ou nada). Se não cabe, há commits parciais, e o backup preventivo, já conferido, desfaz tudo em caso de falha.
- A mensagem final diz o que de fato ocorreu: save não alterado, save recuperado, ou save danificado com o caminho da cópia (mostrado mesmo se o usuário cancelou).
- Limite conhecido: a comparação de conteúdo usa só arquivos. Mudar apenas pastas vazias não gera um backup novo.
- Validação: 67 testes C++ (1005 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros. Nove bugs reintroduzidos, todos pegos (ver a correção no registro do bloco 8). O cálculo do journal precisa ser confirmado no console.

### Bloco 4

- Toda resposta fora de 2xx é falha, com mensagem em português e o código HTTP. Token vencido é renovado no meio da operação; limite de requisições e erro temporário são repetidos.
- O arquivo é enviado uma vez só: o histórico é uma cópia feita pelo próprio Drive, o que corta pela metade os dados enviados. Se a cópia for recusada, o app reenvia o arquivo.
- Se o histórico falhar, o usuário é avisado, a pendência fica gravada e o próximo backup a resolve, mesmo depois de fechar o app.
- Depois de uma falha, a referência local não muda e nenhuma versão antiga é apagada.
- Falha de consulta nunca vira "não existe": arquivo e pasta não são duplicados, nem quando a resposta do servidor se perde.
- Se uma conexão reaproveitada cair, a libcurl consegue recomeçar o envio (a camada curl em si só foi compilada; falta exercitá-la no console).
- Validação: 76 testes C++ (1241 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros. Nove bugs reintroduzidos, todos pegos (ver a correção no registro do bloco 8).

### Bloco 5

- Cada perfil tem o próprio arquivo (`save_<TitleID>_<perfil>.zip`), histórico e data de último sync.
- Os backups antigos, sem dono no nome, continuam visíveis e não são alterados. Em lote eles só preenchem um save que não existe.
- Backup de outro perfil ou de outro console aparece com aviso e só é restaurado individualmente, com confirmação.
- Depois da atualização, o primeiro backup de cada jogo é enviado uma vez, para criar o arquivo novo ao lado do antigo.
- Validação: testes próprios e quatro bugs reintroduzidos, todos pegos (ver a correção no registro do bloco 8).

### Bloco 6

- O app só altera pasta e tokens no `config.json`. Opções do usuário e campos desconhecidos são gravados de volta exatamente como estavam.
- Arquivo com erro de sintaxe nunca é sobrescrito; o app avisa que ele precisa ser corrigido.
- A gravação usa um temporário e uma cópia `.bak`. Se a energia cair no meio, a configuração é recuperada na abertura seguinte.
- Backup bloqueado por queda brusca de tamanho pode ser liberado na tela de resumo, em dois passos.
- Validação: testes próprios e quatro bugs reintroduzidos, todos pegos (ver a correção no registro do bloco 8).

### Bloco 7

- O login Google roda em segundo plano. Com o servidor mudo, abrir e cancelar a tela leva menos de 0,3 s no teste.
- O progresso do download avança mesmo quando o servidor não informa o tamanho.
- Cancelar aparece como "Operação Cancelada", não conta como falha e não deixa arquivos temporários.
- O texto fixo que afirmava uma verificação de integridade foi trocado pelo local dos logs.
- Quem vê a operação terminar já encontra o resultado completo (300 repetições no teste).
- Validação dos blocos 5 a 7: 92 testes C++ (1660 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros. Quatro bugs reintroduzidos neste bloco, todos pegos (ver a correção no registro do bloco 8).

### Bloco 8

- "Histórico" em Gerenciar por Jogo, ou (-) na lista da nuvem, abre as versões do jogo: histórico do Drive e cópias do cartão SD em uma lista só, da mais nova para a mais antiga.
- Sem internet, as cópias do cartão SD continuam disponíveis, com aviso no topo.
- Restaurar uma versão antiga pede a mesma confirmação, guarda antes uma cópia do save atual e não muda a referência de sincronização.
- Só as linhas visíveis são copiadas ao desenhar a tela, não a lista inteira.
- Telas conferidas em imagem (1280x720).
- **Correção dos registros anteriores:** a ferramenta que reintroduz bugs usava cópias incompletas do projeto a partir do bloco 2, e por isso marcava tudo como "pego". Com a cópia completa e uma linha de base verde obrigatória, as 45 tentativas dos blocos 2 a 8 foram refeitas: 6 escapavam dos testes. Os testes foram reforçados e agora as 45 são pegas. Nenhuma delas revelou erro no código do app.
- Validação: 98 testes C++ (1439 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros.

### Bloco 9

- Saves do console (ex.: Animal Crossing) aparecem na lista com a marca "(save do console)", entram no backup completo e voltam para o lugar certo na restauração.
- `sync.log` e `restore.log`: 256 KB cada, mais uma geração anterior. Antes cresciam sem limite.
- Ficam as 5 cópias preventivas mais novas de cada save. A recém-criada nunca é apagada, mesmo com o relógio do console atrasado. As cópias antigas sem perfil no nome não são tocadas.
- `LICENSE` (GPL-3.0) adicionado ao repositório. A mudança que tira o download de certificados do pacote de release e inclui a licença nele está pronta, mas não foi na v0.5.0: o envio de alterações em workflows exige uma permissão extra no login do GitHub.
- O ID da pasta do Drive saiu dos scripts e do harness; agora vem do `config.json` local. Ele continua no histórico do Git, mas não dá acesso a nada sozinho.
- README, harness e CHANGELOG descrevem só o que o app faz hoje.
- Um teste falhou uma vez durante a validação e não voltou a falhar em 20 execuções. O provável motivo é o Windows segurando a pasta do teste anterior; a preparação dos testes agora confere isso e tenta de novo.
- Validação: 101 testes C++ (1472 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros. Sete bugs reintroduzidos, todos pegos.

### Bloco 10

- **Problema encontrado e corrigido:** com `max_snapshots: 0`, que o README descreve como "guardar tudo", o app mantinha só 1 versão recente e 8 semanais e mandava o resto para a lixeira. Agora 0 guarda tudo.
- Os testes de decisão e de data conferiam cópias da lógica escritas dentro do próprio teste. Agora usam o código do app; a decisão em lote e a trava de relógio são testadas em uma restauração completa.
- Histórico testado de ponta a ponta: limite, guardar tudo e `dry_run`.
- Respostas 403, 500, 503 e rede caída já tinham sido cobertas nos blocos 2 e 4, com o motor real e um Drive simulado.
- Removidos: atualização remota da lista de nomes de jogos (nunca era chamada), regras antigas de histórico, leitor de JSON duplicado, estados sem uso e os arquivos `npdm.json` e `toolbox.json` do daemon abandonado.
- **Continua como estava:** boa parte dos testes de integração em Python simula o app em vez de executá-lo. Eles passam, mas não provam nada sobre o código C++; a cobertura real está nos testes C++.
- Validação: 100 testes C++ (1481 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros. Três bugs reintroduzidos, todos pegos.

### Bloco 11

- Pico de memória medido com um save de 32 MB que não comprime: **cerca de 2 MB no backup** (uma parte do envio) e **97 KB na restauração**. A conta inclui o código do app e deixa de fora a zlib (algumas centenas de KB) e a libcurl. O limite virou teste permanente: se alguém carregar um save inteiro na memória, a validação falha.
- Ícones dos jogos: cada um ocupa 256 KB e nunca era liberado. Agora ficam só os 32 mais recentes, até 8 MB.
- A tela esperava o vsync e mais 16 ms fixos por quadro, o que pode limitar a interface a cerca de 30 quadros por segundo. Agora só o vsync controla o ritmo, com uma pausa de segurança caso ele não ocorra.
- A tela de restauração calcula cada save uma vez, e de novo apenas se o jogo gravar algo (feito no bloco 1).
- Validação: 102 testes C++ (1498 asserções), 17 de integração (1 pulado), compilação estrita e libnx sem erros. Quatro bugs reintroduzidos, todos pegos.
