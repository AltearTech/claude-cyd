# Subagentes na CYD — plano de implementação

> Passos com checkbox (`- [ ]`). Uma fase por vez: cada uma testada antes da
> próxima.

**Objetivo:** tocar num agente da tela **Agentes** abre a tela **Subagentes**
(os blocos da sessão e dos subagentes dela, no mesmo formato); tocar num bloco
abre **Execuções** (as ferramentas rodando agora e as últimas). Cada agente tem
uma cor própria; subagentes da mesma demanda têm a mesma cor.

**Mockup aprovado:** <https://claude.ai/artifact/VjkVvcdGmB2hqak8ZWayf4>
(telas 1 Agentes, 2 Subagentes, 3 Execuções).

## Decisões

- **Agente** = um bloco da tela Agentes = um projeto (como hoje).
- **Demanda** = uma sessão do Claude Code nesse projeto. Demanda 1 é a mais
  antiga. Os subagentes herdam a cor da demanda que os lançou.
- **Cores:** 6 por agente, sem amarelo (é "sua vez") nem vermelho (é erro):
  coral `#E67541`, azul `#5AA9FF`, violeta `#A98BFF`, lima `#B8E05C`,
  turquesa `#34D1BF`, rosa `#FF7EB6`. A demanda 1 usa a cor do agente, e
  as demandas 2 e 3 um tom mais claro (45% e 70% para o branco). Agente
  ocioso: a cor 60% para o preto. Cada bloco da tela Subagentes tem o número
  da demanda num quadradinho, para não depender só da cor.
- **A cor fica com o projeto** enquanto ele estiver na lista: o hook guarda o
  índice em `buddy_queue.json` e dá a um projeto novo a menor cor livre.
- **Toque no bloco de Agentes não abre mais o app do Claude:** isso vai para o
  botão **Abrir no PC** de Execuções. **Painel**, em Subagentes, abre o painel
  do projeto, que é o que o toque fazia antes.
- **Os detalhes só vão sob pedido.** O envelope `event` já ocupa quase todo o
  `ENVELOPE_MAX` (1536 B) com a fila e os projetos. Então o hook manda tudo
  para a ponte (HTTP local, sem limite), e a placa avisa qual projeto está
  aberto (`{"t":"view","p":...}`). A ponte manda só a fatia desse projeto
  num envelope novo, `subs`. Isso funciona igual pelo cabo, pelo WiFi e pela
  internet.

## O que os hooks dão (conferido na Fase 0, Claude Code em 2026-10-28)

Log real de uma sessão com dois subagentes em segundo plano, um com uma falha:

- Dentro de um subagente, `PreToolUse` / `PostToolUse` / `PostToolUseFailure`
  trazem `agent_id` e `agent_type`, e o **`session_id` é o da sessão pai**.
  Sem `agent_id`, a ação é da própria sessão.
- O `PostToolUse` da ferramenta `Agent` chega **logo no lançamento** quando ela
  roda em segundo plano (`tool_response.status` "async_launched", `isAsync`),
  já com `tool_response.agentId` = o `agent_id` das ações do subagente e a
  `description`. Então o vínculo descrição ↔ subagente é direto, pelo
  `tool_use_id`, sem heurística. Em primeiro plano o `PostToolUse` só vem no
  fim (mesmo `agentId`).
- `SubagentStart` (`agent_id`, `agent_type`) pode chegar antes ou depois desse
  `PostToolUse`. `SubagentStop` marca o fim. Esse é o fim de verdade.
- `PostToolUseFailure` traz `error` (ex.: "Exit code 1 ...") e o mesmo
  `tool_use_id` do `PreToolUse`.
- **Bug atual achado:** o hook tira o subagente da fila no `PostToolUse` do
  `Agent`. Em segundo plano, ele some na hora em que é lançado. A Fase 1
  passa a encerrar no `SubagentStop`.
- **O `Stop` da sessão chega com subagentes ainda rodando:** a placa mostraria
  "sua vez" enquanto eles trabalham. Na Fase 1, uma sessão com subagente vivo
  conta como trabalhando.
- Ferramentas internas do app (`SubagentHandback`, `mcp__ccd_*`) também
  aparecem como execuções. Mostrar como vierem, sem filtro.

## Restrições

- Flash em 90,3%: as duas telas novas reaproveitam o bloco da tela Agentes
  (`drawTile` passa a receber uma "vista" com nome, ação, cor, chip). Medir o
  tamanho em cada fase.
- RAM: até 6 blocos × 5 execuções, só do projeto aberto.
- Placas e pontes antigas continuam funcionando: `pj` ganha um campo no fim
  (a placa antiga ignora), e a placa antiga não manda `view` (a ponte não
  envia `subs`).

---

### Fase 0: conferir os dados reais

- [x] `buddy_hook.py`: com `"debug_hooks": true` no `buddy.json`, gravar a
      entrada bruta de cada evento em `~/.claude/buddy_hook_debug.jsonl`
      (`shortcut:` só para diagnóstico, limitado a 2 MB).
