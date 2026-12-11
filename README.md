# gdrive-sync

Cliente Homebrew para backup e restauração de dados de saves do Nintendo Switch no Google Drive.

<p align="center">
  <img src="https://img.shields.io/badge/Vers%C3%A3o-v0.4.2-34A853?style=flat-square" alt="Versão v0.4.2" />
  <img src="https://img.shields.io/badge/Plataforma-Nintendo%20Switch-E60012?style=flat-square" alt="Nintendo Switch" />
  <img src="https://img.shields.io/badge/CFW-Atmosph%C3%A8re%201.7%2B-00D2FF?style=flat-square" alt="Atmosphere" />
  <img src="https://img.shields.io/badge/Licen%C3%A7a-GPL--3.0-blue?style=flat-square" alt="Licença GPL-3.0" />
</p>

<p align="center">
  <img src="screenshot.jpg" alt="Interface Gráfica do gdrive-sync" width="800" />
</p>

---

## Funcionalidades

- **Deduplicação por SHA-256 & Trava Anti-Save Corrompido:** Hash `SHA-256` determinístico do conteúdo real dos arquivos de save (independente de timestamps do `.zip`) salvo em `appProperties.sha256` e `manifest.json` para pular saves inalterados, aliado à validação PKZIP pré-upload (`ZipUtil::verifyZipIntegrity`) e bloqueio automático contra quedas bruscas de tamanho (`> 30%`, configurável via `max_size_drop_percent` e sobreponível com `--force`).
- **Backup Completo e Seletivo (Sync Inteligente Lockstep):** Compactação Deflate em streaming e sincronização em estrutura Lockstep (arquivo raiz mutável `save_<TitleID>.zip` e snapshots históricos imutáveis), cálculo simultâneo de SHA-256 + CRC32 (`ZipUtil::calculateDirectoryDigest`), detecção de **Conflito divergente** com confirmação explícita e contagem de `Inalterados (pulados)`.
- **Rotação Inteligente de Histórico (`Retention Policy`):** Mantém automaticamente por `Title ID` os **5 snapshots mais recentes** (`max_snapshots`) + **1 snapshot semanal ISO-8601 distinto por até 8 semanas** (`max_weekly_snapshots`), enviando excedentes com segurança para a lixeira (`PATCH {"trashed": true}`), com paginação completa (`nextPageToken`), proteção contra apagar o último backup ou após falhas de upload e simulação `--dry-run`.
- **Resolução de Nomes de Jogos nos Logs (`TitleResolver`):** Traduz cada `Title ID` para `Nome do Jogo [TITLE_ID]` em `sync.log` e `restore.log`, com prioridade máxima para overrides em `custom_titles.json`, cache local enxuto em `titledb_cache.json`, atualização remota opcional em streaming e fallback silencioso offline para `Título Desconhecido [TITLE_ID]`.
- **Restauração Transacional, SpaceGuard, Anti-Zip Slip e Rollback:** Inspeção prévia PKZIP de tamanho descomprimido, checagem preventiva de espaço livre no SD/NAND (`SpaceGuard`) e sanitização estrita de caminhos de entrada contra *Zip Slip* antes da extração. Cria backup preventivo local antes de sobrescrever `save:/` e executa rollback automático em caso de erro.
- **Blindagem de Hardware & Trava RTC:** Bloqueio RAII contra auto-sleep do console (`AutoSleepGuard`) durante transferências e atualizações, aliado à trava temporal `MIN_SANE_RTC_TIMESTAMP` (< 2025) contra sobrescritas com relógio descalibrado.
- **Leveza & Rede Otimizada (`CURLSH` + TLS Fail-Closed + Streaming):** Upload multipart `< 5 MB` em streaming direto de `FILE*` (sem pico de RAM), protocolo `uploadType=resumable` em blocos de 2 MB para saves `>= 5 MB` com recuperação `308`/`503`, validação TLS estritamente *fail-closed* (`VERIFYPEER=1`, `VERIFYHOST=2`) com CA bundle embutido em `romfs:/cacert.pem`, parser JSON em streaming para `titledb`, cache de token OAuth e de pastas em sessão, e `?fields=id` nas respostas da API.
- **Auto-Updater Nativo (GitHub Releases + SHA-256):** Verificação assíncrona com regra SemVer anti-downgrade, sanitização de release notes Markdown com quebra de linha por pixel e rolagem no modal, verificação fail-closed de cabeçalho `NRO0`, tamanho e checksum criptográfico `.nro.sha256` em streaming, substituição atômica e recarga via `envSetNextLoad`.
- **Autenticação OAuth 2.0 Nativa (Device Flow):** Pareamento seguro via código de ativação em `google.com/device` (RFC 8628) e recuperação automática de pastas/arquivos na lixeira (`PATCH {"trashed": false}`).
- **Interface Gráfica Horizon OS Native (60 FPS):** Ícones vetoriais SDF sem sprites/imagens externas, micro-animações, Touchscreen completo, cache persistente de camada estática validado pixel a pixel em `1280x720` (Portátil) e `1920x1080` (Dock), com extração de ícones via `ns:app`.
- **Execução Assíncrona Não-Bloqueante:** Processamento de I/O e transferências em threads dedicadas, com suporte a cancelamento imediato a qualquer momento pelo botão `(B)`.

