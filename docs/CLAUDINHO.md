# Claudinho, o bichinho virtual (1.9.0+)

O botão **Claudinho**, ao lado de **Métricas** na tela de Agentes, abre o mascote do
Claude para você cuidar. As regras ficam em `src/app/pet.cpp` (testadas no PC por
`test/pet_test.cpp`); as telas, em `src/screens/pet.cpp`.

## Telas

| Tela | Como chegar | O que tem |
|---|---|---|
| Claudinho | botão na tela de Agentes | o Clawd, o humor, 5 medidores, o balão e as ações |
| Comer | Comer | Refeição ou Biscoito |
| Brincar | Brincar | os dois jogos, com os recordes |
| Pra que lado? | Brincar | 5 rodadas: adivinhe para que lado ele vai olhar |
| Pega o bug | Brincar | 20 s tocando nos bugs antes que fujam (o vermelho vale 3) |
| Ficha | lado direito do cabeçalho do Claudinho | fase, idade, peso, biscoitos, disciplina, recordes, cuidado |
| Conquistas | Ficha | 12 medalhas; toque numa para ver o que é |
| Ajustes | Ficha | som, aviso na tela de Agentes, hora de dormir, recomeçar |
| Cresceu! | sozinha, quando ele muda de fase | a fase nova (e, adulto, o jeito dele) |

O lado esquerdo do cabeçalho ou um deslize para a direita volta um nível. Tocar no
Clawd é carinho.

## Regras

- **Medidores** (0 a 100%): Fome, Alegria, Energia e Higiene baixam com o tempo; a
  Saúde cai quando ele passa fome, fica sujo, triste ou com 3 cocôs no chão, e sobe
  devagar quando está tudo bem.
- **Tempo**: ele vive pela hora do PC (a mesma do relógio). Desligada, a placa pausa e,
  quando a hora volta, ele vive o tempo que passou, até 3 dias de uma vez.
- **Comer**: a refeição enche a fome (cheio, ele recusa). O biscoito dá alegria; o
  terceiro em 2 horas dá dor de barriga.
- **Biscoitos** (até 20 guardados): +1 a cada **commit** e +1 por **dia fechado
  dentro do limite de 5 h** do plano.
- **Dormir**: na hora de dormir (22h às 7h, ou o que os Ajustes disserem) ele pede para
  apagar a luz. Se ninguém apagar em 45 min, ele dorme sozinho e mal. Fora da noite, é
  um cochilo até a energia encher. Acordar cedo o deixa de mau humor.
- **Limpar**: tira os cocôs (um a cada 3 a 5 horas acordado).
- **Remédio**: só serve quando ele está doente (saúde abaixo de 40%). Ele nunca morre:
  doente, espera por você.
- **Birra**: de vez em quando, de barriga cheia, ele pede biscoito. **Bronca** sobe a
  disciplina; dar o biscoito baixa. Ignorada, passa em 30 min, emburrado.
- **Fases**: bebê até o 2º dia, criança até o 5º, depois adulto. O jeito do adulto
  depende de como foi criado: muito biscoito vira **Guloso**; muito jogo ou pouca
  disciplina, **Agitado**; senão, **Sênior**.
- **Ligação com o Claude**: testes verdes o alegram, um teste que falha o preocupa por
  10 min, e depois de 3 h de sessão ele sugere uma pausa (de novo a cada hora).
- **Na tela de Agentes**: sem agentes, ele dorme ao lado do relógio; quando precisa de
  algo, acorda num balão ("fome!", "sujo!", "pausa?") e o botão ganha um ponto âmbar.

## Som

Com um buzzer ou alto-falante no conector **SPEAK** (IO26) e o **Som** ligado nos
Ajustes, ele apita quando passa a precisar de você, ao comer e ao ganhar. Sem nada
ligado, a opção não faz diferença.

## Guardado

Tudo fica num bloco `pet` da NVS, gravado a cada 10 min, ao sair da tela dele, ao
desligar e ao reiniciar. A atualização do firmware não apaga o Claudinho; só
**Recomeçar** (nos Ajustes, com confirmação) começa um novo.
