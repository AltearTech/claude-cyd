# Arquitetura

## Visão geral

```mermaid
flowchart LR
  subgraph PC["PC com Windows"]
    CC["Claude Code<br/>(hooks)"] -->|stdin JSON| HOOK["buddy_hook.py"]
    HOOK -->|"HTTP 127.0.0.1:8787"| BR["buddy_bridge.py"]
    TRAY["buddy_tray.py<br/>(companion)"] -->|"GET / · POST /orient /battery /wifi /quit"| BR
    TRAY -->|grava| SETUP["buddy_setup.py<br/>+ esptool (ROM)"]
    BR -->|"claude -p · get_usage"| CLI["Claude Code CLI"]
    BR -->|"claude://code/continue"| APP["Claude desktop"]
  end
  BR <-->|"linhas JSON · USB (CH340, 115200)"| CYD["CYD<br/>firmware"]
  BR <-->|"linhas JSON · TCP 8788 (WiFi)"| CYD
  SETUP -->|"USB (carregador da ROM)"| CYD
  SETUP -->|"atualização · TCP 8789 (WiFi)"| CYD
  TRAY -.->|"git ls-remote / clone raso"| GL["GitLab<br/>altear/claude-cyd"]
```

- **Hook** (`buddy_hook.py`): roda a cada evento do Claude Code, calcula o estado
  (atividade, tokens do dia lidos do transcript, fila de sessões e subagentes, lista de
  projetos) e faz `POST /event` no bridge. Os hooks `ask` e `PermissionRequest` fazem
  `POST /ask` (um aviso na placa) e saem na hora: a resposta é dada no próprio Claude. Se não houver bridge, o hook
  sobe o bridge e o companion (com `pythonw.exe`, sem janela) e descarta aquele evento.
- **Bridge** (`buddy_bridge.py`): um processo por PC, preso na porta 8787 (que é a trava
  de instância única). Procura a placa pelo USB e depois pelo WiFi, manda o último estado
  quando conecta, encaminha perguntas e decisões, busca os limites de uso do plano a cada
  3 minutos (pelo próprio Claude Code, `claude -p` com o pedido `get_usage`) e abre a
  sessão no app do Claude quando a placa avisa que um quadrado foi tocado.
- **Companion** (`buddy_tray.py`): ícone na bandeja, configurações e assistente. Não
  hospeda o bridge: ele o inicia quando `GET /` não responde (o que também o impede de
  fechar por ociosidade) e pede `POST /quit` para aplicar configurações novas. Instância
  única pelo mutex `Local\ClaudeCydTray`. Mostra a conta do Claude Code do PC (lida do
  `.claude.json`, sem rede: é a dos limites de uso) e se atualiza sozinho pelo GitLab.
- **Instalador da placa** (`buddy_setup.py`): acha a placa pelo VID do chip USB, lê o MAC,
  monta a NVS (token e orientação), grava pela ROM do ESP32 e confere o boot. Enquanto
  grava, fixa o `buddy.json` em WiFi e para o bridge (`UsbHold`), para ninguém pegar a porta.
  Numa placa 1.3.0 ou mais nova no WiFi, `wifi_update()` manda o firmware e o personagem
  pela rede (porta 8789), sem cabo.
- **Firmware**: um *hub* recebe as mensagens de qualquer link e atualiza o estado; as
  telas desenham a partir dele.

## Arquivos no PC (`%USERPROFILE%\.claude`)

| Arquivo | Conteúdo |
|---|---|
| `buddy.json` | configuração: `token`, `python`, `transport`, `device`, `port`, `open_sessions`, `usage`, `tray`, `budget`, `host`, `repo`, `auto_update` |
| `buddy_tokens.json` | contagem de tokens/ações/turnos do dia, por sessão (lida incrementalmente do transcript) |
| `buddy_queue.json` | sessões e subagentes vivos (a fila e a tela de agentes) |
| `buddy_rt.json` | janela de intensidade (ferramentas por minuto) |
| `buddy_device.json` | o último IP que a placa informou no WiFi |
| `buddy_firmware/` | imagens que o assistente grava + `manifest.json` (versão, commit) |
| `buddy_repo/` | clone raso do GitLab de onde veio a última atualização automática |
| `buddy_tray.log` | erros do companion (ele não tem console) |
| `buddy_update.log` | saída da última instalação automática |

Nenhum desses arquivos vai para o repositório.

## Placa

### Hardware e pinos

ESP32-D0WD, 4 MB de flash, ILI9341 (`ILI9341_2_DRIVER`, HSPI, 55 MHz), toque XPT2046 em
VSPI próprio (CS 33, IRQ 36) lido direto por SPI (sem biblioteca), luz de fundo no GPIO 21
por PWM, LED RGB, sensor de luz (LDR) e o botão BOOT (GPIO 0) como tecla extra.

### Partições (`partitions.csv`)