---

## Requisitos

- Nintendo Switch desbloqueado rodando **Atmosphère 1.7.0 ou superior**.
- Conexão Wi-Fi ativa.
- Bloqueio de telemetria da Nintendo configurado (DNS MITM via `atmosphere/hosts/default.txt` ou 90DNS).
- Projeto ativo no Google Cloud Console com a API do Google Drive habilitada.

---

## Instalação

Copie os arquivos para o cartão SD mantendo a seguinte estrutura:

```text
sdmc:/
 ├── switch/
 │    └── gdrive-sync/
 │         └── gdrive-sync.nro          # Aplicativo Homebrew executável
 └── config/
      └── gdrive-sync/
           ├── config.json              # Credenciais OAuth e configurações locais
           ├── custom_titles.json       # Overrides locais de Title ID -> Nome do Jogo (opcional)
           ├── titledb_cache.json       # Cache enxuto de Title IDs em streaming (opcional)
           ├── manifest.json            # Manifesto local SHA-256 / CRC32 (gerado automaticamente)
           ├── sync.log                 # Log de sincronização e retenção (gerado automaticamente)
           ├── restore.log              # Log de restauração transacional (gerado automaticamente)
           └── cacert.pem               # Override opcional de CAs TLS (bundle padrão já embutido em romfs:/cacert.pem no .nro)
```

> [!TIP]
> Execute o aplicativo preferencialmente via **Title Override** (segurando o botão `[R]` ao abrir qualquer jogo instalado) para disponibilizar o heap completo de memória para o Homebrew Menu.

---

## Configuração Inicial

### Passo 1: Obter Credenciais no Google Cloud Console

