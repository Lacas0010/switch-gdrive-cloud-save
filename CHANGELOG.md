# Changelog

Todas as alterações notáveis deste projeto são documentadas neste arquivo.

O formato baseia-se em [Keep a Changelog](https://keepachangelog.com/pt-BR/1.0.0/) e este projeto adere ao [Semantic Versioning](https://semver.org/lang/pt-BR/).

## [0.5.1] - 2026-12-24

### Atenção ao atualizar
- **Quem está na 0.4.2 ou na 0.5.0 precisa instalar esta versão manualmente:** copie o `gdrive-sync.nro` para `sdmc:/switch/gdrive-sync/`, substituindo o antigo. O atualizador dessas versões falha com "Falha ao criar backup de segurança (.bak)". Suas configurações são mantidas.
- As mudanças da 0.5.0 ainda estão em teste no console. Antes de usar, faça uma cópia dos seus saves com o JKSV.

### Fixed
- O atualizador não conseguia trocar o `.nro`, porque o próprio app mantinha o arquivo aberto desde a 0.4.2.

## [0.5.0] - 2026-12-24

### Atenção ao atualizar
- **Esta versão passou nos testes automáticos, mas ainda não foi testada em um console.** Antes de usar, faça uma cópia dos seus saves com o JKSV e comece por um jogo de teste.
- O backup principal passa a ser `save_<TitleID>_<Perfil>.zip`. Os arquivos antigos continuam no Drive e podem ser restaurados; o primeiro backup envia cada save uma vez com o nome novo.

### Added
- Versões do jogo: restaurar backups antigos do Drive e as cópias feitas no cartão SD antes de cada restauração (estas funcionam sem internet).
- Saves do console (ex.: Animal Crossing).
- Confirmação na tela para enviar um save bloqueado por queda de tamanho.
- Arquivo `LICENSE` (GPL-3.0).

### Fixed
- Falha ao abrir um save não cria mais uma partição nova nem é tratada como "save inexistente".
- "Restaurar Todos" não substitui saves em conflito ou mais novos no console, e toda restauração pede confirmação.
- O `.zip` é conferido por completo antes da restauração; se ela falhar ou for cancelada, o save original é mantido ou recuperado.
- Arquivo ilegível faz o backup falhar, em vez de gerar um `.zip` incompleto.
- Respostas de erro do Drive não são mais contadas como envio concluído, e falhas de consulta não criam arquivos ou pastas duplicados.
- Saves de perfis diferentes não dividem mais o mesmo arquivo no Drive.
- `max_snapshots: 0` guarda todo o histórico, como documentado. Antes, versões antigas iam para a lixeira do Drive.
- `config.json` não perde credenciais nem campos quando a leitura ou a gravação falha.
- O login no Google não trava mais a tela, e o download mostra o progresso.

### Changed
- Menos memória: no máximo 32 ícones de jogos carregados por vez.
- A tela não espera mais 16 ms além do vsync a cada quadro.
- `sync.log` e `restore.log` têm tamanho máximo, e ficam as 5 cópias preventivas mais recentes de cada save.

## [0.4.2] - 2026-12-11
### Security
- **TLS Estritamente Fail-Closed (`Network::applyTlsPolicy` / `Network::applyReusableCurlDefaults`):** Removido completamente qualquer fallback que definia `CURLOPT_SSL_VERIFYPEER = 0L` ou `CURLOPT_SSL_VERIFYHOST = 0L` em `curl_session.cpp`, `updater.cpp` e clientes de rede; verificação de certificado e hostname (`1L` / `2L`) agora é incondicional.
- **CA Bundle Embutido em `romfs:/cacert.pem`:** Adicionado `gui/romfs/cacert.pem` (bundle Mozilla/cURL) embutido diretamente no `.nro` via `ROMFS := romfs` (`--romfsdir`) no `gui/Makefile` e inicializado via `romfsInit()`/`romfsExit()` em `src/main.cpp`. No Switch, overrides opcionais em `sdmc:/` mantêm prioridade sobre `romfs:/cacert.pem`, e a ausência de um CA bundle válido aborta a requisição de forma segura (*fail-closed*).
- **Atualização do `SECURITY-REVIEW.md`:** Achado `HIGH` de fallback TLS marcado como **RESOLVIDO**, correção do Stage 2 documentada e limitações aceitas da plataforma mantidas com transparência.

### Fixed
- **QA Stage 2 (`-Werror=unused-result`):** Tratamento explícito dos retornos de `std::fread` em `tests/unit/test_zip_slip.cpp` (`readFileText`) e de escritas em `src/core/sync_engine.cpp`, com `-Werror=unused-result` ativo em `STRICT_CXX_FLAGS` no `tests/run_tests.py`.

### Changed
- **Configuração TLS Unificada & Novos Testes:** Centralização de TLS/CA resolution em `src/network/curl_session.*` reutilizada por `DriveClient`, `Updater` e `TitleResolver`, acompanhada de novos testes Catch2 (`tests/unit/test_tls_security.cpp`).

## [0.4.1] - 2026-12-11

### Security
- **Proteção contra Zip Slip em `ZipUtil` (`isSafeArchiveEntryPath`, `resolveSafeExtractPath`):** Pré-validação fail-closed de todo o Diretório Central antes da criação de pastas/arquivos, rejeitando traversal (`..`, `.`), barras invertidas (`\`), bytes nulos, caminhos absolutos (`/`), prefixos de dispositivo (`sdmc:/`, `C:/`) e colisões de prefixo (`/dest` vs `/dest_evil`), com limpeza RAII de parciais e registro `[SECURITY]` em `sync.log` (coberto por `tests/unit/test_zip_slip.cpp`).
- **Validação Criptográfica SHA-256 no Auto-Updater (Fail-Closed):** O workflow `.github/workflows/release.yml` passa a gerar e anexar `gdrive-sync.nro.sha256` (`sha256sum`) em cada release. O `Network::Updater` exige o asset `.sha256` (download limitado a 4 KB), verifica o hash SHA-256 em streaming (`Storage::Sha256` em blocos de 64 KB) junto à validação `NRO0`/tamanho e aborta removendo `.tmp` em qualquer divergência, corrupção ou ausência (coberto por `[updater][sha256]`).
- **Documentação de Segurança & Uso Responsável (`README.md`):** Adicionada a seção *Segurança & Boas Práticas* detalhando armazenamento em texto plano no cartão SD (`config.json`), escopo restrito `drive.file`, revogação de acesso OAuth e recomendação de teste real + cópia paralela inicial via JKSV.

### Fixed
- **Gate de QA Estrito (`-Werror=format-truncation` no GCC Linux):** Eliminação na raiz de riscos de truncamento de buffers `snprintf` em `sync_intelligence.cpp`, `log.cpp`, `time_util.cpp`, `save_manager.cpp`, `sync_manifest.cpp`, `drive_client.cpp`, `updater.cpp`, `space_guard.cpp`, `screen_restore.cpp`, `screen_select.cpp` e `screen_main.cpp`, correção de `#ifdef __SWITCH__` em `texture_cache.cpp` (`-Werror=unused-function`), preservação correta dos caches de sessão em `DriveClient` e ativação permanente de `-O2 -Werror=format-truncation` em `tests/run_tests.py`.

### Changed & Removed
- **Faxina de Código Legado:** Removidos 30 arquivos mortos dos diretórios `source/` (11 arquivos do antigo sysmodule) e `gui/source/` (19 arquivos de UI legada); `Makefile` raiz atualizado para delegar diretamente a `gui/Makefile`, e `tests/unit/{Makefile,CMakeLists.txt}` alinhados para compilar diretamente contra `src/`.

## [0.4.0] - 2026-12-11

### Added
- **Deduplicação por SHA-256 & Trava Anti-Save Corrompido (`Storage::Sha256`, `Core::evaluateUploadGuard`, `ZipUtil::verifyZipIntegrity`):** Cálculo determinístico de hash SHA-256 sobre o conteúdo real dos arquivos de save (independente de timestamps do `.zip`), pulo automático de saves idênticos via `appProperties.sha256` / `manifest.json`, validação pré-upload de integridade PKZIP e bloqueio de uploads com queda brusca de tamanho (`> 30%`, configurável via `max_size_drop_percent` / `GDRIVE_SYNC_MAX_SIZE_DROP_PERCENT` e sobreponível via `--force` / `GDRIVE_SYNC_FORCE=1`).
- **Rotação Inteligente de Histórico (`Core::evaluateRetentionPolicy`):** Política por `Title ID` mantendo os `5` snapshots mais recentes (`max_snapshots`) + `1` snapshot semanal ISO-8601 distinto por até `8` semanas (`max_weekly_snapshots`), envio seguro de excedentes para a lixeira (`PATCH {"trashed": true}`), paginação completa via `nextPageToken`, proteção contra remoção do último backup ou após falha de upload e modo de simulação `--dry-run` (`GDRIVE_SYNC_DRY_RUN=1`).
- **Resolução de Nomes de Jogos nos Logs (`Utils::TitleResolver`):** Tradução padronizada para `Nome do Jogo [TITLE_ID]` (com fallback seguro `Título Desconhecido [TITLE_ID]`), arquivo de overrides `custom_titles.json` com prioridade máxima (incluindo entradas de exemplo para *Pokémon Legends: Z-A* e *Pokémon Pokopia*) e cache local enxuto `titledb_cache.json` com atualização remota opcional em streaming e fallback offline silencioso.
- **Cobertura Automatizada Ampliada:** Novos testes unitários Catch2 e testes de integração HTTP/E2E cobrindo deduplicação SHA-256, retenção semanal + paginação, resolução de Title IDs, otimizações de streaming e validação sintática dos workflows do GitHub Actions.

### Changed
- **Otimização de Memória & Streaming (Nintendo Switch / Applet Mode):** Upload multipart `< 5 MB` em streaming direto de `FILE*` via `CURLOPT_READFUNCTION` (eliminando picos transitórios de ~10 MB), parser JSON incremental byte-a-byte (`TitleDbStreamParser`) descartando metadados pesados de `titledb` on-the-fly, e cálculo simultâneo de SHA-256 + CRC32 (`ZipUtil::calculateDirectoryDigest`) + `ZipUtil::zipDirectory` em passe único de Deflate sem pré-leitura.
- **API do Google Drive Enxuta & Cache de Sessão:** Cache de expiração do access token OAuth (`expires_in` com margem de 120s e invalidação automática em HTTP 401), cache de IDs de pastas em sessão, `?fields=id` / `&fields=id` nas operações de criação/atualização/lixeira e `DriveClient::urlEncode` em C++ puro sem alocar handles `CURL*`.
- **Build Release & Higiene de I/O:** `gui/Makefile` simplificado com regra implícita `%.o: %.cpp`, flags de release `-O2 -Wall -Wextra -ffunction-sections -fdata-sections` e `-Wl,--gc-sections,-s` (`DEBUG=1` opt-in para `-g`), escrita atômica em `SaveManager::saveTimestamps()` e sanitização de caracteres de controle nos logs (`sync.log` / `restore.log`).

## [0.3.0] - 2026-12-02

### Added
- **Blindagem de Hardware & Espaço (`Core::AutoSleepGuard` e `Storage::SpaceGuard`):** Bloqueio RAII aninhado contra auto-sleep (`appletSetAutoSleepDisabled`) durante backups, restaurações e atualizações; inspeção prévia do tamanho descomprimido PKZIP (`ZipUtil::inspectZipUncompressedSize`) e checagem preventiva de espaço livre no SD/NAND com aborto não-destrutivo antes de sobrescrever `save:/`.
- **Rede Otimizada (`Network::CurlSharePool` e `Network::ResumableUpload`):** Pool compartilhado `CURLSH` (DNS/SSL) com reutilização persistente de handles `CURL*` e TCP keep-alive; protocolo `uploadType=resumable` em blocos de 2 MB para saves >= 5 MB com retentativas e recuperação `308`/`503`.
- **Sincronização Inteligente (`appProperties`, Manifesto & Snapshot GC):** Cálculo CRC32 determinístico de diretório em streaming (`ZipUtil::calculateDirectoryCrc32`), manifesto local atômico (`Storage::SyncManifest`), pulo automático de saves inalterados (`Inalterados (pulados)` no resumo pós-operação), matriz de 5 estados com detecção de **Conflito divergente** e confirmação explícita em *Restaurar da Nuvem*, além de rotação automática de snapshots antigos configurável via `max_snapshots` (padrão `5`).
- **Cache de Camada Estática (60 FPS):** Buffer persistente `m_staticCache` com chaveamento FNV-1a (`beginStaticLayer`/`endStaticLayer`) separando elementos estáticos e dinâmicos em todas as telas e modais, reduzindo redraws de CPU em `1280×720` e `1920×1080`.
- **Suíte Local Host-First & Servidor Mock Drive v3:** Runner unificado (`python tests/run_tests.py` / `./tests/run_tests.sh`) com validação estrita `-Werror` em todo `src/`, testes Catch2 unitários e de equivalência pixel a pixel (`unit_core` + `unit_ui_cache`) e servidor HTTP mock local da Google Drive API v3 em `pytest`.

### Changed
- **Auto-Updater Legível (`Updater::formatReleaseNotes` + `FontRenderer::wrapText`):** Sanitização de notas de release em Markdown (removendo marcações sem corromper `snake_case`) e quebra de linha proporcional medida em pixels com suporte à rolagem por direcional e Touchscreen no `UPDATE_MODAL`.
- **Parser JSON Brace-Depth (`DriveClient`):** Extração robusta de `appProperties` aninhado em respostas da Google Drive API v3 mantendo retrocompatibilidade integral com backups legados sem metadados estendidos.
- **Previews Atualizadas:** Atualização das capturas em `previews/` e `screenshot.jpg` refletindo o indicador de `Conflito divergente`, contador `Inalterados (pulados)` e notas sanitizadas no modal de atualização.

---

## [0.2.2] - 2026-12-01

### Added
- **Biblioteca de Ícones Vetoriais Procedurais (`UI::Icons`):** 23 ícones escaláveis em grade virtual 24×24 desenhados proceduralmente em software com anti-aliasing SDF (zero assets externos ou RomFS), cobrindo nuvem, rede, navegação, controles, status/segurança e entidades de diagnóstico.
- **Micro-Animações Nativas a 60 FPS:** Interpolação suave do cursor pulsante (`FocusLerp`), feedback visual de seleção/toque (`PressFlash`), halo pulsante no indicador de status conectado e efeito shimmer nas barras de progresso.
- **Pílulas Comparativas & Marcas d'Água:** Pílulas de comparação em *Restaurar da Nuvem* (`Novo no console`, `Nuvem mais nova`, `Local mais recente`, `Sincronizado`) e marcas d'água recortadas (`ScopedRoundedClip`) nos cards principais da Home.

### Changed
- **Polimento Visual Horizon OS Native:** Substituição integral de indicadores ASCII/placeholder (`^`, `v`, `->`, `•`) por ícones vetoriais em todas as telas e modais (Home, Configurações, Gerenciar por Jogo, Restaurar da Nuvem, OAuth, Guia & Ajuda, Resumo Pós-Operação e Auto-Updater).
- **Previews Atualizadas:** Regeneração completa de todas as capturas em `previews/` e `screenshot.jpg` na resolução nativa de 1280×720.

---

## [0.2.1] - 2026-12-01

### Added
- **Auto-Updater Nativo (`Network::Updater`):** Verificação assíncrona de novas releases diretamente na API oficial do GitHub (`Lacas0010/switch-gdrive-cloud-save`), com resolução dinâmica do caminho em execução via `argv[0]` e suporte a carregamento automático pós-update via `envSetNextLoad`.
- **Comparação SemVer Anti-Downgrade & Streaming Seguro:** Parsing de versão semântica (`vX.Y.Z`) garantindo atualizações apenas quando `remote > current`, download em streaming com cancelamento em tempo real (`(B)`) e validação binária estrita do cabeçalho `NRO0` (compatível com seção `ASET` anexada).
- **Substituição Atômica com Rollback:** Troca segura em cartão SD via `<target>.tmp` e `<target>.bak`, restaurando automaticamente a versão anterior em caso de erro e limpando artefatos órfãos no boot.
- **Integração UI/UX Horizon OS Native:** Modal dedicado `UPDATE_MODAL` com comparativo de versões, tamanho do download, notas da release, barra de progresso `#00C3E3`, suporte a Touchscreen e opção manual **Verificar Atualizações** em **Configurações (`[-]`)**.

---

## [0.2.0] - 2026-12-01

### Added
- Redesign completo da interface gráfica seguindo a linguagem visual nativa do Horizon OS (tema escuro `#2D2D2D` / `#242424`, cursor pulsante `#00C3E3` ↔ `#66F0FF`, escala dinâmica 720p Portátil / 1080p Dock e rodapé padronizado alinhado à direita).
- Home reestruturada em **Bento Grid Assimétrico** com vitrine horizontal de miniaturas reais dos jogos (`ns:app`), perfil ativo via `accountGetProfile`, navegação 2D e banner automático para pareamento quando não vinculado.
- Tela dedicada de **Restauração Seletiva** comparando data (BRT UTC-3) e tamanho entre Google Drive e Switch, com atualização assíncrona em lote ou jogo a jogo.
- Suporte completo à tela sensível ao toque (Touchscreen) em todas as telas, cards, listas roláveis, rodapés e modais.
- Tela de **Configurações** em 2 colunas com gerenciamento de conta Google e bloco de **Diagnóstico do Sistema** (resolução atual, status da trava RTC e verificação CRC32).

### Changed
- Suporte à descompressão NACP do Horizon OS 19.x/20.x+ (`titles_data_format == 1` via raw DEFLATE) e sanitização UTF-8 com prioridades de idioma.
- Parser JSON em `listDriveSaves` e `listGameVersions` ajustado para respostas formatadas da Google Drive API v3, e criação/cascata automática de partição `save:/` via `fsCreateSaveDataFileSystem` durante restaurações em perfis sem save prévio.
- Horários exibidos na interface padronizados para o fuso UTC-3 (BRT).

### Fixed
- Correções de inicialização do display (`pl:u` com fallback System e contingência bitmap 8x16), socket `libnx` (`socketInitializeDefault()`), debounce do botão `(+)` e cabeçalhos OAuth em `httpGet`.

---

## [0.1.1] - 2026-11-03

### Added
- Modal dedicado de "Guia do Utilizador & Ajuda" (`HELP_MODAL`) acionado pelo botão `(X)` no menu principal.
- Modal estruturado de resumo pós-operação com validação CRC32 e contorno temático de sucesso.

### Changed
- Padronização completa de todos os modais da interface gráfica na tipografia vetorial oficial (`pl:u`, `PlSharedFontType_Standard`), eliminando renderizadores bitmap legados.
- Suporte e normalização integral de caracteres acentuados em português (UTF-8) em todos os textos da UI.
- Refatoração dos textos de suporte e ajuda para redação técnica, limpa e objetiva.

---

## [0.1.0] - 2026-11-03

### Added
- Interface gráfica com renderização vetorial utilizando a fonte oficial compartilhada do Horizon OS (`pl:u`, `PlSharedFontType_Standard`) via `stb_truetype`.
- Resolução e escala dinâmica (1280x720 Handheld / 1920x1080 Docked) adaptada via `appletGetOperationMode()`.
- Extração oficial de metadados e ícones JPEG de jogos via serviço `ns:app` (`nsGetApplicationControlData`), com cache de texturas permanente em memória ($O(1)$).
- Restauração transacional em `save:/` com geração prévia de backup local de segurança (`<TitleID>_before_restore_<ts>.zip`) e rollback automático.
- Trava de segurança temporal RTC (`MIN_SANE_RTC_TIMESTAMP`): bloqueio preventivo de restaurações automáticas caso o relógio do Switch esteja descalibrado (< 2025).
- Suíte automatizada de testes cobrindo testes unitários em C++ (Catch2), testes de integração de API (Pytest) e cenários de recuperação de desastres (queda de pacotes e corrupção).
- Arquitetura de código em camadas desacopladas (`core`, `network`, `storage`, `ui`, `utils`) com gerenciamento de recursos via RAII estrito.

### Changed
- Menu principal reestruturado em layout de 2 colunas: painel lateral com status real e painel de ações de rotina.
- Tela de configurações isolada da navegação diária (acessível via `[-]` ou `[Y]`).
- Processamento pesado de I/O de disco e transferências de rede delegado para thread de trabalho assíncrona, assegurando 60 FPS contínuos no loop de UI.
- Cliente de rede padronizado com timeouts progressivos (`CURLOPT_CONNECTTIMEOUT`, `CURLOPT_LOW_SPEED_LIMIT`) e callback de cancelamento gracioso via botão `(B)`.
- Documentação técnica consolidada em padrão neutro e profissional.

### Removed
- Remoção definitiva de métricas, textos promocionais e jargões defensivos da interface e da documentação.

---

## [0.0.8] - 2026-10-25

### Changed
- Transição da arquitetura para operação 100% sob demanda: desativação do sysmodule persistente em segundo plano, liberando o System Memory Pool do Atmosphère (`pool_partition: 2`) e eliminando disputas de heap com outros overlays do sistema.
- Execução de tarefas de backup e restauração consolidada na aplicação gráfica Homebrew (`.nro`).

---

## [0.0.7] - 2026-10-18

### Added
- Renovação proativa do token OAuth 2.0 antes de requisições de listagem e envio na Google Drive API v3.
- Ordenação estrita de consultas por data de criação (`&orderBy=createdTime`), prevenindo a criação indevida de pastas duplicadas no Drive.
- Recuperação automática de arquivos presentes na lixeira através de `PATCH {"trashed": false}`.
- Sincronização em Lockstep: persistência paralela do arquivo raiz (`save_<TitleID>.zip`) e do snapshot histórico imutável (`<TitleID>_<AccountUid>_<TimestampUTC>_<CRC32>.zip`).

---

## [0.0.6] - 2026-10-10

### Added
- Implementação da máquina de estados determinística (`SyncState`) para controle de ciclo de vida de operações de save.
- Integração ao fluxo OAuth 2.0 Device Authorization Grant (RFC 8628), com pareamento via código em `google.com/device`.
- Buffers de compactação zlib em streaming contínuo padronizados em blocos de 32 KB para redução de consumo de memória.
