# Protocolo

## Enquadramento

- **PC → placa**: um envelope JSON por linha (`\n`), `{"k": <tipo>, "tok": <token>, "d": {...}}`,
  até 1536 bytes. A placa descarta envelopes com o token errado e linhas que não começam
  com `{`.
- **Placa → PC**: linhas `@buddy {json}` (o prefixo separa as mensagens dos logs do
  firmware na mesma serial).
- **Links**: USB serial (CH340, 115200 8N1) ou TCP na porta **8788** no WiFi (a placa
  anuncia `claude-cyd.local` por mDNS). O mesmo formato nos dois. Não há criptografia:
  o token cruza a rede local em texto.
- **Remoto (internet)**: a placa liga para a ponte por WebSocket em
  `wss://<host>/device`, que um Cloudflare Tunnel entrega a `127.0.0.1:8790` no
  servidor (TLS até a Cloudflare). A primeira mensagem da placa é
  `{"t": "auth", "tok": <token>}`; sem ela (ou com o token errado) em 5 s a ponte
  fecha a conexão sem mandar nada. Depois, o mesmo protocolo: um envelope ou uma
  mensagem da placa por quadro de texto, sem o prefixo `@buddy `. Uma placa que
  reconecta substitui a conexão antiga.

## PC → placa

| Tipo | `d` | Efeito |
|---|---|---|
| `hello` | `{}` | a placa responde com `info` |
| `ping` | `{}` | mantém o link "vivo" por 90 s; a placa responde com `info` |
| `bye` | `{}` | o bridge está saindo (a placa não espera os 90 s) |
| `event` | estado (abaixo) | atualiza as telas |
| `ask` | `{"tool","ts"}` ou `{"q","h","o","p","tool","ts"}` | mostra o aviso de permissão ou a pergunta (respondida no Claude) |
| `reply` | `{"p","t"}` | a última resposta do Claude (`t`, até 1200 caracteres, sem Markdown), para ler na tela "sua vez" do projeto `p` |
| `clock` | `{"t","z"}` | hora do PC (Unix, s) e o fuso dele (s a partir do UTC): o relógio da tela de agentes vazia |
| `usage` | `{"s":[pct,seg],"w":[...],"f":[...]}` | medidores de 5 h, semana e Fable (segundos até renovar) |
| `wifi` | `{"ssid","pass"}` ou `{"off":true}` | entra na rede (só aceito pelo USB) ou desliga o WiFi |
| `orient` | `{"rot": 0..3}` | grava a orientação e reinicia (1 deitada, 0 em pé, 3 / 2 as mesmas de ponta-cabeça) |
| `batt` | `{"batt": 0 \| 1 \| 2 \| 3}` | grava se a placa tem bateria (0: o topo mostra sempre `USB`; 2: e o fio do carregador no IO35; 3: a bateria medida no IO35 e o carregador no IO22) |
| `subs` | `{"p","c","n","t"}` (abaixo) | os blocos da tela Subagentes do projeto aberto |

### `event`

Campos principais: `project`, `total`, `running`, `waiting`, `msg`, `act` (atividade, ex.
`reading`), `fx` (efeito: `celebrate`, `attention`, `notification`, `heart`, `error`...),
`fxl` (a palavra do efeito no lugar da do estado: `TESTES OK`, `TESTE FALHOU`, `PUSH FEITO`,
`PUSH FALHOU`, `COMMIT`),
`burst`, `agents`, `ts` (ms, descarta eventos fora de ordem), `ev` (nome do evento do
hook), `tl` (a ferramenta, em `PreToolUse`/`PostToolUse`), `date` (`AAAA-MM-DD`, chave
do histórico), `tokens`, `tokensAll`, `tools`, `turns`, `sessions`, `budget` (opcional),
`q` (até 6 linhas da fila: `"s|texto"` sessão trabalhando, `"i|..."` ociosa, `"a|..."`
subagente) e `pj` (lista de projetos, até 12):

```
[nome, sessões, trabalhando, subagentes, atividade, tokens hoje, tokens das sessões,
 ações, turnos, clipe, esperando, idade em segundos, cor]
```

`cor` (0..5) é a cor do agente na paleta da placa. Ela fica com o projeto enquanto
ele estiver na lista. Uma sessão cujos subagentes ainda trabalham chega com
`running` 1 e `act` `juggling`, mesmo depois do `Stop` dela.

### `subs`

Só vai depois que a placa pede, com a mensagem `view`, e só quando muda. `p` é o
projeto, `c` a cor, `n` quantos blocos ele tem e `t` até 6 blocos: cada sessão
(demanda 1 = a mais antiga) seguida dos seus subagentes. O envelope é cortado para
caber no `ENVELOPE_MAX`: primeiro saem as execuções dos últimos blocos, depois os
blocos.

```
[tipo "m" sessão / "s" subagente, demanda, nome (tipo do subagente), atividade
 (descrição), trabalhando, esperando, ações, idade s,
 [[ferramenta, alvo, 0 rodando / 1 ok / 2 erro, idade s], ... até 5, a mais nova antes]]
```