1. Acesse o [Google Cloud Console](https://console.cloud.google.com/) e crie um novo projeto (ex: `Switch Cloud Save`).
2. Acesse **APIs e Serviços** > **Biblioteca**, procure por **Google Drive API** e clique em **Ativar**.
3. Acesse **APIs e Serviços** > **Tela de consentimento OAuth**:
   - Selecione o tipo de usuário **Externo** e clique em **Criar**.
   - Preencha o nome da aplicação e o seu e-mail de contato.
   - Na aba **Escopos**, adicione o escopo: `https://www.googleapis.com/auth/drive.file`.
   - Na aba **Usuários de teste**, adicione o endereço de e-mail da sua conta Google.
4. Acesse **APIs e Serviços** > **Credenciais**:
   - Clique em **+ Criar Credenciais** > **ID do cliente OAuth**.
   - No campo **Tipo de aplicativo**, selecione **TVs e dispositivos de entrada limitada**.
   - Copie o **Client ID** e o **Client Secret** gerados.

### Passo 2: Inserir Credenciais no Console

Insira os valores obtidos no arquivo `sdmc:/config/gdrive-sync/config.json`:

```json
{
  "client_id": "SEU_CLIENT_ID.apps.googleusercontent.com",
  "client_secret": "SEU_CLIENT_SECRET",
  "folder_name": "Switch Saves",
  "folder_id": "",
  "access_token": "",
  "refresh_token": "",
  "max_snapshots": 5,
  "max_weekly_snapshots": 8,
  "max_size_drop_percent": 30
}
```

*Também é possível validar a conexão com a API e iniciar o pareamento OAuth 2.0 pelas **Configurações** (`[-]`) ou pelo atalho direto de conta (`[Y]`).*

### Passo 3: Parear com o Dispositivo

1. Abra o **gdrive-sync** pelo Homebrew Menu.
2. Na tela principal, pressione **(Y)** (ou selecione o banner **Vincular Conta Google** quando não vinculado).
3. Um código de 8 dígitos será exibido na tela junto com o endereço de ativação.
4. No celular ou computador, acesse `https://www.google.com/device`, digite o código exibido e autorize o acesso.
5. O console detectará a autorização automaticamente e salvará as credenciais no SD.

---

## Segurança & Boas Práticas

> [!IMPORTANT]
> Leia as orientações abaixo antes de utilizar o **gdrive-sync** como único destino dos seus saves.

- **Validação TLS Fail-Closed & CA Bundle Embutido:** Todas as conexões HTTPS (`DriveClient`, `Updater` e `TitleResolver`) exigem validação estrita de certificado e hostname (`CURLOPT_SSL_VERIFYPEER=1`, `CURLOPT_SSL_VERIFYHOST=2`), utilizando o bundle de CAs oficial embutido em `romfs:/cacert.pem` dentro do `.nro` (ou override opcional em `sdmc:/config/gdrive-sync/cacert.pem`) e abortando caso nenhum CA válido esteja disponível.
- **Armazenamento Local em Texto Plano (`config.json`):** O Nintendo Switch não oferece um cofre/keychain nativo do sistema para aplicativos Homebrew de terceiros. Por essa limitação da plataforma, `client_secret`, `access_token` e `refresh_token` permanecem gravados em texto plano no arquivo `sdmc:/config/gdrive-sync/config.json`.
- **Escopo OAuth Estritamente Restrito (`drive.file`):** O aplicativo solicita apenas o escopo `https://www.googleapis.com/auth/drive.file`. Isso garante que o **gdrive-sync** enxerga e manipula exclusivamente os arquivos e pastas criados por ele mesmo — sem qualquer permissão de leitura ou escrita sobre o restante do seu Google Drive.
- **Proteja seu Cartão SD e Arquivo de Configuração:** Nunca compartilhe imagens do cartão SD nem envie `config.json` para terceiros, repositórios públicos ou fóruns de suporte.
- **Revogação Imediata em Caso de Perda, Roubo ou Venda:** Se perder o console/cartão SD ou repassá-los a terceiros, acesse imediatamente [Permissões da Conta Google](https://myaccount.google.com/permissions) e revogue o acesso do seu projeto OAuth.
- **Teste Real e Cópia Paralela Inicial (JKSV):** Antes de depender exclusivamente da nuvem, execute um teste completo de **backup seguido de restauração real** em um jogo de teste e mantenha uma cópia local paralela via **JKSV** durante os primeiros ciclos de uso.

---

## Utilização e Controles

### Tela Principal (Bento Grid & Touchscreen)

| Comando | Ação |
| :--- | :--- |
| **D-Pad / Analógico (4 direções)** | Navega pelo Bento Grid (`Backup Completo`, `Restaurar da Nuvem` e vitrine `Gerenciar por Jogo`) |
| **Tela Sensível ao Toque** | Tocar em qualquer card, botão do rodapé ou lista executa ou seleciona a ação diretamente |
| **Botão (A)** | Confirma a ação selecionada |
| **Botão (X)** | Abre o modal de Guia & Ajuda |
| **Botão (Y)** | Abre o fluxo de pareamento da Conta Google (OAuth 2.0) |
| **Botão (-)** | Abre a tela de Configurações e Diagnóstico do Sistema (resolução, trava RTC e CRC32) |
| **Botão (+)** | Encerra o aplicativo |

### Ações de Rotina:
- **Backup Completo:** Identifica todos os saves do usuário ativo e envia para a nuvem.
- **Restaurar da Nuvem:** Compara saves do Drive vs. console e restaura por título ou em lote.
- **Gerenciar por Jogo:** Vitrine com miniaturas `ns:app` e lista detalhada por título com envio individual e histórico.
- **Vincular Conta Google (`Y`):** Inicia o fluxo de pareamento OAuth Device Flow (`google.com/device`).

### Tela de Seleção por Jogo

| Comando | Ação |
| :--- | :--- |
| **D-Pad / Analógico Cima/Baixo** | Percorre a lista de jogos instalados |
| **Botão (A)** | Sincroniza o save do jogo selecionado |
| **Botão (X)** | Abre o histórico de versões e snapshots na nuvem |
| **Botão (B)** | Retorna para a Tela Principal |

### Modal de Operação em Andamento
- **Botão (B):** Cancela a transferência imediatamente sem corromper arquivos.

---

## Estrutura de Armazenamento no Google Drive

Os backups são organizados na pasta raiz configurada (padrão: `Switch Saves/`):

```text
Google Drive/
 └── Switch Saves/
      ├── save_01006F8002326000.zip                  # Snapshot raiz do título (atualizado via PATCH)
      └── 01006F8002326000/                         # Diretório do Title ID
           └── 0123456789ABCDEFFEDCBA9876543210/     # Diretório do Account UID
                ├── 01006F8002326000_..._1762164930_1A2B3C4D.zip # Versão histórica 1
                └── 01006F8002326000_..._1762165930_9F8E7D6C.zip # Versão histórica 2
```

---

## Configurações Avançadas, Overrides e Flags

### Overrides de Nomes de Jogos (`custom_titles.json`)

Para exibir nomes reais de jogos recém-lançados ou builds customizadas antes mesmo da lista pública do `titledb`, edite `sdmc:/config/gdrive-sync/custom_titles.json` (com prioridade máxima sobre o cache externo):

```json
{
  "0100F43008C44000": "Pokémon Legends: Z-A",
  "0100000000000001": "Pokémon Pokopia"
}
```

Se um `Title ID` não constar em `custom_titles.json` nem em `titledb_cache.json`, os logs registram com segurança `Título Desconhecido [TITLE_ID]` sem interromper o backup.

### Flags de Linha de Comando e Variáveis de Ambiente

| Opção / Variável | Descrição | Padrão |
| :--- | :--- | :--- |
| `--force` / `GDRIVE_SYNC_FORCE=1` | Sobrepõe a trava anti-corrupção caso um save tenha diminuído legitimamente mais que `max_size_drop_percent`. | Desativado |
| `--dry-run` / `GDRIVE_SYNC_DRY_RUN=1` | Simula a rotação de histórico registrando no log quais snapshots seriam mantidos (`recent_top5` / `weekly_snapshot`) ou enviados para a lixeira, sem alterar o Drive. | Desativado |
| `max_snapshots` | Quantidade de backups recentes mantidos por `Title ID` (`0` = retenção ilimitada). | `5` |
| `max_weekly_snapshots` / `GDRIVE_SYNC_MAX_WEEKLY_SNAPSHOTS` | Quantidade máxima de snapshots semanais ISO-8601 distintos preservados além dos 5 recentes. | `8` |
| `max_size_drop_percent` / `GDRIVE_SYNC_MAX_SIZE_DROP_PERCENT` | Percentual máximo de redução de tamanho permitido antes do bloqueio preventivo contra save truncado/corrompido. | `30` |

---

## Compilação do Código-Fonte

### Pré-requisitos

Instale o ambiente [devkitPro](https://devkitpro.org/) com a toolchain do Nintendo Switch:

```bash
dkp-pacman -S switch-dev switch-curl switch-mbedtls switch-zlib
```

### Compilar a Aplicação (.NRO)

```bash
# Clone o repositório recursivamente
git clone https://github.com/Lacas0010/switch-gdrive-cloud-save.git
cd switch-gdrive-cloud-save

# Compila o binário release gdrive-sync.nro (otimizado com -O2 e símbolos removidos)
make -C gui

# Opcional: build com símbolos de depuração (-g) e mapa
make -C gui DEBUG=1
```

O arquivo compilado estará disponível em `gui/gdrive-sync.nro`.

### Executar a Suíte de Testes Automatizada

```bash
# Instala as dependências Python para os testes de integração
pip install -r tests/requirements-test.txt

# Executa o Quality Gate completo (C++20 -Werror, Catch2 unit + pixel equivalence e Pytest Mock Drive v3):
# Windows / Linux / macOS:
python tests/run_tests.py

# Linux / macOS (atalho):
./tests/run_tests.sh
```

---

## Licença e Créditos

Este projeto é distribuído sob os termos da licença **GPL-3.0**. Consulte o arquivo `LICENSE` para detalhes.

### Bibliotecas de Terceiros:
- [libnx](https://github.com/switchbrew/libnx) - Biblioteca base para desenvolvimento Nintendo Switch Homebrew.
- [libcurl](https://curl.se/) & [mbedTLS](https://github.com/Mbed-TLS/mbedtls) - Comunicação HTTP segura via TLS 1.2/1.3.
- [zlib](https://zlib.net/) - Algoritmo de compressão e descompressão Deflate.
- [stb_truetype](https://github.com/nothings/stb) - Rasterização e medição vetorial de fontes.
- [stb_image](https://github.com/nothings/stb) - Decodificação de ícones JPEG em memória.