| Nome | Início | Tamanho | Conteúdo |
|---|---|---|---|
| nvs | 0x9000 | 20 KB | configuração (abaixo) |
| otadata | 0xE000 | 8 KB | qual dos dois firmwares liga |
| app0 | 0x10000 | 1,44 MB | firmware (o cabo grava sempre aqui) |
| app1 | 0x180000 | 1,44 MB | firmware (a atualização pelo WiFi ou pela internet alterna entre os dois) |
| littlefs | 0x2F0000 | 1,06 MB | animações do Clawd (`data/clawd`, ~1 MB; o firmware só lê) |

Na 1.5.0 os dois firmwares cresceram de 1,31 para 1,44 MB (o TLS do link remoto) e o
personagem encolheu de 1,31 para 1,06 MB. Como o personagem muda de lugar, a primeira
atualização para a 1.5.0 também precisa do cabo; a placa informa a tabela que tem (`pt`,
MD5 da tabela) e o PC só atualiza pelo WiFi ou pela internet quando ela bate com a das
imagens.

Até a 1.2.0 havia um único firmware de 2,6 MB. A primeira atualização para a 1.3.0 precisa
do cabo: ela grava a tabela nova e um `otadata` em branco (a placa liga pelo app0) e mantém
a NVS, que não mudou de lugar. Daí em diante dá para atualizar pelo WiFi. O firmware ocupa
~85% de um slot.

### NVS (namespace `buddy`)

| Chave | Tipo | Uso |
|---|---|---|
| `token` | blob 16 | segredo que o PC manda em toda mensagem |
| `rot` | int | 1 deitada (padrão), 0 em pé |
| `wssid`, `wpass` | string | rede WiFi da casa |
| `touchcal` | blob | calibração do toque (marcada por orientação: `CYD1` em pé, `CYD2` deitada) |
| `stats`, `hist` | blob | último retrato dos números e histórico de 30 dias |
| `dnd`, `bright`, `adim` | int | silêncio, brilho, brilho automático |
| `batt` | int | 3 bateria medida no IO35 e carregador no IO22, 2 bateria e fio do carregador no IO35, 1 tem bateria, 0 só no cabo (padrão) |
| `bcap`, `bused`, `bdied` | int | medidor de bateria por software |

A CYD não tem como ler a tensão da bateria: a carga do topo é uma **estimativa** (consumo
contado no tempo, calibrado quando a bateria acaba de verdade). Com o cabo USB ligado a um
PC (link `USB` ativo), ou numa placa sem bateria, o topo mostra uma pilha com `USB` e a
estimativa sobe como se carregasse. Um carregador de tomada (sem dados) só é detectado com
um fio do 5 V do carregador ao IO35 (divisor 100k/100k, `batt` 2, ver INSTALACAO.md): aí a
pilha fica verde e enche em animação, e a estimativa sobe do mesmo jeito. Com `batt` 3 o
B+ da bateria vai ao IO35 por um divisor e a carga passa a ser **lida** da tensão (o
carregador vai para o IO22). Na bateria, sem carregador e com 20% ou menos, o brilho fica
em até 40% e a tela apaga depois de 2 min sem toque; medida, ela desliga sozinha em 2%.

O assistente grava uma NVS nova só com `token` e `rot`; a atualização não toca na NVS.

### Firmware (`src/`)

- `main.cpp`: o loop (toque, telas abertas, temporizadores, LED, sono).
- `net/hub.*`: fila de mensagens, `AppState`, `sendInfo`, decisões; `usb_link`,
  `wifi_link` (TCP 8788 + mDNS `claude-cyd.local`), `wifi_setup` (busca das redes para a
  tela de WiFi).
- `screens/`: `deck` (agentes), `home` (projeto), `ask` (pergunta e permissão), `usage`,
  `settings`, `stats_panel`, `connect`, `pet` (o Claudinho), `layout` (botões e cabeçalho
  por orientação).
- `app/pet.*`: as regras do Claudinho, sem Arduino (`test/pet_test.cpp` roda no PC); o
  estado vai inteiro para a NVS (`pet`). Ver [CLAUDINHO.md](CLAUDINHO.md).
- `render/character.*`: toca os GIFs do Clawd (190×140) dentro de uma região que muda
  com a orientação.
- `ui/`: texto (sempre transparente, posicionado pela linha de base), fontes geradas por
  `tools/gen_fonts.py`, tema (preto com o laranja do Claude, `#E67541`).
- `version.h`: `FW_VERSION`.

### Orientação

Lida da NVS (`rot`) no boot, antes de iniciar a tela. Cada tela tem os dois layouts. O PC
troca com a mensagem `orient`: a placa grava, avisa e reinicia. O toque tem calibração de
fábrica para as duas orientações (a deitada é a de retrato convertida: x deitado = y em pé,
y deitado = 239 − x em pé).
