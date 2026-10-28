# Novo visual das telas da CYD — plano de implementação

> Passos com checkbox (`- [ ]`) para acompanhar. Uma fase por versão: cada uma
> compila, roda na placa e é publicada antes da próxima.

**Objetivo:** levar para o firmware o novo visual das 13 telas desenhadas no
canvas [Claude CYD — Novas telas](https://claude.ai/artifact/92WrunGRkyNMWiQGaRhchF)
(privado; mockup em 2x, 640x480 = a tela 320x240 deitada).

**A direção (o que muda):** a mesma base de hoje (preto puro, laranja Claude
`#E67541`, Clawd em pixel art) com hierarquia mais forte: rótulo pequeno em
caixa alta e valor grande; cor só com significado (laranja = vivo / ação
principal, âmbar = precisa de você ou perto do limite, verde = conectado,
vermelho = negar / desligar); barras segmentadas tipo LED para atividade,
contagem regressiva, uso do plano e progresso; selos (chips) de estado no
cabeçalho; botões grandes para o toque resistivo.

**Telas:** Agentes (início), Projeto trabalhando, Tendências 14 dias, Sua vez,
Permitir ferramenta, Pergunta com opções, Uso do plano, Estatísticas, Ajustes,
Conexão sem PC, WiFi pelo celular, Atualizando pelo WiFi, Dormindo.

## Restrições globais

- **Flash:** slot de app de `0x150000` (1.376 KB); a imagem 1.3.0 tem 1.183 KB,
  sobram ~190 KB. Cada fase confere o tamanho de `firmware.bin` antes de publicar.
- **Fontes:** ficar com as que já existem em `src/ui/fonts.h` (Silkscreen
  `Silk16`/`Silk24`, VT323 `VT18`/`VT20`/`VT25`/`VT50`). O mockup usa Pixelify
  Sans e JetBrains Mono só como ilustração: números grandes = `VT50`, texto =
  `VT25`/`VT20`, rótulos = `Silk16`/`Silk24`. Uma fonte nova (via
  `tools/gen_fonts.py --px`) custa ~30-70 KB e só entra se a Fase 0 provar que
  vale.
- **Tamanho real:** medidas do mockup / 2. Menor texto = altura de maiúscula
  de 10 px (`Silk16`/`VT18`); alvos de toque com pelo menos 40 px
  (`computeButtons` em `src/screens/layout.cpp`).
- **Painel TN:** fundos e cartões em preto puro (`C_BG`/`C_CARD`); nada de cinza
  escuro de fundo, que vira lilás visto de baixo.
- **Sem piscar:** repintura completa só em troca de tela; dados novos repintam
  só as células que mudaram (o padrão de hoje: `renderX(bool full)`, sprites em
  faixas no `deck.cpp`, odômetro no `home.cpp`). Sem PSRAM: sprites pequenos,
  criados e apagados por faixa.
- **Deitada e em pé:** toda tela tem as duas geometrias (`ui::landscape()`,
  tabelas `LAND`/`PORT`).
- **O Clawd da tela do projeto continua sendo o GIF animado**
  (`render/character`); o boneco estático (`drawMascot`) só nos tiles e telas
  pequenas.
- Build: `pio run -e cyd`. Publicar as imagens: `python tools/install_pc.py --publish`.

## Antes da Fase 1

- [ ] Commitar o trabalho pendente (suporte a Linux do companion e as mudanças
      da 1.3.x), para o redesenho começar de uma base limpa.
- [ ] Compilar a 1.3.1 (o `firmware/` ainda é 1.3.0 e leva `C:/Users/<nome>/` no
      binário) e conferir que o caminho sumiu: `grep -a "C:/Users/" firmware/firmware.bin`
      não acha nada.

---

### Fase 0: mockup no tamanho real (só o canvas)

O mockup atual tem quatro problemas para resolver no canvas, sem custo de firmware:

- [x] Trocar as fontes pelas do firmware (Silkscreen + VT323) nas 13 telas.
      No mockup (2x): `Silk16` = Silkscreen 32px, `Silk24` = 48px; `VT18` /
      `VT20` / `VT25` / `VT50` = VT323 36 / 40 / 50 / 100px.
- [x] Textos: nada abaixo de 20 px no mockup (10 px reais). Cortar linhas onde
      não couber: tiles de Agentes com no máximo 3 linhas; Estatísticas com
      rótulos em `VT25` ou abreviados (em `Silk16`, "TOKENS TOTAL" já ocupa
      144 px, a coluna toda); dicas das opções da Pergunta só se couberem.
- [x] Alvos de toque de 80 px no mockup (40 reais): rodapé Métricas / Próx
      (Agentes), Voltar (Uso, Conexão), Cancelar (WiFi) hoje têm 26-29 px reais.
- [x] Acrescentar as 13 telas em pé (480x640 no mockup), na página "Em pé" do
      canvas. Em pé, Estatísticas mostra 12 dos 14 números (sem Custo total e
      Projeto).
- [ ] Revisar com a placa ao lado (fotografar a tela atual na mesma posição
      ajuda a comparar).

### Fase 1: base visual comum

Arquivos: `src/ui/theme.h`, `src/ui/widgets.h/.cpp`, `src/screens/layout.h/.cpp`.

- [x] Cores: `C_OK` (verde, conectado) e `C_AMBER` ajustado para `#FFB547`,
      conferindo contraste de 4,5:1 sobre preto.
- [x] `segBar(c, x, y, w, h, total, on, col)`: barra de segmentos; versão que
      redesenha só os segmentos que mudaram.
- [x] `drawChip(...)`: selo de estado cheio (TRABALHANDO, SUA VEZ) e vazado
      (PRONTO).
- [x] Ícones do topo: barras de sinal (`drawSignal`) no lugar do quadrado de
      link do `home.cpp`; a pilha continua em `renderBattery`.
- [ ] ~~`drawHeader` com "‹ voltar" e chip~~: no Fase 0 o chip foi para o corpo
      das telas e o "‹ projeto" já existe no topo do `home.cpp`; mexer só se
      uma tela da Fase 2 precisar.
- [ ] Compilar, conferir o tamanho e testar numa tela simples (Ajustes) antes
      de seguir.

### Fase 2: telas de decisão (menores, maior impacto)

- [x] **Permitir** (`src/screens/ask.cpp`): cabeçalho âmbar PERMITIR?, nome da
      ferramenta grande, comando inteiro numa caixa de terminal, contagem
      regressiva segmentada dos ~26 s, NEGAR vazado em vermelho / PERMITIR cheio.
      O comando vem num campo novo `"c"` do envelope `ask` (o hook manda o
      `command` / `file_path` / `url` da chamada, até 90 caracteres); em pé,
      PERMITIR fica em cima de NEGAR, os dois na largura toda.
- [x] **Pergunta** (`ask.cpp`): opções com número em selo, a escolhida com
      borda laranja; TERMINAL / OK no rodapé; página da pergunta longa mantida.
- [x] **Sua vez** (`src/screens/home.cpp`): SUA VEZ e "espera você" em âmbar
      (`stateColor`), botão ENTENDI como antes.
- [x] **Uso do plano** (`src/screens/usage.cpp`): Sessão 5h grande com 20
      segmentos e "renova em", Semana e Fable menores, âmbar e "perto do
      limite" a partir de 70% (vermelho a partir de 90%).
- [ ] Testar deitada e em pé; versão 1.4.0-beta na placa pelo WiFi.

### Fase 3: Agentes, Projeto e Tendências (maior risco)

- [x] **Agentes** (`src/screens/deck.cpp`): borda do tile pela cor do estado
      (laranja trabalhando, âmbar sua vez, cinza ocioso), estado em âmbar /
      laranja, barra de atividade de 8 segmentos no pé (três segmentos
      correndo enquanto trabalha, âmbar esperando você); Clawd continua
      pulando no `animateDeck`, desenho em faixas de sprite mantido. Sem selo
      no canto: não cabe ao lado do Clawd e dos subagentes num tile de 100 px.
- [x] **Projeto** (`home.cpp`): só as barras de 7 dias mudaram (hoje laranja,
      os outros dias cinza). Selo, verbo grande e "ritmo" ficam de fora: o GIF
      do Clawd ocupa a coluna da esquerda e o rótulo de estado já está em cima
      dele; mexer nisso pede mudar a região do personagem (`render::REG_*`).
- [x] **Tendências** (`usage.cpp`, `renderTrends`): página nova entre o
      projeto e o Uso (projeto -> deslizar à esquerda -> Tendências -> de novo
      -> Uso; o topo ou deslizar à direita volta). 14 barras com a letra do
      dia, hoje em laranja, 7 dias / Média / Hoje. Sem indicador de página.
- [x] Memória livre igual antes e depois (152,6 KB; maior bloco 98 KB); flash
      85,1% (um `sscanf` custava 28 KB: trocado por `atoi`).

### Fase 4: demais telas

A maior parte destas telas já estava perto do mockup; mudou só o que faltava.

- [x] **Ajustes** (`src/screens/settings.cpp`): ponto verde antes do "WiFi
      <ip>" do rodapé. Ícones nas células ficam de fora: "Estatísticas" em
      VT25 já ocupa a célula de 151 px; Desligar já era vermelho.
- [x] **Estatísticas** (`src/screens/stats_panel.cpp`): pontilhado entre rótulo
      e valor, redesenhado a cada atualização da célula.
- [x] **Conexão sem PC** (`src/screens/connect.cpp`): o cartão do WiFi com borda
      laranja dupla (o caminho a seguir), o do cabo continua cinza. Os passos
      do WiFi (2/2) já eram numerados: sem mudança.
- [x] **Atualizando** (`renderUpdating`): 25 segmentos no lugar da barra cheia,
      "não desligue a placa" em âmbar.
- [x] **Dormindo**: já é o GIF do Clawd dormindo com DORMINDO em cima; o rótulo
      passa de `C_DIM` a `C_MUTED` (texto essencial pede o contraste maior).

### Lançamento (1.4.0)

- [x] `src/version.h` -> 1.4.0, com o comentário da versão.
- [x] Compilar, conferir o tamanho (85,2%), `install_pc.py --publish`. No
      PlatformIO 6.2 `buildfs` e o build do firmware apagam um a imagem do
      outro: compilar cada um, juntar as quatro numa pasta e publicar com
      `--build <pasta>`.
- [x] Atualizar a placa pelo WiFi (deitada).
- [ ] Passar por todas as telas em pé, olhando também de lado (ângulo do TN).
- [x] Atualizar `docs/DESIGN.md` §5 (UI & states) com a nova linguagem.