`t` vazio = o projeto saiu da lista.

### `ask`

- Permissão: `{"tool": "Bash", "ts": ...}`.
- Pergunta (`AskUserQuestion`): `q` a primeira pergunta (até 600 caracteres, Latin-1),
  `h` rótulo curto (com `1/2` quando há várias), `o` até 4 rótulos, `p` nome do projeto,
  `tool` = `AskUserQuestion`.
- Ferramenta travada (do bridge, não do hook): `{"tool","c","p","m","ts"}`, `m` = minutos
  rodando (10 ou mais). Fecha com o próximo `PostToolUse`, `PostToolUseFailure`, `Stop` ou
  `SessionEnd` do projeto `p`.
- O aviso fecha sozinho com o primeiro `event` de `ts` maior que o do `ask`, exceto um
  `Notification`, o `PreToolUse` da mesma ferramenta e o `PostToolUse` de outra.

### `remote`

`{"url": "wss://<host>/device"}` guarda em NVS (`rurl`) para onde a placa liga pela
internet e começa a ligar; `{"off": true}` esquece. Aceito de qualquer link (o
endereço não é segredo; o token protege). `ws://` só para teste na rede local.

### `update` (só pelo link remoto)

`{"ver": "1.5.0", "parts": [{"p": "fs"|"app", "f": "littlefs.bin"|"firmware.bin",
"n": <bytes>, "md5": <32 hex>}, ...]}`. A ponte manda uma vez por placa e versão quando
uma placa remota é mais antiga que as imagens do servidor **e** tem a mesma tabela de
partições (`pt`). A placa fecha o WebSocket, baixa cada parte que não tem de
`GET https://<host>/fw/<f>` (cabeçalho `X-Buddy-Token`), grava conferindo o MD5 e reinicia.
Na rede local o PC empurra as imagens (porta 8789) em vez disso.

## Placa → PC

| `t` | Campos |
|---|---|
| `info` | `name`, `ver`, `mac`, `rot`, `batt`, `ota` (1: aceita atualização pelo WiFi), `links` (`USB`, `WiFi`, `USB+WiFi`), `wifi` (`off`/`connecting`/`up`), `ip`, `heap`, `maxa` (maior bloco livre), `lmax` (volta mais lenta do loop desde o último `info`, em ms) |
| `open` | `p`: *Abrir no PC* (antes, o toque num quadrado); o bridge abre a sessão daquele projeto no app do Claude |
| `view` | `p`: o projeto que a tela Subagentes mostra (`""` = fechou). A ponte responde com `subs` e manda de novo a cada mudança; a cada nova conexão a placa pede de novo |

## Atualização pelo WiFi (TCP 8789)

O companion conecta direto na placa (`buddy_setup.wifi_update`). Para cada parte, na
ordem `fs` (personagem) e `app` (firmware):

1. PC → placa: `{"tok": "<token>", "part": "fs" | "app", "size": N, "md5": "<32 hex>"}` e `\n`.
2. Placa → PC: `same` (ela já tem exatamente isso: pula), `go` ou `err <motivo>`.
3. Depois do `go`, o PC manda os N bytes; a placa grava no outro slot (ou no LittleFS),
   confere o MD5 e responde `ok` ou `err <motivo>`.

O PC fecha a conexão e a placa reinicia se gravou alguma parte. Sem o token certo, nada
é gravado. Uma parte que não chegou inteira é descartada (a placa segue no firmware de
antes). Enquanto recebe, a tela mostra *Atualizando* com o progresso.

## API HTTP do bridge (127.0.0.1:8787)

Todas as chamadas levam o cabeçalho `X-Buddy-Token`.

| Método e caminho | Corpo | Resposta |
|---|---|---|
| `GET /` | | `{"connected", "link", "device": <último info>}` |
| `POST /event` | estado | `202` (o último vence) |
| `POST /ask` | como `ask` | `200` (um novo substitui o da tela) ou `502` (sem placa) |
| `POST /wifi` | `{"ssid","pass"}` ou `{"off":true}` | estado do WiFi da placa depois de tentar (`409` fora do USB) |
| `POST /orient` | `{"rot": 0..3}` | `200`, `400` ou `502` |
| `POST /battery` | `{"batt": 0 \| 1 \| 2 \| 3}` | `200`, `400` ou `502` |
| `POST /reply` | `{"p","t"}` (do hook, no `Stop`) | `200`, ou `202` sem placa (vai na próxima conexão) |
| `POST /subs` | `{"pj": {projeto: {"c", "t"}}, "at"}` (do hook; idades como horários absolutos) | `200` ou `400` |
| `POST /quit` | `{}` | o bridge sai (o companion ou o próximo hook sobe outro) |

CLI: `python buddy_bridge.py status | wifi "<rede>" "<senha>" | wifi --off | stop`.
