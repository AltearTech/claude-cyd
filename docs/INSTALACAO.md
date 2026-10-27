# Instalação e uso

Este guia cobre um PC com Windows 10/11: compilar o firmware, instalar o lado do PC
(hooks, bridge e companion), registrar os hooks do Claude Code e gravar a placa.

## 1. Requisitos

- **Python 3.11+** com **pyserial**. O venv do PlatformIO já tem: use o
  `python.exe` dele (por exemplo `...\penv\Scripts\python.exe`), ou rode
  `python -m pip install pyserial`.
- **PlatformIO** (CLI ou extensão do VS Code): compila o firmware e fornece o
  `esptool` que o assistente usa para gravar as placas (`~/.platformio/packages/tool-esptoolpy`).
- **Claude Code** (CLI ou app desktop).
- Uma **CYD ESP32-2432S028R** e um **cabo USB de dados**.

> O firmware usa o Arduino-ESP32 2.x (`espressif32@^6.5.0`); não suba para o core 3.x.
> Se a pasta do projeto tiver acentos ou ficar no OneDrive e o build reclamar, defina
> `PLATFORMIO_BUILD_DIR` para uma pasta curta (por exemplo `C:\cmbuild\buddy-build`).

## 2. Compilar e instalar no PC

```powershell
pio run -e cyd             # firmware.bin, bootloader.bin, partitions.bin
pio run -e cyd -t buildfs  # littlefs.bin: as animações do Clawd
python tools\install_pc.py
```

O `install_pc.py`:

- copia `buddy_hook.py`, `buddy_bridge.py`, `buddy_tray.py` e `buddy_setup.py` para
  `%USERPROFILE%\.claude`;
- copia as quatro imagens do build para `%USERPROFILE%\.claude\buddy_firmware`, com um
  `manifest.json` que diz a versão (`src/version.h`); se o `littlefs.bin` sumiu numa
  recompilação completa, ele roda o `buildfs` de novo;
- num PC sem `%USERPROFILE%\.claude\buddy.json`, cria o arquivo com um **token** novo e
  com `"python"` apontando para o Python que rodou o instalador;
- gera o ícone, cria no menu Iniciar **Claude CYD** (configurações) e **Instalar numa
  CYD nova**, fecha o companion antigo, para o bridge e abre o companion novo.

Opções: `--build PASTA` (onde está o `firmware.bin`; o padrão é
`$PLATFORMIO_BUILD_DIR\cyd` ou `.pio\build\cyd`), `--pio CAMINHO` e `--no-open`.
Rode o mesmo comando a cada versão nova do firmware ou do lado do PC.

## 3. Registrar os hooks

O instalador **não** mexe no `~/.claude/settings.json`. Acrescente os hooks uma vez
(troque `<voce>` pelo seu usuário; use barras normais no caminho):

```json
{
  "hooks": {
    "SessionStart":     [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "UserPromptSubmit": [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "PreToolUse": [
      { "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] },
      { "matcher": "AskUserQuestion", "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\" ask", "timeout": 600 }] }
    ],
    "PostToolUse":      [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "Stop":             [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "SessionEnd":       [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "Notification":     [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "async": true, "timeout": 10 }] }],
    "PermissionRequest": [{ "hooks": [{ "type": "command", "command": "python \"C:/Users/<voce>/.claude/buddy_hook.py\"", "timeout": 30 }] }]
  }
}
```

- Os hooks assíncronos nunca atrasam o Claude.
- `AskUserQuestion` (pergunta com opções) e `PermissionRequest` (permitir ferramenta)
  são síncronos e opcionais: sem resposta na placa, o Claude volta ao seletor do terminal.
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

- **Pelo celular**: na placa, toque no cabeçalho da tela de agentes (ou espere 30 s
  sem PC) e escolha **WiFi**. Ela abre a rede `Claude-CYD-XXXX` e mostra um QR; o celular
  entra nela, a página de configuração abre sozinha e você escolhe a rede de casa.
- **Pelo PC**: com a placa no cabo, em **Configurações > WiFi da CYD**, informe a rede e
  a senha e clique em *Enviar para a CYD*. A senha só vai pelo cabo.

Depois disso o PC acha a placa pela rede (`claude-cyd.local`, ou pelo último IP que ela
informou). Use 2,4 GHz: o ESP32 não fala 5 GHz.

## 6. Companion (bandeja)

- **Ícone**: laranja = conectada; cinza = procurando; escuro = iniciando o bridge.
  Clique para abrir as configurações; botão direito para o menu.
- **Configurações**:
  - *Placa conectada*: MAC, versão, orientação, WiFi/IP, RAM e a versão que o PC tem;
    *Tela: Deitada / Em pé* com **Aplicar** (a placa reinicia na nova posição);
    *Bateria: Não tem / Tem* com **Aplicar** (sem bateria o topo mostra sempre `USB`;
    com bateria, `USB` no cabo do PC e a carga estimada longe dele);
    **Atualizar a CYD...** e **Resetar e reinstalar...**.
  - *Conexão*: automática (cabo, depois WiFi), só cabo, só WiFi; endereço fixo opcional.
  - *Comportamento*: abrir a sessão no app do Claude ao tocar num agente; mostrar os
    limites de uso; abrir o app sozinho quando o Claude for usado; iniciar com o Windows.
  - *Token do PC* (oculto, com *Mostrar*).
- O companion mantém o bridge rodando **sem janela de console** e o recria se ele cair.
  *Sair* fecha os dois; o próximo uso do Claude reabre (desmarque *Abrir este app
  sozinho* para não reabrir).

## 7. Atualizar e reinstalar

- **Atualizar**: quando a placa informa uma versão mais antiga que a do PC (ou nenhuma),
  aparece um balão na bandeja. A atualização grava só o firmware e o personagem que
  mudaram e **mantém** o token, o WiFi, a orientação e as estatísticas. Precisa do cabo.
- **Resetar e reinstalar**: apaga tudo (WiFi, estatísticas, calibração do toque) e
  grava do zero, perguntando de novo a orientação. Para uma placa com problema ou para
  começar limpo.

## 8. Desinstalar

Apague `%USERPROFILE%\.claude\buddy_*.py`, a pasta `buddy_firmware`, `claude_cyd.ico`,
os arquivos `buddy_*.json` e os dois atalhos do menu Iniciar; tire os hooks do
`settings.json`; e, se marcou *Iniciar com o Windows*, desmarque antes (ou apague o
valor `ClaudeCYD` em `HKCU\Software\Microsoft\Windows\CurrentVersion\Run`).
