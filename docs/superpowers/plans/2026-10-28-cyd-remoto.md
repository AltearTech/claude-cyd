# CYD remota (pelo 4G do celular) — plano de implementação

> Passos com checkbox (`- [ ]`). Uma fase por vez: cada uma testada antes da
> próxima.

**Objetivo:** a CYD acompanha os projetos que rodam num **computador dedicado
(Ubuntu)**, de qualquer lugar: ligada ao WiFi de casa ou ao hotspot do celular
(4G), pela internet.

**Decisões:** endereço público por **Cloudflare Tunnel** (subdomínio próprio,
sem abrir porta no roteador); servidor **Ubuntu**; atualização de firmware
**também pela internet**.

## Por que muda a direção da conexão

Hoje a CYD é servidora: a ponte do PC a procura na rede local (TCP 8788,
`claude-cyd.local`). No 4G a operadora bloqueia conexões de entrada (CGNAT), e o
computador dedicado está em outra rede. Então a CYD passa a **ligar para fora**,
para `wss://[HOST]/device`, que o Cloudflare Tunnel entrega à ponte no
computador dedicado. Nada novo fica exposto além disso.

```
CYD (WiFi de casa ou hotspot 4G)
  └─ wss://[HOST]/device  (TLS, token)
       └─ Cloudflare Tunnel (cloudflared no servidor)
            └─ ponte: 127.0.0.1:8790 (só /device e /fw)
                 └─ hooks do Claude Code -> 127.0.0.1:8787 (como hoje, só local)
```

## Restrições globais

- **Só o necessário fica público:** o túnel aponta para uma porta nova (8790)
  que serve apenas `/device` (WebSocket da placa) e `/fw` (imagens de firmware).
  A API dos hooks (`/event`, `/ask`...) continua só em 127.0.0.1:8787.
- **Autenticação:** o token da placa (o mesmo do `buddy.json`) vai na primeira
  mensagem; token errado fecha a conexão. O TLS vem do Cloudflare. A placa
  confere o certificado (raízes da Google Trust Services e da Let's Encrypt,
  usadas pela Cloudflare), nada de `setInsecure()`.
- **Mesmo protocolo:** pelo WebSocket passam as mesmas linhas JSON do cabo e do
  WiFi local (`docs/PROTOCOLO.md`); a placa só ganha um transporte novo.
- **Flash:** ~177 KB livres no slot (1.4.1 em 87,1%). TLS + WebSocket custam
  algo como 60-90 KB: medir logo no começo da Fase 2.
- **Rede local continua:** em casa, USB e WiFi local seguem como hoje; o remoto
  é mais um transporte (`transport` "auto" tenta USB, WiFi local e remoto).
- Sem dependências novas na placa além do que o core do ESP32 já tem
  (`WiFiClientSecure`, `Update`); na ponte, `python3-websockets` do apt.

## Antes de começar (você)

- [ ] Um domínio gerenciado pela Cloudflare e o nome do subdomínio
      (ex.: `cyd.[seu-dominio]`) -> `[HOST]`.
- [ ] No computador dedicado: Ubuntu, Claude Code instalado e logado
      (`claude auth login`), `cloudflared` instalado e logado
      (`cloudflared tunnel login`).

---

### Fase 1: ponte com endpoint remoto (servidor)

- [x] `buddy_bridge.py`: servidor WebSocket em 127.0.0.1:8790 (`/device`), com
      o token na primeira mensagem, keepalive e reconexão do lado da placa;
      vira um `Transport` como `TcpTransport` (as mesmas envelopes, decisões
      de Permitir/Pergunta, uso do plano). WebSocket mínimo na própria ponte
      (`ws_accept` / `ws_read` / `ws_frame`), sem biblioteca nova; a placa que
      reconecta substitui a conexão antiga.
- [x] `buddy.json` ganha `"remote_port"` / `"remote_bind"` (127.0.0.1:8790) e
      `transport` aceita `"remote"` (o "auto" tenta USB, WiFi e remoto).
- [x] Testes com uma placa falsa (cliente WebSocket): token certo / errado,
      caminho errado, evento chega, decisão volta, reconexão.
- Fica para a Fase 3: a ponte ainda sai sozinha depois de 10 min sem hooks
  (`--idle-exit`); no servidor ela roda como serviço, sem sair.

### Fase 2: placa liga para fora (firmware)

- [x] Várias redes WiFi guardadas (até 3, ex.: casa + celular): a placa varre
      e entra na conhecida de sinal mais forte, e varre de novo se a junção
      não pegar em 20 s; uma rede nova (pelo USB ou pela página do celular)
      entra na frente sem apagar as outras. A rede antiga continua no slot 0
      (`wssid` / `wpass`), então nenhuma placa perde o WiFi na atualização.
- [x] `RemoteTransport` (`src/net/remote_link.*`): `wss://[HOST]/device` com
      `WiFiClientSecure` e as raízes de `src/net/remote_ca.h` (geradas por
      `tools/gen_remote_ca.py` do repositório do Ubuntu: GTS, ISRG, SSL.com,
      USERTrust); WebSocket mínimo (upgrade, quadros mascarados, ping/pong);
      o aperto de mão do TLS roda numa tarefa própria, a tela não trava;
      reconexão com espera de 2 s a 60 s. `ws://` só para teste na rede local.
