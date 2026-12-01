# Changelog

Todas as alterações notáveis deste projeto são documentadas neste arquivo.

O formato baseia-se em [Keep a Changelog](https://keepachangelog.com/pt-BR/1.0.0/) e este projeto adere ao [Semantic Versioning](https://semver.org/lang/pt-BR/).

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
