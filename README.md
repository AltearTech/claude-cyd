# Claude CYD

Um painel físico para o **Claude Code** numa *Cheap Yellow Display* (ESP32-2432S028R):
a tela mostra o que cada agente está fazendo, avisa quando o Claude pergunta algo ou pede
permissão, e acompanha os limites de uso do plano. No Windows, um
app na bandeja (o *companion*) mantém a ligação com a placa, mostra os dados dela e
instala, atualiza ou reinstala o sistema em placas novas.

Baseado no [claude-buddy-cyd](https://github.com/wangkant/claude-buddy-cyd) de
Qiankang (Kant) Wang (MIT), com interface em pt-BR, tela preta com o laranja do Claude e
o companion para Windows.

## O que ele faz

| Na placa | No PC (companion na bandeja) |
|---|---|
| **Agentes**: um quadrado por projeto, cada um na sua cor, com o Clawd animado enquanto trabalha e um "!" quando é a sua vez; tocar abre os **Subagentes** dele | Ícone do Clawd: laranja (conectada) ou cinza (procurando) |
| **Subagentes**: as sessões do projeto e os subagentes de cada uma (mesma cor = mesma demanda); tocar abre as **Execuções** (as últimas ferramentas, rodando / ok / erro) e *Abrir no PC* traz a sessão no app do Claude | |
| **Projeto**: estado, sessões e subagentes, tokens de hoje e dos últimos 7 dias, ações, turnos e tempo | Janela com os dados da placa: MAC, versão, orientação, WiFi/IP, RAM |
| **Pergunta** (AskUserQuestion), como aviso: o nome do projeto, a pergunta inteira (a fonte diminui ou ganha uma página própria) e as opções; a resposta é no Claude | Tela **deitada ou em pé**, trocada pelo PC |
| **Permissão**, como aviso: a ferramenta, o comando e o projeto; a resposta é no Claude | Conexão: automática, só cabo USB ou só WiFi |
| **Uso do Claude**: medidores da sessão de 5 h, da semana e do Fable | WiFi da placa pelo cabo, limites de uso, abrir a sessão em *Abrir no PC* |
| **Conexão sem cabo**: WiFi configurado na própria tela da CYD | **Assistente**: instalar numa CYD nova, atualizar, resetar e reinstalar |
| **Resposta**: na tela "sua vez", a última resposta do Claude para ler na placa | Aviso de ferramenta rodando há 10 min ou mais (ex.: um servidor esquecido) |
| **Reações**: o Clawd comemora testes que passam, push e commit, e faz careta quando um teste falha | Hora do PC para o relógio da placa |
| **Atividade**: um quadriculado das últimas 5 semanas (depois de Tendências) | Bateria medida no IO35 (opcional, `batt` 3) |
| **Relógio** sob o Clawd dormindo quando não há agente; economia com bateria fraca | |
| **Claudinho**: o mascote como bichinho virtual (comer, brincar, dormir, limpar, remédio, dois jogos, conquistas), com biscoitos ganhos em commits ([regras](docs/CLAUDINHO.md)) | |
| **Ajustes** (toque longo): silêncio, brilho, estatísticas, calibração do toque | Aviso quando a placa está numa versão antiga |

A placa fala com o PC pelo **cabo USB** ou pelo **WiFi** da casa. Não há Bluetooth.

## Hardware

- **ESP32-2432S028R** ("CYD", 2,8", ILI9341 240×320, toque resistivo XPT2046, USB CH340).
  Uma unidade com o painel TN TPM408 precisa de `TFT_INVERSION_ON` (já no `platformio.ini`).
- Um **cabo USB de dados** (muitos só carregam; o Windows nem mostra a porta COM).

## Começo rápido (Windows)

1. **Requisitos**: Git com acesso a este repositório, Python 3.11+ com `pyserial` (o venv
   do PlatformIO serve), o PlatformIO (pelo `esptool` que grava as placas) e o Claude Code.
2. **Clonar** (o firmware já vem compilado em `firmware/`):
   ```powershell
   git clone https://gitlab.grupoaltear.com.br/altear/claude-cyd.git
   ```
3. **Instalar no PC** (copia hooks, bridge, companion e instalador para `~/.claude`,
   cria os atalhos no menu Iniciar e abre o app; daí em diante o companion se atualiza
   sozinho pelo GitLab):
   ```powershell
   python tools\install_pc.py
   ```
4. **Registrar os hooks** no `~/.claude/settings.json` (uma vez):
   [docs/INSTALACAO.md](docs/INSTALACAO.md#3-registrar-os-hooks).
5. **Gravar a placa**: ligue a CYD no USB e abra *Instalar numa CYD nova* (menu Iniciar
   ou ícone na bandeja). O assistente pergunta se a tela vai ficar **deitada ou em pé**.

O passo a passo completo, com WiFi, atualização e reinstalação, está em
[docs/INSTALACAO.md](docs/INSTALACAO.md).

## Versões

A versão do firmware fica em [`src/version.h`](src/version.h) (`FW_VERSION`). A placa
informa a dela ao PC; quando ela é mais antiga que a que o companion carrega, aparece um
aviso na bandeja. A **atualização** troca só o firmware e o personagem e mantém o token,
o WiFi e as estatísticas. Suba o número a cada versão que as placas devem receber.

O **PC** se atualiza sozinho: o companion confere o `main` do GitLab a cada 6 horas (uma
consulta pequena) e, quando mudou, baixa a versão nova e se reinstala, sem compilar nada.
Para publicar: compile, rode `python tools\install_pc.py --publish` (copia o build para
`firmware/`) e faça o push ([detalhes](docs/INSTALACAO.md#para-quem-desenvolve-publicar-uma-versão)).

## Documentação

- [Instalação e uso](docs/INSTALACAO.md): PC, hooks, placa, WiFi, orientação, atualizar e reinstalar
- [Arquitetura](docs/ARQUITETURA.md): componentes, fluxo de dados, arquivos e memória da placa
- [Protocolo](docs/PROTOCOLO.md): mensagens entre PC e placa e a API HTTP do bridge
- [Problemas comuns](docs/PROBLEMAS.md): cabo, gravação, terminais abertos, toque, WiFi
- [Claudinho](docs/CLAUDINHO.md): as telas e as regras do bichinho virtual
- [tools/HOOKS.md](tools/HOOKS.md): referência dos hooks (do projeto original, em inglês)
- `docs/DESIGN.md` e `docs/GUIDE.md` descrevem o projeto original (em inglês); partes
  como o Bluetooth não valem mais aqui.

## Estrutura

```
src/                firmware (PlatformIO, Arduino-ESP32 2.x, TFT_eSPI)
  screens/          telas: agentes (deck), projeto (home), pergunta/permissão (ask),
                    uso, ajustes, estatísticas, conexão
  net/              hub de mensagens, links USB e WiFi, busca de redes WiFi
  hal/              tela, toque, LED, NVS
  render/           o personagem (GIFs do Clawd)
  ui/               texto, fontes (Silkscreen e VT323 em Latin-1), widgets, tema
data/clawd/         as animações do Clawd (imagem LittleFS)
firmware/           as imagens compiladas da versão atual (o que os PCs instalam)
tools/              lado do PC
  buddy_hook.py     hook do Claude Code: manda o estado ao bridge
  buddy_bridge.py   bridge local (127.0.0.1:8787) até a placa por USB ou WiFi
  buddy_tray.py     companion da bandeja do Windows
  buddy_setup.py    grava / atualiza placas (usado pelo assistente; também é CLI)
  install_pc.py     instalador do PC
  gen_fonts.py      gera os cabeçalhos de fonte a partir de TTFs
```

## Testes

```powershell
cd tools
python -m unittest test_buddy_hook test_buddy_bridge test_buddy_tray test_buddy_setup test_install_pc
```

## Créditos e licença

- Projeto original: [wangkant/claude-buddy-cyd](https://github.com/wangkant/claude-buddy-cyd),
  licença MIT ([LICENSE](LICENSE)); as animações do Clawd vêm de lá.
- Fontes [Silkscreen](https://fonts.google.com/specimen/Silkscreen) (The Silkscreen
  Project Authors) e [VT323](https://fonts.google.com/specimen/VT323) (The VT323 Project
  Authors), SIL Open Font License 1.1
  ([src/ui/fonts/OFL-Silkscreen.txt](src/ui/fonts/OFL-Silkscreen.txt),
  [src/ui/fonts/OFL-VT323.txt](src/ui/fonts/OFL-VT323.txt)).
- Claude e Claude Code são da Anthropic; este projeto não é oficial.