- [x] Endereço remoto em NVS (`rurl`), definido pelo envelope `remote`
      (`POST /remote`, `buddy_bridge.py remote <url>` / `--off`). O portal do
      celular fica para depois.
- [x] Ajustes: "<rede> <ip> · remoto ok / remoto..."; `rem` no info
      (`off` / `connecting` / `linked` / `up`).
- [x] Medido: flash **97,6%** (o TLS custou ~142 KB; sobram 33 KB no slot) e
      155 KB de RAM livre com o remoto desligado. Se a Fase 4 não couber,
      mudar a tabela de partições (LittleFS de 0x150000 para 0x120000, os dois
      slots de app para 0x168000; a primeira atualização volta a pedir o cabo).
- [x] Teste de ponta a ponta com a placa de verdade, por um túnel temporário
      (`cloudflared tunnel --url http://127.0.0.1:8790`, `*.trycloudflare.com`):
      TLS conferido (Google Trust Services WE1 -> GTS Root R4), upgrade, token,
      `link: Remoto`, `rem: up`, um Permitir entregue pelo túnel.
- [x] A placa acerta a hora por SNTP antes de discar: sem relógio ela acha que
      é 1970 e todo certificado parece "ainda não válido".
- [x] Diagnóstico: `rerr` no info diz onde a última discagem falhou (`hora`,
      `tls <código>`, `upgrade`); `tls 0` = o nome não resolveu.
- Medido com o remoto ligado: flash **98,7%** (o SNTP custou ~16 KB; sobram
      17 KB), RAM livre 109 KB, maior bloco **45 KB** (o TLS segura os seus
      buffers). A Fase 4 quase certamente pede a mudança de partições acima.

### Fase 3: instalação no servidor

- [x] `install_pc.py --server [--host H] [--token T]`: copia os arquivos,
      registra os hooks (`ensure_hooks`, sem precisar da bandeja), grava o
      token das placas, cria e liga o serviço systemd do usuário
      `claude-cyd-bridge` (`buddy_bridge.py --serve`: não sai quando o Claude
      fica parado; `Restart=always`) e mostra o `config.yml` do cloudflared
      (só `^/device$` -> `http://127.0.0.1:8790`, o resto 404), o linger e o
      comando `remote` das placas. Sem pyserial no servidor.
- [x] `docs/INSTALACAO.md` §10 "Servidor remoto".
- [ ] Rodar no computador dedicado de verdade (ainda não existe).

### Fase 4: atualização pela internet

- [x] Partições novas (1.5.0): os dois apps de 0x150000 para 0x170000
      (1,44 MB, alinhados a 64 KB) e o LittleFS de 0x150000 para 0x110000
      (o pacote do Clawd tem ~1 MB e o firmware só lê). Flash da 1.5.0: 90,3%,
      146 KB livres. O personagem muda de lugar (0x2F0000), então a primeira
      gravação da 1.5.0 é **pelo cabo** (`buddy_setup.update`).
- [x] A placa informa a tabela que tem (`pt`: MD5 da tabela, 8 hex); o
      companion só atualiza pelo WiFi, e a ponte só oferece pela internet,
      quando ela bate com a das imagens (`bundled_layout`). Sem `pt`
      (firmware antigo) = cabo.
- [x] Ponte serve `/fw/<imagem>` (só `firmware.bin` / `littlefs.bin`, só com o
      token) no mesmo 127.0.0.1:8790; o túnel publica `^/(device|fw/.+)$`.
- [x] Placa remota mais antiga recebe o envelope `update` (uma vez por placa e
      versão); fecha o WebSocket (um TLS por vez cabe na RAM), baixa por HTTPS
      cada parte que não tem, grava com MD5 (`ota::writePart`, a mesma rotina
      do WiFi) e reinicia.
- [ ] Marcar o firmware novo como bom só depois de reconectar: o bootloader
      do core Arduino não vem com rollback ligado; fica de fora (o MD5 já
      impede gravar uma imagem corrompida).
- [x] Gravada a 1.5.0 pelo cabo numa placa (20:9b:a9:93:c5:54): tabela nova,
      início, firmware e personagem no lugar novo em 4 min 23 s; token e WiFi
      mantidos; a placa informa `pt` 0a58b8fb, igual ao das imagens.
      Cuidado ao gravar: a ponte (aberta pelos hooks) pega a porta USB e
      derruba a gravação ("The chip stopped responding"); deixe a ponte em
      `"transport": "wifi"` durante a gravação pelo cabo.
- [ ] Testar uma atualização remota de verdade (precisa de uma 1.5.1 no
      servidor e da placa ligada pelo túnel).

### Fase 5: teste de ponta a ponta

- [ ] CYD no hotspot do celular, servidor em outra rede: agentes, Sua vez,
      Permitir, Pergunta, Métricas e uma atualização de firmware.
- [ ] Queda de internet e volta: a placa reconecta sozinha.
- [ ] Atualizar `docs/ARQUITETURA.md` e `docs/PROTOCOLO.md`.
