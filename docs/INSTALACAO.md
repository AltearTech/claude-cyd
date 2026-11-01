# Instalação e uso

Este guia cobre um PC com Windows 10/11 (o Linux tem as diferenças na
[seção 9](#9-linux-ubuntu)): instalar o lado do PC (hooks, bridge e
companion), registrar os hooks do Claude Code e gravar a placa. O firmware já vem
compilado na pasta `firmware/` do repositório; compilar só é preciso para mexer nele.

## 1. Requisitos

- **Git** com acesso ao repositório no GitLab (o *Git Credential Manager* do Git para
  Windows guarda o login): o companion se atualiza por ele.
- **Python 3.11+** com **pyserial**. O venv do PlatformIO já tem: use o
  `python.exe` dele (por exemplo `...\penv\Scripts\python.exe`), ou rode
  `python -m pip install pyserial`.
- O **esptool** que o assistente usa para gravar as placas: vem com o PlatformIO
  (`~/.platformio/packages/tool-esptoolpy`). O PlatformIO também é o que compila o
  firmware, para quem desenvolve.
- **Claude Code** (CLI ou app desktop).
- Uma **CYD ESP32-2432S028R** e um **cabo USB de dados**.

> O firmware usa o Arduino-ESP32 2.x (`espressif32@^6.5.0`); não suba para o core 3.x.
> Se a pasta do projeto tiver acentos ou ficar no OneDrive e o build reclamar, defina
> `PLATFORMIO_BUILD_DIR` para uma pasta curta (por exemplo `C:\cmbuild\buddy-build`).

## 2. Instalar no PC

```powershell
git clone https://gitlab.grupoaltear.com.br/altear/claude-cyd.git
cd claude-cyd
python tools\install_pc.py
```

O `install_pc.py`:

- copia `buddy_hook.py`, `buddy_bridge.py`, `buddy_tray.py` e `buddy_setup.py` para
  `%USERPROFILE%\.claude`;
- copia as quatro imagens de `firmware/` para `%USERPROFILE%\.claude\buddy_firmware`, com
  um `manifest.json` que diz a versão e o commit de onde vieram;
- num PC sem `%USERPROFILE%\.claude\buddy.json`, cria o arquivo com um **token** novo e
  com `"python"` apontando para o Python que rodou o instalador; guarda em `"repo"` o
  endereço do GitLab (sem usuário nem senha), de onde o companion se atualiza;
- gera o ícone, cria no menu Iniciar **Claude CYD** (configurações) e **Instalar numa
  CYD nova**, fecha o companion antigo, para o bridge e abre o companion novo.

Opções: `--build PASTA` (usar um build do PlatformIO em vez de `firmware/`), `--pio
CAMINHO` e `--no-open`. Depois da primeira vez, o próprio companion mantém o PC em dia
(seção 7).

### Para quem desenvolve: publicar uma versão

```powershell
pio run -e cyd                          # firmware.bin, bootloader.bin, partitions.bin
pio run -e cyd -t buildfs               # littlefs.bin: as animações do Clawd
python tools\install_pc.py --publish    # copia o build para firmware/ (versão de src/version.h)
git add firmware src tools; git commit; git push
```

Suba `FW_VERSION` em `src/version.h` quando o firmware mudar: é por ela que o companion
oferece a atualização às placas. O push no `main` chega sozinho aos PCs.

## 3. Registrar os hooks

O companion (bandeja) registra os hooks sozinho: toda vez que abre, acrescenta ao
`~/.claude/settings.json` os que faltam (os assíncronos abaixo e o de `AskUserQuestion`),
com um backup `settings.json.bak-buddy-<data>` antes, sem mexer nos outros hooks. Um
hook que já chama o `buddy_hook.py`, com qualquer Python ou caminho, conta como
registrado. Para cuidar deles à mão, ponha `"hooks": false` no `buddy.json`.
Sessões já abertas do Claude Code só pegam hooks novos ao reabrir.

O registro fica assim (troque `<voce>` pelo seu usuário; use barras normais no
caminho); o `PermissionRequest` é opcional e só entra à mão:

```json
{
  "hooks": {
    "SessionStart":     [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "UserPromptSubmit": [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "PreToolUse": [
      { "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] },
      { "matcher": "AskUserQuestion", "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\" ask", "async": true, "timeout": 10 }] }
    ],
    "PostToolUse":      [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "Stop":             [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "SessionEnd":       [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "Notification":     [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "PermissionRequest": [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }]
  }
}
```

- Os hooks são assíncronos e nunca atrasam o Claude.
- `AskUserQuestion` (pergunta com opções) e `PermissionRequest` (permitir ferramenta)
  são opcionais: a placa mostra a pergunta ou o pedido como aviso, ao mesmo tempo que o
  Claude, e a resposta é sempre dada no Claude.
- O `python` dos hooks pode ser qualquer Python 3; o bridge roda no Python do
  `buddy.json` (`"python"`), que precisa do pyserial.

Detalhes de cada hook e das chaves do `buddy.json`: [tools/HOOKS.md](../tools/HOOKS.md).

## 4. Gravar uma placa (assistente)

Abra **Instalar numa CYD nova** (menu Iniciar, ícone da bandeja ou botão nas
configurações) e ligue a placa no USB:

1. **Placa**: o assistente lista as placas no USB (CH340/CH9102, CP210x, FTDI, Espressif).
2. **Confirmar**: lê o MAC e o tamanho da flash e pergunta
   - **Como a tela vai ficar?** Deitada (320×240, cabo USB à direita) ou Em pé
     (240×320, cabo USB embaixo);
   - **Token**: o deste PC (recomendado) ou um novo (o PC passa a falar só com ela).
3. **Gravar** (uns 5 minutos): carregador, partições, configuração (token e
   orientação), firmware e personagem, cada parte com até 5 tentativas.
4. **Conferir**: reinicia a placa e confere se ela ligou com o token certo.

Não tire o cabo durante a gravação. A gravação usa o carregador da ROM do ESP32
(`--no-stub`, 115200 baud), que é o que funciona nessas placas.

Pela linha de comando (sem o companion):

```powershell
python %USERPROFILE%\.claude\buddy_setup.py COM14            # deitada, token deste PC
python %USERPROFILE%\.claude\buddy_setup.py COM14 --em-pe    # em pé
python %USERPROFILE%\.claude\buddy_setup.py COM14 --update   # só atualizar
```

## 5. Usar sem cabo (WiFi)

Duas formas:

- **Na própria placa**: toque no cabeçalho da tela de agentes (ou espere 30 s sem PC) e
  escolha **WiFi**. Ela lista as redes por perto (as mais fortes primeiro; **Mais >**
  mostra as outras, **Buscar** procura de novo). Toque na sua, digite a senha no teclado
  da tela (**Aa** para uma maiúscula, **#+=** para símbolos, **<-** apaga) e toque **OK**.
  Rede oculta não aparece na lista: use o PC.
- **Pelo PC**: com a placa no cabo, em **Configurações > WiFi da CYD**, informe a rede e
  a senha e clique em *Enviar para a CYD*. A senha só vai pelo cabo.

Depois disso o PC acha a placa pela rede (`claude-cyd.local`, ou pelo último IP que ela
informou). Use 2,4 GHz: o ESP32 não fala 5 GHz.

## 6. Companion (bandeja)

- **Ícone**: laranja = conectada; cinza = procurando; escuro = iniciando o bridge.
  Clique para abrir as configurações; botão direito para o menu.
- **Configurações**:
  - *Conta do Claude*: nome, e-mail, organização e plano da conta logada no Claude Code
    deste PC (é dela que vêm os limites de uso que a CYD mostra; troque com `claude auth
    login`);
  - *Placa conectada*: MAC, versão, orientação, WiFi/IP, RAM e a versão que o PC tem;
    *Tela: Deitada / Em pé*, ou as duas *de ponta-cabeça* (placa virada, cabo USB do
    outro lado), com **Aplicar** (a placa reinicia na nova posição e o toque acompanha);
    pelo terminal: `python3 ~/.claude/buddy_bridge.py orient virar` (gira 180°) ou
    `orient deitada | em-pe | deitada-invertida | em-pe-invertida`;
    *Bateria: Não tem / Tem / Tem e o fio do carregador* com **Aplicar** (sem bateria o
    topo mostra sempre `USB`; com bateria, `USB` no cabo do PC e a carga estimada longe
    dele; com o fio, a pilha verde enchendo na tomada; ver "Detectar o carregador");
    **Atualizar a CYD...** e **Resetar e reinstalar...**.
  - *Conexão*: automática (cabo, depois WiFi), só cabo, só WiFi; endereço fixo opcional.
  - *Comportamento*: abrir a sessão no app do Claude em *Abrir no PC* (tela Execuções); mostrar os
    limites de uso; abrir o app sozinho quando o Claude for usado; iniciar com o Windows;
    atualizar sozinho pelo GitLab.
  - *Token do PC* (oculto, com *Mostrar*).
- O companion mantém o bridge rodando **sem janela de console** e o recria se ele cair.
  *Sair* fecha os dois; o próximo uso do Claude reabre (desmarque *Abrir este app
  sozinho* para não reabrir).

### Detectar o carregador (opcional, 1.7.0+)

A placa não sabe sozinha que está num carregador de tomada: o módulo de bateria entrega
5 V nos dois casos. Um fio resolve:

- do **5 V da entrada do módulo de carga** (o lado do carregador; no módulo TP4056 +
  elevador, o capacitor de entrada ao lado do pino VCC do TP4056, ver
  `docs/img/modulo-carga-pontos.jpg`) passe por um resistor de **100 kΩ** até o **IO35**
  do conector **P3** da CYD;
- no P3, outro **100 kΩ** entre o **IO35** e o **GND**.

Meça antes de ligar: cerca de 2,5 V no IO35 com o carregador e 0 V sem ele. Nunca ligue
os 5 V direto no IO35 (o máximo é 3,3 V). Depois, em *Configurações*, escolha *Bateria:
Tem bateria e o fio do carregador* e **Aplicar**. Sem o fio, deixe em *Tem bateria*: o
IO35 solto daria leituras falsas.

### Medir a carga de verdade (opcional, 1.8.0+)

Sem isso, a porcentagem do topo é uma estimativa. Para ler a tensão da bateria:

- o divisor do carregador acima sai do **IO35** e vai para o **IO22** (o mesmo P3);
- do **B+** do módulo, um resistor até o **IO35**, e outro igual do **IO35** ao **GND**
  (VO−). Use dois de **10 kΩ ou mais** (100 kΩ é o ideal): esse divisor fica ligado na
  bateria o tempo todo, e dois de 220 Ω a esvaziariam (uns 10 mA parados).

Meça antes de ligar: no IO35, metade da tensão da bateria (1,8 a 2,1 V); no IO22, 2,5 V
com o carregador e 0 V sem ele. Depois escolha *Bateria: Mede a bateria no IO35 e o
carregador no IO22* e **Aplicar**. Abaixo de 3 V no IO35 a placa entende que o fio não
está lá e volta à estimativa.

## 7. Atualizar e reinstalar

- **O PC se atualiza sozinho**: 2 minutos depois de abrir e depois a cada 6 horas, o
  companion pergunta ao GitLab qual é o último commit do `main` (`git ls-remote`: uma
  consulta pequena, sem janela, em prioridade baixa e sem pedir login). Só quando mudou
  ele baixa uma cópia rasa (`git clone --depth 1`, poucos MB) em
  `%USERPROFILE%\.claude\buddy_repo` e roda o `install_pc.py` dela, que troca os arquivos
  e reabre o companion com o balão *Claude CYD atualizado*. Nada é compilado no PC. Ele
  espera enquanto uma janela dele estiver aberta (o assistente pode estar gravando uma
  placa) e nunca volta para um commit mais antigo que o instalado. O registro fica em
  `buddy_update.log` e `buddy_tray.log`; desligue em *Atualizar sozinho pelo GitLab*.
- **Atualizar a placa pelo WiFi**: uma placa na versão 1.3.0 ou mais nova, com o WiFi
  ligado, é atualizada pela rede, sem cabo (o assistente oferece *Atualizar pelo WiFi*;
  *Usar o cabo* continua lá). A **primeira** atualização para a 1.3.0 precisa do cabo,
  porque muda a tabela de partições.
- **Atualizar a placa pelo cabo**: quando a placa informa uma versão mais antiga que a do PC (ou nenhuma),
  aparece um balão na bandeja. A atualização grava só o firmware e o personagem que
  mudaram e **mantém** o token, o WiFi, a orientação e as estatísticas. Precisa do cabo.
- **Resetar e reinstalar**: apaga tudo (WiFi, estatísticas, calibração do toque) e
  grava do zero, perguntando de novo a orientação. Para uma placa com problema ou para
  começar limpo.

## 8. Desinstalar

Apague `%USERPROFILE%\.claude\buddy_*.py`, as pastas `buddy_firmware` e `buddy_repo`,
`claude_cyd.ico`, os arquivos `buddy_*.json` e `buddy_*.log` e os dois atalhos do menu
Iniciar; tire os hooks do
`settings.json`; e, se marcou *Iniciar com o Windows*, desmarque antes (ou apague o
valor `ClaudeCYD` em `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`).

## 9. Linux (Ubuntu)

Tudo acima vale também no Linux. As diferenças:

- **Pacotes** (uma vez): `sudo apt install python3-tk gir1.2-ayatanaappindicator3-0.1 esptool`
  e `sudo usermod -aG dialout $USER`, que libera a porta USB e só vale depois de sair e
  entrar de novo na sessão. O pyserial vem no `python3-serial` (o Ubuntu já tem).
  Use o `python3` do sistema: só ele enxerga o `gi` (o ícone do painel).
- **Instalar**: `python3 tools/install_pc.py`. Ele avisa o que ainda falta dos itens acima.
- **Hooks**: os mesmos da seção 3; o companion os registra com o `python3` que o abriu.
- **Ícone**: fica no painel de cima do GNOME, pela extensão *Ubuntu AppIndicators* (vem
  ativa no Ubuntu). O clique abre o menu. *Configurações...* e *Instalar numa CYD nova*
  também estão no menu de aplicativos, e os avisos chegam como notificações.
- **Porta da placa**: `/dev/ttyUSB0` (ou `/dev/ttyACM0`) no lugar de `COM14`.
- **Iniciar com o sistema**: cria `~/.config/autostart/claude-cyd.desktop`.
- **Abrir no PC** (tela Execuções) abre a sessão no app do Claude pelo `xdg-open`.
- **Limites de uso**: precisam do `claude` (CLI) no PATH e logado (`claude auth login`).
  Sem ele a CYD só não mostra os limites.
- **Desinstalar**: além dos arquivos da seção 8 (com `claude_cyd.png` e a pasta
  `buddy_icons`), apague `~/.local/share/applications/claude-cyd*.desktop` e
  `~/.config/autostart/claude-cyd.desktop`.

## 10. Servidor remoto (a CYD pela internet)

Para acompanhar os projetos de um **computador dedicado (Ubuntu)** de qualquer lugar,
com a CYD no WiFi de casa ou no hotspot do celular: a placa liga para fora, para
`wss://<seu-host>/device`, e um **Cloudflare Tunnel** entrega essa conexão à ponte no
servidor. Nenhuma porta é aberta no roteador; só esse caminho fica público (o resto do
host responde 404) e a placa só recebe algo depois de mandar o token.

1. **No servidor** (Ubuntu com o Claude Code instalado e logado: `claude auth login`):

   ```bash
   python3 tools/install_pc.py --server --host cyd.seudominio.com.br --token <token-das-placas>
   ```

   O token é o do `buddy.json` do PC que gravou as placas (sem ele, elas recusam o
   servidor). O instalador copia os arquivos, registra os hooks, cria e liga o serviço
   `claude-cyd-bridge` (systemd do usuário, reinicia sozinho, não sai quando o Claude
   fica parado) e mostra o resto:

   - `sudo loginctl enable-linger $USER`, para o serviço rodar sem ninguém logado;
   - o túnel com nome (`cloudflared tunnel login / create / route dns`) e o
     `~/.cloudflared/config.yml`, que leva só `/device` a `127.0.0.1:8790`;
   - `cloudflared service install` (ou `cloudflared tunnel run claude-cyd`).

2. **Cada placa** guarda o endereço uma vez, ligada a qualquer PC por USB ou WiFi:

   ```bash
   python3 ~/.claude/buddy_bridge.py remote wss://cyd.seudominio.com.br/device
   ```

   E as redes que ela vai usar: até 3 ficam guardadas (casa, o hotspot do celular...);
   cada uma entra pela tela da placa (Conexão → WiFi) ou pelo cabo, e a placa usa a
   de sinal mais forte.

3. **Conferir:** `python3 ~/.claude/buddy_bridge.py status` no servidor mostra
   `link: Remoto` e `remoto: up`; nos Ajustes da placa aparece `remoto ok`.
   `rerr` no status diz onde uma ligação falhou (`hora`, `tls <código>`, `upgrade`).

Sem domínio ainda, dá para testar com um túnel temporário (sem conta):
`cloudflared tunnel --url http://127.0.0.1:8790` mostra um `https://<nome>.trycloudflare.com`;
use `wss://<nome>.trycloudflare.com/device` no passo 2. `remote --off` desliga.

