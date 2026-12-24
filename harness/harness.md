# Contexto do Projeto: switch-gdrive-cloud-save

Homebrew de Nintendo Switch (`.nro`, C++20, devkitA64/libnx, Atmosphère) que faz backup e restauração de saves no Google Drive. Tudo é manual, iniciado pelo usuário. O antigo daemon em segundo plano (`.nsp`, até a 0.0.7) não existe mais.

O console tem 4 GB de RAM, e em modo applet sobra bem menos para o app. **O programa precisa ser sempre leve e rápido.**

## Regra de ouro: nunca perder dados

- **Backup nunca altera o save local.** O save é montado em modo somente leitura e apenas durante a leitura, não durante o envio.
- **Backup nunca apaga versões.** Excedentes do histórico vão para a lixeira do Drive, e só depois de um envio completo.
- **Restauração sempre é pedida e confirmada pelo usuário.** O lote ("Restaurar Todos") pula conflitos, saves locais mais novos e backups de outro perfil.
- **Falha de leitura não é "não existe".** Erro ao montar, listar ou consultar interrompe a operação; nunca cria partição, pasta ou arquivo no lugar.
- **Relógio do console:** com data anterior a 2025, a restauração em lote é bloqueada.

### Ordem de uma restauração (`SaveManager::restoreSaveFromZip`)

1. Conferir o ZIP inteiro (estrutura, caminhos, CRC de cada arquivo) sem abrir o save.
2. Montar o save exato (jogo + perfil, ou save do console) e conferir o espaço.
3. Gravar uma cópia do save atual em `backups/`, reler e comparar.
4. Limpar, extrair e fazer commit. Se couber no journal, um commit só: tudo ou nada.
5. Se falhar, descartar o que não teve commit ou desfazer com a cópia.
6. Manter as 5 cópias mais novas daquele save.

## Memória, disco e threads

- Nunca carregar um save inteiro na RAM. Blocos de até 64 KB; 2 MB apenas nas partes do envio retomável.
- Nada de rede ou disco na thread da interface.
- `sync.log` e `restore.log`: 256 KB cada, mais uma geração `.old`.
- Gravação em save só vale depois do commit, e cada commit é limitado pelo journal do save.
- Todo acesso a save passa por `Storage::ScopedSave`, um por vez no processo inteiro.
- `-fno-exceptions -fno-rtti`: todo retorno de libnx, libcurl e disco precisa ser verificado.

## Onde fica cada coisa

| Pasta | Conteúdo |
| :--- | :--- |
| `src/core/` | `SyncEngine` (operações em segundo plano), `sync_intelligence` (regras de decisão), estado das telas |
| `src/network/` | Drive, OAuth, transporte HTTP (`IHttpTransport`), envio retomável, atualizador |
| `src/storage/` | Acesso aos saves (`ISaveFileSystem`), ZIP, manifesto, espaço |
| `src/ui/` | Telas e desenho |
| `src/utils/` | JSON, arquivos atômicos, caminhos, log, data |

## Google Drive e OAuth

- Escopo único: `https://www.googleapis.com/auth/drive.file`. Login por "TVs e dispositivos de entrada limitada".
- `<perfil>` é o UID em 32 dígitos hexadecimais, ou `DEVICE` para saves do console.
  - Backup atual: `Switch Saves/save_<TitleID>_<perfil>.zip`
  - Histórico: `Switch Saves/<TitleID>/<perfil>/<TitleID>_<perfil>_<timestamp>_<CRC32>.zip`
  - `save_<TitleID>.zip` (0.4.2 ou anterior): somente leitura; não identifica o perfil.
- A pasta raiz é localizada pelo `folder_id` do `config.json`. Nunca colocar IDs, tokens ou credenciais reais no repositório.

## Testes

`python tests/run_tests.py` roda compilação estrita, testes C++ e testes de integração, e precisa passar antes de qualquer entrega. Os testes C++ usam o código do app com console e Drive simulados (`tests/unit/fake_save_fs.hpp`, `fake_drive.hpp`). Não copiar regra do app para dentro do teste.

Scripts manuais, que usam a conta e o console reais:

- `tests/test_oauth_and_drive.ps1`: token, pasta e envio, com o `config.json` local.
- `tests/test_saves_integrity.ps1`: abre os `.zip` sincronizados no PC e confere o CRC.
- `tests/test_mtp_switch_environment.ps1`: confere os arquivos no cartão SD por MTP.
- `tests/deploy_to_switch.ps1`: copia o `.nro` para o console por MTP.

O MTP do Windows não substitui arquivos existentes: mova o antigo para uma pasta temporária no SD, espere 1 a 2 segundos e então copie o novo.