- [x] Registrar `SubagentStart`, `SubagentStop` e `PostToolUseFailure` em
      `HOOK_EVENTS` (`buddy_tray.ensure_hooks`) e em `tools/HOOKS.md`.
- [x] Rodar uma sessão com 2 subagentes em paralelo (um em segundo plano) e
      conferir no log: `agent_id` nas ferramentas, `session_id` do pai,
      `agentId` no `tool_response`, a ordem `SubagentStart` ↔ `PreToolUse
      Agent`. Ajustar a seção acima com o que vier.

### Fase 1: hook e ponte (os dados)

- [x] Hook: em `buddy_queue.json`, guardar por sessão e por subagente as últimas
      5 execuções `[ferramenta, alvo, estado 0 rodando / 1 ok / 2 erro,
      início]`. O alvo vem de `_ask_detail` (comando, arquivo ou URL),
      cortado com `_screen_text`. Ligar `agent_id` ↔ descrição pelo
      `tool_use_id` do `Agent` (ver acima). `SubagentStop` encerra o subagente,
      e a sessão com subagente vivo conta como trabalhando. Manter a expiração de 30 min.
- [x] Hook: cor por projeto (índice 0..5) no fim de cada entrada `pj`, e o
      número da demanda por sessão (ordem de `s0`).
- [x] Hook: `POST /subs` para a ponte, só quando os dados mudarem (hash em
      `buddy_queue.json`): `{"<projeto>": [[tipo "m"/"s", demanda, nome, ação,
      trabalhando, ações, idade s, [[ferramenta, alvo, estado, idade s], ...]],
      ...]}`.
- [x] Ponte: guarda o último `/subs`. A mensagem `view` da placa diz qual
      projeto está aberto (`""` = nenhum). Quando a fatia ou a vista muda, ela
      envia o envelope `subs` `{"p", "t": [até 6 blocos], "n": total}`,
      cortando execuções dos últimos blocos até caber no `ENVELOPE_MAX`. Ao
      reconectar, reenvia junto com `last_event`.
- [x] `buddy_queue.json` lido e gravado sob trava (`<arquivo>.lock`): os hooks
      assíncronos rodam em paralelo, e sem a trava um subagente se perdia.
- [x] Testes: vínculo e expiração no hook, cores estáveis e reaproveitadas,
      tamanho do envelope, `view` → `subs`, placa sem `view` não recebe nada.

### Fase 2: placa — cores e dados

- [x] `ui/theme.h`: `AGENT_COL[6]` + `agentTone(idx, demanda)` /
      `agentDim(idx)` (RGB565).
- [x] `net::Project.color` (do `pj`). Tela Agentes: Clawd, borda, barra e
      ação na cor do agente. "Sua vez" continua amarelo, e o ocioso fica
      escurecido.
- [x] `hub`: envelope `subs` → `AppState.subs[6]` (`SubTile`: nome, ação,
      demanda, principal?, trabalhando, ações, início, `Run runs[5]`),
      `subsProj`, `subsN`, `subsSeq`.
- [x] Gravar pela WiFi e conferir as cores com projetos reais.

### Fase 3: tela Subagentes

- [x] `screens/deck.cpp`: `drawTile` passa a receber uma `TileView` (nome, ação,
      cor da borda, cor do Clawd, tamanho do Clawd, chip, mini-Clawds, barra),
      usada pelas duas telas.
- [x] `screens/subs.cpp`: cabeçalho `< projeto` na cor do agente + "N
      subagentes"; até 6 blocos (as sessões primeiro, cada uma seguida dos
      seus subagentes); barra de baixo com **Painel**. Animação como na tela
      Agentes.
- [x] `main.cpp`: toque num bloco de Agentes → Subagentes (manda `view`).
      `<` → Agentes (manda `view ""`). Painel → painel do projeto (o
      `setFocus` de hoje). Se o projeto sair da lista, volta para Agentes.
      Uma pergunta ou permissão continua passando na frente, como hoje.
- [x] Sem subagentes: só o bloco da sessão, e o toque nele leva a Execuções.

### Fase 4: tela Execuções

- [x] `screens/runs.cpp`: cabeçalho `< tipo` + "projeto · demanda"; Clawd na
      cor da demanda, a tarefa, o estado, as ações e o tempo; barra; as 5
      execuções (rodando agora em destaque, ✓ verde, ✗ vermelho, idade);
      **Abrir no PC** (a mensagem `open` de hoje).
- [x] As idades andam sozinhas na placa (início em `millis()`), e só a linha
      que mudou é repintada.
- [x] Bloco que sumiu (subagente terminou): volta para Subagentes.

### Fase 5: fechamento

- [ ] `docs/PROTOCOLO.md` (`subs`, `view`, campo de cor em `pj`), `DESIGN.md`,
      `tools/HOOKS.md`.
- [ ] Versão 1.6.0, `install_pc.py --publish`, gravar pela WiFi e testar com
      subagentes reais (em paralelo e em segundo plano), deitada e em pé.
