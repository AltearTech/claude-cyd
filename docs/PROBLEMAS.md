# Problemas comuns

Primeiro passo para quase tudo: veja o estado da ligação.

```powershell
python %USERPROFILE%\.claude\buddy_bridge.py status
```

Ele mostra por onde a placa está ligada, o WiFi dela, a RAM livre e a volta mais lenta
do loop. A janela de configurações do companion mostra o mesmo, mais o MAC e a versão.

## A placa não aparece no USB

- O cabo precisa **passar dados**: muitos cabos só carregam, e aí o Windows nem cria a
  porta COM. Teste com um cabo que você sabe que funciona.
- Em CYDs com entrada USB-C, cabos **USB-C para USB-C** costumam não ligar nem conectar:
  use um cabo **USB-A para USB-C** ou a entrada micro-USB, se a placa tiver.
- No Gerenciador de Dispositivos, a placa aparece como "USB-SERIAL CH340 (COMx)". Se
  aparecer como dispositivo desconhecido, falta o driver do CH340/CH9102.

## Gravei na placa errada / a COM é a mesma para duas placas

A placa CH340 não tem número de série: o Windows dá a **mesma COM a qualquer placa ligada
naquela porta USB**. O assistente e o `buddy_setup.py` identificam a placa pelo **MAC**
(mostrado na confirmação e nas configurações) e param se outra placa entrar no lugar
durante a gravação.

## A gravação falha ("serial noise", "data stream stopped")

O carregador rápido do esptool (*stub*) não sobe nessas placas, e uma escrita longa às
vezes cai. Por isso a gravação usa o carregador da ROM (`--no-stub`, 115200) e repete
cada parte até 5 vezes. Se mesmo assim falhar, troque o cabo ou a porta USB (evite hubs).
A placa não estraga: dá para gravar de novo.

## A conferência sempre falha numa placa específica

Existem placas cuja flash é lida errado **no modo de gravação** (o firmware roda normal):
os bits 1 voltam como 0, até no MD5 que o próprio chip calcula. Nelas a conferência do
esptool nunca bate. Foi o caso de uma unidade deste projeto; a saída foi usar outra placa.

## Abrem janelas de terminal a cada sessão do Claude

O `python.exe` de um venv no Windows é só um lançador: ele abre o Python real como filho,
e um filho sem console ganha uma janela própria. O bridge e o companion precisam rodar com
o `pythonw.exe`. O hook já troca sozinho quando o `pythonw.exe` está ao lado do
`python.exe` configurado em `buddy.json` (`"python"`).

## O assistente diz que faltam imagens do firmware

Rode `python tools\install_pc.py` de novo: ele copia as imagens de `firmware/`. Quem
instala a partir de um build do PlatformIO (`--build`): uma recompilação completa apaga
o `littlefs.bin`; o instalador roda o `buildfs` sozinho.

## A atualização pelo WiFi não aparece ou falha

- Só a partir da 1.3.0, e só com o WiFi da placa em `up` (veja o `status`). A primeira
  atualização para a 1.3.0 é pelo cabo.
- O PC precisa alcançar a placa na porta 8789: redes de visitantes com "isolamento de
  clientes" bloqueiam isso. Use o cabo nesses casos.
- Se cair no meio, a placa segue no firmware de antes (a parte incompleta não é usada):
  tente de novo.

## O companion não se atualiza

Veja `%USERPROFILE%\.claude\buddy_tray.log` (linhas `update:`). Os motivos comuns: o Git
não está no PATH; o Git Credential Manager não tem o login do GitLab (rode um `git
ls-remote https://gitlab.grupoaltear.com.br/altear/claude-cyd.git` num terminal e entre
uma vez); `"repo"` ausente no `buddy.json` (instale a partir de um clone do GitLab); ou
*Atualizar sozinho pelo GitLab* desmarcado. A saída da última instalação automática fica
em `buddy_update.log`.

## O toque ficou desalinhado

Depois de trocar a orientação, a calibração salva da outra orientação não vale: a placa
usa a de fábrica. Se ainda estiver desalinhado, use **Ajustes > Recalibrar toque** (ou
**Toque**, deitada). O toque longo (~0,65 s) abre os Ajustes em qualquer tela.

## O toque "trava" por alguns momentos

O toque é lido uma vez por volta do loop. O `status` mostra a volta mais lenta
(`volta mais lenta do loop`); acima de ~150 ms enquanto o Claude trabalha, há algum
redesenho pesado. A tela de agentes só redesenha os quadrados que mudaram.

## A rede de casa não aparece na lista da CYD

- A rede precisa ser 2,4 GHz (o ESP32 não fala 5 GHz) e não pode ser oculta.
- Toque em **Mais >** até o fim e depois em **Buscar** para procurar de novo.
- Enquanto a lista está aberta, a placa para de tentar a rede antiga (senão a busca volta
  vazia). Ao sair, ela volta a tentar.
- Sem jeito: com a placa no cabo, configure pelo PC (**Configurações > WiFi da CYD**).

## A CYD entrou no WiFi, mas o PC demora a achar

- O PC tenta a cada 5 s logo depois de abrir o Claude e depois a cada 20 s. Se o IP da
  placa mudou, ele procura `claude-cyd.local`; se a sua rede bloqueia mDNS, fixe o IP no
  roteador ou informe `"device"` no `buddy.json`.

## Os medidores de uso não aparecem

O bridge pede os limites ao Claude Code (`claude -p`). Se ele não estiver logado, a
resposta vem vazia: rode `claude auth login` num terminal fora do app e confira com
`claude auth status`. Também dá para desligar em *Configurações > Mostrar os limites de uso*.

## Tocar num agente não abre a sessão no PC

Funciona só para sessões do **app desktop do Claude** no Windows (as de terminal ficam de
fora) e usa um link não documentado (`claude://code/continue?session=local_...`), que pode
mudar numa versão nova do app. Também pode estar desligado em *Configurações > Ao tocar
num agente*.

## Cores invertidas ou tela branca

O `platformio.ini` está ajustado para o ILI9341 com o painel TN TPM408 (`ILI9341_2_DRIVER`,
`TFT_INVERSION_ON`). Placas com outro controlador (por exemplo ST7789) precisam de outro
driver e possivelmente sem a inversão.
