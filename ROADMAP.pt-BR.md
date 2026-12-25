# Roadmap

🌐 [English](ROADMAP.md) · **Português (BR)**

Estado do port nativo do Afro Samurai (`BLUS30264`) para macOS/arm64 e o que
vem a seguir. Mesma organização dos roadmaps do inFAMOUS 2 e dos Resistance.
`[x]` = feito e verificado; `[ ]` = a fazer; "(em andamento)" = sendo feito.

## Resumo (23/12/2026)

- **Mac, toolkit v0.20 (`AFRO_TOOLKIT=v20`):** 30 estáveis na luta da vila
  (29,85 fps, p99 43 ms; os poucos quadros lentos que sobraram eram o host
  pausando o processo). 30 minutos sem vazamento. Os 14 arquivos de fase
  abrem a partir de saves movidos, sem erro e sem chamada não resolvida.
- **Opções de jogo novas (23/12/2026), na seção Assistência do launcher,
  todas desligadas por padrão:** distância da câmera, dano causado, dano
  recebido (no lift v20) e pular cenas (o pulo do próprio jogo ligado para
  todas as tomadas: controle em 60 s em vez de 108 no New Game).
- **Android (em andamento):** o primeiro APK roda no tablet Lenovo a uns
  19-25 fps na luta da vila (pior trecho de 5 s entre 13 e 18), 92 °C em
  média e perto de 100 no pico. O calor segura o núcleo grande em mais ou
  menos metade do clock. Ainda longe da meta (720p, 30 estáveis, mais frio).
  Todas as chaves já foram testadas no tablet; só `SPU_LLAR_MULTI=1` ganhou
  (docs/ANDROID.md). O primeiro corte de trabalho por quadro ganhou:
  `PS3RECOMP_VK_HOST_ALLOC=2`, um cache para as ~250 mil alocações de
  memória por segundo do driver Vulkan, deu +10%.
  Com o tablet quente demais para comparar uma execução com outra, as
  chaves agora são medidas dentro da mesma execução (`PS3RECOMP_AB_PERIOD`:
  liga e desliga a cada poucos segundos, contra um controle sem nada).
  Mais duas viraram padrão: a busca de vértices decodifica só os atributos
  que o shader lê (+1,1 a +1,8 fps), e os render targets liberados são
  reaproveitados (-4% de CPU por quadro na thread do FIFO).
- **Próximo:** menos trabalho por quadro no Android (a thread da RSX usa
  uns 75% de um núcleo, depois vem a emulação dos SPUs), depois a varredura
  por fase; checkpoints extras, colisão da câmera e resposta
  do pulo no Mac.

Resumo anterior (08/12/2026):

- **A gameplay é desenhada corretamente:** boot → menus → New Game ou
  Continue → a tela 3D de carregamento → a cutscene de abertura e o tutorial
  de combate, com o Afro, o Ninja Ninja e a vila com textura e iluminação,
  jogado numa janela com controle sem crash. O RPCS3 com o mesmo disco foi a
  referência visual.
- **Ritmo de quadros corrigido:** a gameplay roda a 30 quadros por segundo
  como o PS3 e o RPCS3 (29,5-30,1 medidos em 260 s, teste headless de New
  Game até o tutorial de combate; eram ~45-48). O título dita o próprio
  ritmo com o esquema prepare-flip + flip-immediate da libgcm; o HLE do
  toolkit agora devolve o id real do buffer em `cellGcmSetPrepareFlip`,
  roda o flip handler no flip e bloqueia o RSX no `SEMAPHORE_ACQUIRE`
  (limite de 250 ms).
- **Áudio dentro do jogo corrigido:** estava lento, borrado e
  ininteligível em jogo em janela. Os 18 plugins de codec/DSP do FMOD
  (imagens SPU 2-19) rodavam no interpretador de SPU (84% da thread do
  mixer) porque o mixer copia o texto deles para um endereço de local store
  diferente daquele em que foram traduzidos; o `tools/lift_fmod_plugins.sh`
  (rodado pelo `rebuild.sh spu`) agora os traduz como overlays relocáveis.
  Confirmado de ouvido.
- **Texturas quebradas, duas causas corrigidas:** o alpha-to-coverage
  (`0x1D7C`) não era suportado e agora é emulado como alpha test em 0,5; e o
  motor de desenho misturava os métodos de blit 2D do título (NV3089,
  subcanal 5) no arquivo de registradores 3D, apagando o estado do alpha
  test, então cartões de grama e folhagem saíam como retângulos escuros.
  Agora só os subcanais 3D chegam ao motor (`GCM_ENGINE_3D_SUBCH=1`, padrão
  do port).
- **Mais rápido de novo (14/11/2026):** um cache de vértices levou a vila
  de 23,0-25,4 para 28,2-29,3 fps num Mac carregado por outro trabalho, e
  cada quadro é apresentado uma vez em vez de duas.
- **Texturas até 8 quadros atrasadas, corrigido (14/11/2026).**
- **Opções novas (13 e 14/11/2026):** o menu dentro do jogo e o HUD,
  DualSense, ícones dos botões, supersampling e 5K, geração de quadros
  (experimental), a assistência de velocidade do jogo. Conferidas na maior
  parte por roteiros e testes, não à mão.
- **Pacotes de textura e controles de tom (08/12/2026):** `PS3_MODS` troca
  as texturas do jogo por PNGs (de qualquer tamanho) e `PS3_MODS_DUMP` as
  grava para editar; sombras, meios-tons, realces e claridade entram nos
  filtros de imagem. Os dois no launcher e no menu dentro do jogo.
- **Estabilidade:** 25 minutos headless na vila sem travar; a memória de GPU
  não cresce.
- **Jogo mais rápido (11/11/2026):** 26,1 -> 28,9 fps nos mesmos 60 s de
  uma caminhada headless, p95 64 -> 42 ms, p99 83 -> 57 ms, quadros acima
  de 50 ms 12,4% -> 2,0%. A JOBLIST de skinning roda em quatro threads em
  vez de um (`SPURS_JC_JOBLIST_PAR=4`), e a drenagem da FIFO gasta menos
  CPU por draw. As traduções de shader ficam guardadas entre execuções,
  fechar a janela ou Ctrl+C sai do jogo direito, e um teste de 10 minutos
  manteve a memória estável.
- **Bloqueio atual:** nenhum conhecido. A conferência final da grama do
  pátio está pendente, e outras texturas quebradas podem restar sem
  reporte.
- **Próximo:** jogar a história além da fase do tutorial e da vila (o dono,
  à mão: cada bug achado vira o próximo trabalho), confirmar a grama a olho,
  usar as opções novas à mão, e medir os tempos de quadro com o Mac livre.
  Depois, telas largas (investigado, ver Gráficos) e achar a vida do Afro
  para o balanceamento de dano.
- **Toolkit:** ps3recomp v0.19.0 do upstream (`ae92407b`) mais as mudanças
  genéricas deste port, controladas por variáveis de ambiente, num patch só
  (`patches/ps3recomp-ae92407b-afro.patch`).

## Feito

- [x] O disco inventariado ([`docs/game-manifest.md`](docs/game-manifest.md)):
  `BLUS30264` v01.00, sem atualização do jogo, o motor (o NTG da Namco
  Bandai, não a UE3), o middleware (Bink, FMOD Ex, NavPower, EDGE), 156
  imports de 12 bibliotecas de firmware, 20 imagens SPU embutidas, nenhum PRX
  próprio.
- [x] `EBOOT.BIN` descriptografado sem o RPCS3 (`tools/decrypt_self.py`, um
  SELF de disco com `key_rev 0x0001`).
- [x] EBOOT analisado e traduzido (12.869 funções OPD, 32.951 emitidas, 16
  unidades de tradução); compila e linka no macOS/arm64 com Metal.
- [x] Os 20 ELFs SPU embutidos traduzidos (`tools/lift_spu.sh`): EDGE ZLIB,
  o mixer SPURS do FMOD Ex e 18 plugins de codec/DSP do FMOD.
- [x] Os scripts: `rebuild.sh`, `build.sh` com proteção de memória e disco
  (dois kernel panics por builds sem controle em 01/11/2026), `run.sh` com a
  ISO montada só para leitura e as pastas de HDD dentro do repositório,
  `probe.sh` para testes headless com dumps de quadro e botões por script.
- [x] `sys_mempool` implementado (`try_allocate` / `allocate` / `free` /
  `destroy`, contagens em big-endian, handles marcados com geração): o jogo
  cria uns 3.800 pools em dois minutos.
- [x] O mapeador de memória com controle (`PS3_MMAPPER_TRACK=1`): mapa de
  dono por página, map / unmap / free de verdade e next-fit por reserva; o
  cursor não sobrepõe mais as páginas de heap do jogo e os pools dele (o
  `memset` por cima de nós de lista vivos, depois o `abort()`).
- [x] Seis reservas de endereço em ordem crescente, 512 MB + 5 × 256 MB
  (`PS3_MAPPER_WIDE=1`): duas voltavam `ENOMEM`, e o jogo decide o `free()`
  pela faixa de reserva.
- [x] Os overlays de plugin SPU do FMOD rodam interpretados onde não há corpo
  traduzido (`SPU_INTERP_UNLIFTED`; hoje traduzidos, veja o item de áudio
  abaixo): a thread de eventos não espera mais para
  sempre pelo mixer segurando o lwmutex de que a thread principal precisa.
- [x] Primeiro save: um resultado negativo do callback de stat responde
  `ERROR_CBRESULT`, como o firmware (`SAVEDATA_CBRESULT_STRICT=1`); a parada
  do "os dados salvos parecem estar danificados" acabou, e o `AFRO_0.SAV` é
  gravado e lido de volta.
- [x] `cellKbRead` (NID `0xFF0A21B7`) respondido pelo `cellKbGetData`; o jogo
  não lê mais lixo da pilha como eventos de tecla.
- [x] `_cellSpursLFQueuePushBody` sobre a linha canônica da
  `CellSyncLFQueue`, e o despertar perdido da fila LF no `WAIT_SIGNAL` (os dois
  da árvore do Resistance 2).
- [x] Passou da antiga leitura de nulo na thread principal em
  `func_002D13B8` (o registro global em `[r30-0x7FA0]+4`): o boot agora segue
  para o carregador de terreno, o worker de save, o áudio e o vídeo do logo.
- [x] O trace temporário `[afro-memset]` retirado do código traduzido.
- [x] Os quadros pretos no boot: os vídeos abrem. O Bink lê o descritor do
  `cellFs` que o jogo entrega a ele pelas syscalls cruas do lv2; agora read,
  lseek e fstat do lv2 recorrem à tabela do `cellFs`.
- [x] Os vídeos de logo e de créditos (`bng.bik`, `two_headbands.bik`,
  `afro_credit.bik`) e o menu principal sobre o `background_movie.bik`.
- [x] O `PAD_SCRIPT` chega ao jogo: START pela tela de título, CROSS pelo
  menu até o New Game.
- [x] A cadeia de skinning em SPU: os binários dos jobs gravados
  (`SPU_DUMP_MISS`) e traduzidos (`tools/lift_jobs.sh`); o percorredor espera
  num guard fechado em vez de desistir depois de 20 s
  (`SPURS_JG_WAIT_FOREVER`); só os eventos dos próprios jobs são postados
  (`SPURS_JC_EVENT_FROM_JOB`, a fila de profundidade 1 que a thread de render
  espera); os campos do contexto de job antigo que o job lê
  (`SPURS_JOB_CTX_V1`, a parada no guard e o PUT por cima do código do jogo);
  PUTs de DMA no segmento só-leitura descartados.
- [x] O diagnóstico `AFRO_TEXT_RO=1`: o código do jogo só-leitura depois do
  carregamento, para uma escrita do host nele parar mostrando quem chamou
  (pegou o PUT do job de skinning).
- [x] Alvos das tabelas de salto traduzidos como funções
  (`tools/augment_functions.py`, `tools/jumptables.txt`): o caso perdido
  `0x1F079C` do despachante de mensagens e o New Game girando num NULL;
  nenhum "unresolved indirect call" em quatro testes.
- [x] O New Game chega à tela 3D de carregamento.
- [x] O áudio dentro do jogo: os 18 plugins de codec/DSP do FMOD traduzidos
  como overlays relocáveis (`tools/lift_fmod_plugins.sh`, rodado pelo
  `rebuild.sh spu`) em vez de interpretados; o interpretador foi de 979 de
  1162 amostras da thread do mixer para nenhuma, e soa certo de ouvido
  (`SPU_RELOC_OFF=1` para A/B).
- [x] Alpha-to-coverage (`0x1D7C`) emulado como alpha test em 0,5
  (`PS3RECOMP_ENG_A2C`): tufos de grama saem como lâminas, não retângulos.
- [x] Os métodos de blit 2D não chegam mais ao arquivo de registradores 3D
  (`GCM_ENGINE_3D_SUBCH=1`): o estado do alpha test sobrevive aos blits
  NV3089 do título.

## Próximos passos: jogar até o fim, e deixar rápido

### Bloqueios

- [x] **Preto, depois geometria explodida, depois da tela de carregamento.**
  Três causas: vertex programs traduzidos como se começassem no slot 0 (os
  programas com salto davam 16.384 voltas por vértice); o percorredor de
  cadeias do SPURS pulava o JOBLIST, então os 5 jobs de skinning de vértices
  por quadro nunca rodavam e os draws liam sobras de outro escritor no anel; e
  a segunda entrada dos jobs de skinning apontava para o buffer de cache no
  contexto de job antigo. As três corrigidas (07/11/2026).
- [ ] Vigiar os logs por mais alvos de "unresolved indirect call" e
  acrescentar as tabelas deles ao `tools/jumptables.txt` (ou deixar a busca
  achá-las). Nenhum num teste de 10 minutos até a vila (11/11/2026), nem
  em 30 minutos da luta na vila no v20 (23/12/2026), nem (e nenhum erro)
  num teste de cada uma das 14 fases (23/12/2026, abaixo).
- [x] Os dois jobs conhecidos da cadeia de skinning extraídos do EBOOT no
  rebuild (`tools/extract_jobs.py`), conferidos byte a byte com dumps de execução.

### Os menus, de verdade

- [ ] As telas legais e dos estúdios, a tela de título e os menus conferidos
  com o PS3 (todas as opções, Treasures).
- [x] Entrada: um controle pelo pad SDL do toolkit (com reconexão, vibração
  e os recursos do DualSense), teclado e mouse com remapeamento
  (`port/input.toml`). O teclado e o mouse ainda não foram usados à mão.
- [ ] Som e música dos menus (FMOD no SPURS), em sincronia com os vídeos.

### Até a primeira luta

- [x] New Game → a cutscene de abertura → a fase do tutorial, controlável
  (14/11/2026, um teste headless numa pasta de saves nova, com o analógico
  para frente e os botões de ataque): aparecem os avisos do golpe pesado,
  dos combos e de chutar portas, e o Afro segue lutando. Os testes que
  atravessam a ponte até a vila partem do Continue.
- [ ] O visual cel-shaded e os contornos conferidos com o PS3: shaders,
  blending, depth/stencil, render targets.
- [ ] Streaming do `ps3.psarc` com o EDGE ZLIB nos SPUs, sem engasgos.

## O que falta para ficar 100% jogável

### Gameplay

- [ ] A história inteira jogada, fase por fase: chefes, QTEs, mortes,
  checkpoints, o final. Todas as fases abrem (23/12/2026): um save feito num
  PS3 (o "All Treasures Unlocked" do Apollo, perto do fim) apontado para
  cada um dos 14 arquivos de fase do `ps3.psarc` com
  `tools/install_savedata.py --level` (o CRC do save reescrito) carrega com
  Continuar no Mac, v20: em 95 s afrodroid, corrupt_lord_b, eastpass,
  empty_seven, empty_seven_b, kumagate, level_school2, level_school3 e
  ninja_ninja estão em luta; combatintro, justicearena, level_okiku1,
  level_okiku2 e level_school1 estão na cena de abertura. Nenhum
  "unresolved indirect call" e nenhum erro nos 14 logs. Chefes e o final
  ainda não alcançados jogando.
- [ ] Saves entre sessões (checkpoint, sair, Continuar). Conferido
  (14/11/2026): com um save no disco o menu abre com Continue, e ele
  carrega o checkpoint e entra no jogo. Falta ver o jogo gravar um
  checkpoint novo mais adiante e carregá-lo.

### Gráficos

- [x] Recortes de grama e folhagem: alpha-to-coverage emulado, e os blits
  2D mantidos fora do estado de alpha test do 3D.
- [ ] A grama do pátio confirmada a olho numa sessão em janela.
- [x] Texturas que chegavam atrasadas na tela (14/11/2026). Confirmado: o
  cache de texturas só conferia a textura inteira a cada 8 quadros, e o
  jogo atualiza algumas aos poucos, em lugares que a conferência rápida não
  lê (primeiro duas de 640x360 em B8 na memória principal; 16 texturas em
  9 minutos de jogo). Cada uma aparecia até 8 quadros atrasada, todas as
  vezes. Uma textura pega assim passa a ser conferida inteira em todo uso
  (`PS3RECOMP_ENG_TEXHASH_STATS=1` mostra quais).
- [ ] Procurar outras texturas quebradas jogando.
- [ ] Cada bug de renderização encontrado jogando corrigido, cada um
  comparado com uma captura do PS3 na mesma cena.

### Desempenho

- [x] A correção do ritmo de flip: ids reais do prepare-flip, o flip handler
  rodando no flip, o RSX esperando o buffer de exibição
  (`GCM_PREPAREFLIP_FIFO=2`, `GCM_FLIPCB_ONTICK=1`, `GCM_SEMA_ACQUIRE=1`).
  Gameplay a 29,5-30,1 quadros por segundo em 260 s, nenhum acquire estourou
  o limite.
- [x] O áudio dentro do jogo conferido de ouvido: soa certo (veja a
  correção dos plugins do FMOD acima). A comparação com o RPCS3 e o
  rebaixamento opcional `PS3_AUDIO_DOWNMIX=itu` ficam para depois.
- [x] Tempos de quadro medidos: o `tools/frametimes.py` lê uma linha do
  tempo do `PS3_FTRACE` e mostra p50/p95/p99 e a fração de quadros lentos.
- [x] A JOBLIST de skinning em quatro threads (`SPURS_JC_JOBLIST_PAR=4`):
  ela deixava um thread 94% ocupado e o thread de render esperando.
- [x] Menos CPU por draw na drenagem da FIFO (deduplicação de vértices por
  mapa direto, laço para `CMP32`, hash de textura em quatro faixas): 17,8
  -> 14,3 ms por quadro.
- [x] Um cache de vértices no motor de desenho (14/11/2026,
  `PS3RECOMP_ENG_VCACHE=0` desliga): um draw com a mesma assinatura e os
  mesmos bytes de origem reaproveita os vértices convertidos e a lista de
  índices. 86% dos draws da vila acertam; a busca, a deduplicação e a
  escrita de índices caíram de 504 para 92 amostras em 6 s da thread do
  RSX, contra 145 da conferência (cada página de memória é lida uma vez por
  quadro). Na vila, headless, com a máquina carregada por outro trabalho:
  23,0 / 23,4 / 24,4 / 25,4 fps sem o cache, 28,2 / 29,1 / 29,3 com.
  Conferido com `PS3RECOMP_ENG_VCACHE_VERIFY=1` em 9 minutos de luta: 10,6
  milhões de acertos idênticos ao caminho antigo, nenhum diferente.
- [ ] 30 fps estáveis com frame pacing regular (o alvo do jogo no PS3) (em
  andamento): com o cache de vértices, 29,3 fps, p50 33,4 ms, p95 41 ms,
  p99 54 ms em 40 s na vila, headless, numa máquina carregada. Falta medir
  com a máquina livre e em outras fases. Próximos custos na thread do RSX:
  a cópia dos vértices para o buffer do quadro e a ligação de texturas; o
  mixer do FMOD ocupa quase um núcleo inteiro; o streaming ainda não foi
  perfilado. Medido de novo no v20 (23/12/2026, luta na vila, 45 s, `PS3_FTRACE`):
  p50 33,7 ms (o ritmo de 30), p95 40 ms. O quadro de 51 ms a cada 4,0 s
  visto primeiro era a captura de quadros do próprio probe (uma leitura de
  volta e um arquivo de 2,7 MB a cada 120 apresentações); sem ela (o
  `tools/probe.sh` agora a desliga nas medições com trace): 29,85 fps, p99
  43 ms, 3 quadros acima de 50 ms em 45 s, todos num trecho só quando a
  luta começa, quando todas as threads (disco, Bink, FMOD, controle,
  render) pararam juntas por 100 ms e 45 ms: o Mac pausando o processo
  (swap em 16 GB com outros ports rodando), não o jogo. As paradas de 0,5-0,8 s da primeira medição foram o Mac sem
  memória (swap cheio por outras sessões: todas as threads pararam
  juntas), não o jogo.
- [x] O toolkit v0.20 (`AFRO_TOOLKIT=v20`, 23/12/2026): na luta da vila,
  no Mac, 30 estável (média 29,85-29,96 em 90 s, nenhum segundo abaixo de
  29). O código mais pesado é o job de skinning (`job_8B2B4776E3A079D8`,
  contas de ponto flutuante na SPU); `SPU_FLOAT_RZ=1` (exato) levou o jogo
  de 217% para 180% de um núcleo, nos mesmos 30. Cada job da SPURS não
  aloca nem copia mais duas vezes 256 KB de local store
  (`SPURS_JOB_LS_KEEP=0` tira também a última cópia). Os acessos à local
  store da SPU compilam sem as sondas de depuração (`SPU_LS_NO_DIAG`;
  `-DAFRO_SPU_LS_DIAG=ON` as traz de volta).
- [x] O cache de tradução de shaders guardado entre execuções (o `run.sh`
  definia uma variável que nada lia; agora `PS3RECOMP_MSL_CACHE=cache/msl`):
  pior quadro dos primeiros minutos 481 -> 261 ms.
- [x] O custo dos shaders medido (14/11/2026, `PS3_SHADER_TIMING=1`): da
  abertura até a vila são 428 pipelines sobre 54 funções. Com o cache de
  tradução quente, 58 ms no total e 5 ms o pior. Com ele vazio (a primeira
  execução), 595 ms no total, 45 ms o pior, 10 acima de 16 ms e 4 acima de
  33 ms, quase todos nas telas de carregamento. A compilação em segundo
  plano dos outros ports troca esse engasgo por objetos que aparecem
  atrasados; para quatro quadros lentos uma única vez, não vale. Fica como
  está; se uma fase mais adiante mostrar engasgo de shader, medir de novo.

### Estabilidade

- [ ] Sessões longas sem travar e sem vazamento (o jogo cria e destrói
  milhares de mempools; vigiar se o mapeador com controle não fica sem
  espaço). Vinte e cinco minutos headless na vila, andando e atacando
  (14/11/2026): nenhuma parada, nenhum erro no log, memória entre 1,4 e
  1,5 GB e memória de GPU entre 716 e 733 MB do começo ao fim. O vazamento
  de memória de GPU que o port do inFAMOUS 2 teve não aparece aqui (medido
  em headless e em janela). Trinta minutos da luta na vila no toolkit v20
  (23/12/2026, `PROBE_MEM=30 PROBE_LEAKS=1740`): depois do carregamento, o
  footprint fica parado em 1,34-1,36 GB, o malloc em 124-151 MB (ele chega
  a 354 MB enquanto a fase carrega e devolve), a memória de GPU em
  698-708 MB e a VM do jogo em 367 MB do minuto 3 ao 30. O `leaks` do
  macOS acha 13 KB sem referência, todos numa conexão XPC do sistema (App
  Intents), nada do jogo; nenhum "unresolved indirect call" e nenhum erro
  em 117 mil linhas de log. Uma hora de jogo de verdade, passando por
  várias fases, é a próxima conferência.
- [x] Um encerramento limpo: fechar a janela, Ctrl+C e SIGTERM saem como o
  Cmd+Q e o Quit Game (REQUEST_EXITGAME, exit 0 após `PS3_QUIT_GRACE_MS`,
  nunca durante um save); antes, uma janela fechada deixava o jogo
  rodando.

### Rebuild

- [x] As mudanças do toolkit exportadas como um patch só,
  `patches/ps3recomp-ae92407b-afro.patch` (conferido que aplica num
  `ae92407b` limpo).
- [x] O `tools/setup_toolkit.sh` clona a v0.19.0 e aplica o patch; o
  `tools/export_toolkit_patch.sh` transforma uma pasta do toolkit de volta no
  patch (com os arquivos novos).
- [x] Independente: o `tools/setup.sh` cria o próprio venv (`.venv`) e o
  `tools/fetch_keys.py` grava as chaves APP a partir do `key_vault.cpp` fixo
  do RPCS3 (o EBOOT que ele descriptografa é idêntico, byte a byte, ao
  antigo).

## Depois de jogável (melhorias)

As ideias da Enhanced Edition do
[`afro_samurai_ps3_recomp_enhanced.md`](afro_samurai_ps3_recomp_enhanced.md),
cada uma como opção, com o comportamento original mantido como padrão. Cada
crítica das análises de 2009 precisa ser reproduzida neste build primeiro:
bug do port e bug do jogo original são coisas diferentes.

### Gráficos e resolução

- [x] Resolução interna: 1080p, 1440p, 4K e 5K (`PS3_RES_SCALE`), com
  supersampling quando passa do tamanho da janela. Experimental: ainda não
  jogada por uma sessão inteira.
- [x] SMAA / FXAA, filtragem anisotrópica e nitidez como opções (`PS3_AA`,
  `PS3_ANISO`, `PS3_SHARPEN`). Falta olhar se estragam o cel shading e os
  contornos.
- [ ] Ultrawide, se a câmera e o HUD permitirem. Investigado (08/12/2026),
  não feito. O jogo tira o aspecto da projeção de uma tabela dos modos de
  vídeo nos seus dados (`0x8DB100`: 16:9, depois 4:3 em `0x8DB108`, logo
  após as taxas de atualização), lida uma vez no boot. Posto em 21:9 desde
  o início (freeze do `AFRO_MEMSCAN`), o quadro mantém a largura e perde
  altura (vert-): a câmera guarda um campo de visão **horizontal**. Esse
  campo foi achado: o objeto `afro::ChaseCamera` (vtable `0x8A2F50`) o
  guarda em graus em **+0x60** (83,27 por padrão; near 0,1 em +0x64, far
  10000 em +0x68, posição em +0x30, ponto observado em +0x40), escrito uma
  vez quando a câmera é montada (`func_00188290`), não a cada quadro. A
  receita de hor+ foi conferida na ponte: aspecto 2,333 mais esse campo em
  98,8 graus (2·atan(tan(83,27°/2)·2,333/1,778)) dá a altura do quadro
  16:9 com mais coisa dos lados. Falta: aplicar a todas as câmeras (as
  travadas, as animadas e as das cutscenes têm objetos próprios), alvos de
  render anamórficos no backend (o caminho do `PS3_RES_SCALE` com x e y
  separados) e o HUD mantido em 16:9. O padrão estático (`0x8C6AA8`,
  83,27 / 0,1 / 10000) não é de onde a câmera de perseguição tira o valor.

### Taxa de quadros

- [ ] 60 fps como modo experimental. Não havia folga quando medi
  (13/11/2026, antes do cache de vértices): com o relógio dobrado a vila
  chegou a 23,5 fps. A geração de quadros, na seção do launcher abaixo,
  mostra 60 sem mexer na lógica do jogo. Mapeado (08/12/2026): os relógios
  do próprio jogo seguem o vblank, não os quadros desenhados. Um float de
  tempo de jogo (com algumas centenas de cópias perto de `0x00A7DC4C`)
  andou 0,99 s por segundo a 15-20 fps, antes e depois de a palavra do
  intervalo de flip (`0x967570`) ir de 2 para 1. Então a lógica avança pelo
  tempo decorrido, e rodar a 60 não deve acelerar o jogo. O que falta é
  folga de desempenho e conferir as partes que ainda podem contar quadros
  (blends de animação, janelas de QTE).

### Câmera e controles

- [ ] Uma câmera melhor: distância, colisão, sem perder o Afro atrás da
  geometria. Distância feita (23/12/2026): `AFRO_CAMERA_DISTANCE=50-250`
  (percentual, Jogo > Assistência no launcher). A câmera de perseguição
  (`afro::ChaseCamera`, vtable `0x8A2F50`, atualização `func_001999B8` =
  slot 7 da vtable, alcançada só pela vtable) quer um raio em +0x100 = uma
  mola que assenta na base em +0x1B8 (3,55) + |pitch (+0x108) × +0x1CC
  (3,5)|; a distância que ela alcança fica em +0xC0. A opção envolve a
  atualização com `ppu_register_function` e escala a base e o fator do
  pitch a partir dos valores do próprio jogo a cada quadro
  (`port/gameplay.cpp`). A 150% na vila: raio desejado 5,85, real
  5,85-6,25 (5,4 no padrão), um enquadramento visivelmente mais aberto.
  Colisão e geometria fina continuam abertas: os ajustes do próprio jogo
  (minLength, maxLength, sphereRadius, capsuleRadius, playerBackOff) têm
  nome numa tabela em `0x8C7378`.
- [x] Inversão X/Y independente e sensibilidade (câmera no mouse e
  giroscópio) e remapeamento para DualSense, DualShock 4 e Xbox. Deadzone
  ajustável só no mouse; a dos analógicos é a do jogo.
- [ ] Resposta de pulo e movimento (buffer de entrada, tolerâncias).

### Design do jogo (opcional)

- [ ] Checkpoints extras que restaurem vida, inimigos, scripts e flags sem
  softlocks. Mapeado (08/12/2026): checkpoints são entidades da fase,
  `afro::ent::EntCheckPoint` (vtable `0x8B4D18`, métodos próprios em
  `0x3B3370`-`0x3B3D48`), dez deles na vila, cada um com um id em +0x20
  (9, 20, 21...). Morrer recarrega a fase do último sem tocar no disco
  (nenhuma chamada a `cellSaveData`). O save (`AFRO_0.SAV`, 2849 bytes,
  `cellSaveDataAutoSave2` a partir do gerenciador de save
  `func_0046B100`, alcançado só por ponteiro) guarda o caminho da fase e,
  em 0x94, 20: o id do checkpoint de onde o Continue começa.
- [ ] Um balanceamento opcional dos chefes (avisos de ataque, dano, timing).
  Primeiro passo (14/11/2026): **velocidade do jogo** (`AFRO_GAME_SPEED=50-100`,
  o controle em Jogo > Assistência no launcher). Abaixo de 100% tudo fica
  mais lento por igual, inclusive os avisos de ataque e a janela para
  responder; o som mantém o tom. Medido na vila: 29,3 fps a 100%, 22,4 a
  75% (p50 44,5 ms, desvio 2,9). É um instrumento grosso: não mexe em dano
  nem em um chefe só. A vida do Afro foi achada (08/12/2026). Ela fica
  num componente em `0x900AEE00` (mesmo endereço em toda execução): +0 é
  a vida atual (100 cheia), +4 um medidor que cresce ao jogar. O
  `afro::Player` (vtable `0x8C04A8`) aponta para ele em +0x7AC e a copia
  a cada quadro para +0x264 (atual), +0x268 (máxima) e +0x26C (anterior),
  limitada à máxima (`func_005E0348`). O HUD a recebe por
  `func_00428348`. Toda mudança passa por `AddHealth(componente, delta)`
  (`func_005E5358`, limitada a uma máxima que cresce com o nível). Os
  golpes que o Afro leva vêm do processamento de golpes por quadro
  `func_002433D8`, que a chama com `-(f29 · multiplicador)` em
  `0x24543C`. Envolver o take-damage virtual `0x623288` não faz nada:
  ninguém o chama. Nenhum chefe foi alcançado neste port ainda. Opções de
  dano (23/12/2026, Jogo > Assistência no launcher): **dano causado**
  (`AFRO_DAMAGE_DEALT=50-400`) envolve o tratador de golpes dos outros
  personagens, `func_002249C0(this, alvo, dano)`, alcançado só pela vtable
  +0xE4, e escala o dano a menos que o alvo seja o jogador. Medido na
  luta da vila (`obj` do memscan em `afro::Character`, vtable `0x8A3B08`, a
  cada 3 s com o Afro atacando; a vida de um inimigo fica em +0x264, a
  máxima em +0x268, 80 ali): a 100% os golpes tiram 5, 15 ou 25 e nenhum
  inimigo cai em 60 s; a 1000% um 5 vira 50 (80 → 30), outros vão de 80 a
  0 de uma vez e quatro inimigos somem. **Dano
  recebido** (`AFRO_DAMAGE_TAKEN=0-200`) escala os deltas negativos do
  AddHealth, então a cura não muda. O AddHealth tem 11 chamadas diretas,
  então precisa de uma chamada posta no lift: `tools/apply_ppu_hooks.py` (o
  hook pós-lift do port do inFAMOUS) põe uma em `0x005E5378` e o
  `tools/rebuild.sh` o roda depois do lifter. Compilado e medido
  (23/12/2026, lift v20, Mac): na luta da vila, lendo a vida do componente
  a cada 2 s, o Afro vai de 100 a 0 em uns 40 s com 100% (golpes de 20 e
  40), fica em 100 a luta inteira com 0%, e termina com 55 com 50% (golpes
  de 5, 10 e 15). Sem o hook (um lift feito antes dele) o launcher marca o
  controle com "recompilar" e o port avisa no log.
- [ ] Uma lista de golpes e feedback de combos; cutscenes puláveis onde o
  estado depois delas for seguro de montar. Os vídeos do boot já
  são pulados com START (o menu em uns 18 s em vez de 85 ou mais); as
  cutscenes dentro das fases não foram testadas. Achado (23/12/2026): as
  cutscenes dentro das fases são em tempo real no motor (arquivos de
  legenda `e00a`…`e15a`), não vídeos, então pular uma é levar o script dela
  até o fim, não cortar um vídeo. Testado no New Game a partir de um save
  vazio (23/12/2026, um quadro por segundo): o flashback vai de 45 a 90 s,
  o Ninja Ninja de 95 a 107 s, o controle volta em 108 s. O START avança a
  fala (`EntDialog`: a legenda pula para a última), mas a sequência de
  câmera (`EntSequencer`) segue no mesmo ritmo: controle em 107 s com
  START, 108 sem; no flashback o START não faz nada. Morrer no tutorial
  repete a cena do Ninja Ninja. Pulo feito (23/12/2026):
  `AFRO_SKIP_CUTSCENES=1` (Jogo > Assistência no launcher, "Pular cenas").
  O jogo tem um pulo próprio: a atualização de cada entidade de cena,
  depois de 0,25 s da tomada, lê o controle e com START ou um botão de ação
  (máscara `0xF008`) encerra a tomada do jeito que ela termina quando o
  tempo acaba, mas só se os dados da tomada disserem `skipable` (ao lado de
  `skipableInDevelopment` e `stopPlayerControl` nas tabelas de atributos),
  e poucas tomadas têm isso. A opção liga essa marca antes de cada
  atualização das classes que a checam (`EntCameraTarget`,
  `EntCameraAnim`, `EntMoviePlayer`, `EntSimpleHierarchyPlayer`,
  `EntPaneMoviePlayer` e os players de painéis em quadrinhos
  `EntSimplePanePlayer`, `EntSimplePaneCameraAnim`,
  `EntSimplePaneSetCamera`), todas chamadas pela vtable, então sem refazer
  o lift (`port/gameplay.cpp`). Medido no New Game, Mac: o flashback de
  45 s (painéis) some no primeiro botão, a cena da vila depois dele também,
  e o Afro está na ponte com controle em 60 s em vez de 108 s. Um New Game
  de 300 s com a opção e os botões apertados seguiu normal (a luta na vila,
  mortes e recomeço do checkpoint, o save gravado em `combatintro`
  `CP_start` como sem ela), nenhum erro no log. O jogo já tem uma lista de golpes: um
  menu de habilidades (classe `SkillMenu`) com um vídeo para cada golpe
  (`skill_001`…), então o que falta é o feedback de combos.

### App para instalar e jogar (launcher)

- [x] O launcher de desktop dos ports do inFAMOUS 2 e do Resistance, com as
  cores do jogo (`launcher/`, 2026-11-11): instalação em um botão a partir do
  disco (`tools/install.sh`, retomável), as opções que este runtime tem,
  gerenciador de saves, modo de depuração, atalho Jogar, Adicionar à Steam,
  Parar que fecha o jogo direito, o ícone do jogo rodando no Dock a partir do
  disco do jogador (`PS3_APP_ICON`).
- [x] As opções dos outros launchers, no runtime e no app (2026-11-11):
  resolução interna (`PS3_RES_SCALE`, experimental: 1,5x conferida no jogo,
  -3% de taxa de quadros), MetalFX, vinheta, granulado e LUTs, modos de
  janela, tela e vsync, volume e saída de áudio, remapeamento (o
  `port/input.toml` mantém o layout deste port como padrão), câmera no mouse,
  vibração.
- [ ] Testar jogando: 2x e 3x, sem bordas e uma segunda tela, a câmera no
  mouse, teclas remapeadas, a intensidade da vibração, o volume de ouvido.
- [x] DualSense (2026-11-13), dos ports de Resistance e inFAMOUS: gatilhos
  adaptativos (uma resistência leve, o gatilho segurado treme junto com a
  vibração; o ponto de acionamento não muda), a barra de luz no dourado do
  port brilhando em vermelho nos golpes, a luz do jogador, o giroscópio no
  analógico da câmera, e `PS3_PAD_SDL=0`. Conferido com um controle falso
  (`test_pad_dualsense.c`); ainda não sentido num DualSense de verdade.
- [x] O menu dentro do jogo e o HUD (2026-11-13), do port de Resistance
  (Dear ImGui): F1, Cmd+, ou L3+R3; imagem, som, controles com
  remapeamento, desempenho, Sair. Os filtros de imagem, AA, MetalFX, vsync,
  o modo da janela, volume, vibração, a câmera no mouse e os botões mudam
  com o jogo rodando; o menu guarda isso em `PS3_OVERLAY_INI`. Conferido com
  o teste roteirizado dele em headless (todas as abas, o HUD, um filtro e o
  volume mudados ao vivo, o arquivo salvo, Sair terminando com status 0) e
  numa janela (MetalFX ligado, sem bordas e de volta, vsync desligado).
  Ainda não usado à mão com teclado, mouse ou controle.
- [x] Supersampling (2026-11-13), do window host do port de Resistance:
  uma imagem maior que a janela é reduzida para ela com um filtro Lanczos
  (`PS3_DOWNSCALE=0` desliga), com as bordas preservadas e a nitidez
  depois; um passo 5K (4x). `test_metal_downscale.m`; numa janela 1280x720
  (2560x1440 pixels) 3x e 4x rodaram a abertura a 59 apresentações
  por segundo, medido antes da correção da apresentação dupla: cada quadro
  contava duas vezes, então uns 30 quadros por segundo. Ainda não visto no
  jogo em si.
- [x] Geração de quadros (14/11/2026, `PS3_FRAMEGEN=1`, experimental,
  desligada por padrão, macOS 26+), dos ports de inFAMOUS 2 e Resistance 2:
  o MetalFX cria uma imagem entre cada dois quadros do jogo e a tela mostra
  60 por segundo. A câmera vem das constantes de vértice c0-c3 do jogo
  (transpostas; o cenário em espaço de mundo compartilha uma matriz por
  quadro) e a profundidade do alvo 3D, que aqui é invertida. Em janela:
  300 quadros do jogo, 300 gerados e 300 reais apresentados a cada 10 s;
  2,5 ms de GPU por quadro. No autoteste (um quadro real escondido e
  refeito a partir dos vizinhos, com a câmera girando): erro médio 2,5 e
  5,6 contra 5,4 e 13,0 da mistura simples e 7,1 e 15,8 de repetir o quadro
  anterior. O cenário acompanha a câmera; personagens em movimento rápido
  borram, e o HUD do jogo é interpolado junto (ainda sem separação).
  Falta ver com os olhos, jogando.
- [x] Ícones dos botões que acompanham o controle (14/11/2026,
  `AFRO_BUTTON_ICONS=auto|playstation|xbox|keyboard`, a ideia do port do
  inFAMOUS 2 refeita para este jogo). O jogo desenha cada botão dos avisos
  com uma textura própria de 64x64; o port reconhece as quatro da frente
  (X, círculo, quadrado, triângulo) e as redesenha no lugar: A B X Y com um
  controle Xbox, a tecla configurada sem controle. Com controle PlayStation
  nada muda. Visto no menu (Select / Back) nos dois modos. Os botões de
  ombro ainda não apareceram em nenhum aviso; um controle ligado depois que
  o jogo abriu não troca os ícones já desenhados.
- [x] Pacotes de textura (08/12/2026, do port do Resistance): `PS3_MODS`
  (pacotes em `PS3_MODS_DIR`, o primeiro vence) troca uma textura pelo
  conteúdo (um PNG com o nome de uma chave de 16 dígitos: os bytes da
  textura, o formato base e o tamanho, então ela acompanha a textura onde
  quer que seja carregada), em qualquer tamanho, com mips quando a original
  tem; `PS3_MODS_DUMP=<pasta>` grava cada textura de cor uma vez como
  `<chave>.png` mais um `textures.txt`. A página Gráficos do launcher lista
  os pacotes em `<data>/mods`, em ordem, e liga o dump. Conferido headless
  no menu principal: 13 texturas extraídas; um pacote com a fonte do menu
  em amarelo e o botão X em verde, os dois no dobro do tamanho, aparece
  assim. O motor do Afro atualiza no lugar uma textura que mudou; a imagem
  de um pacote fica fora desse caminho (`test_texture_packs` tem o caso).
- [x] Controles de tom (08/12/2026, do port do inFAMOUS 2): `PS3_SHADOWS`,
  `PS3_MIDTONES`, `PS3_HIGHLIGHTS` (uma curva de tons; preto e branco não
  mexem) e `PS3_CLARITY` (contraste local), -1..1, desligados em 0; ao vivo
  no menu do jogo e em Gráficos > Filtros, junto com as predefinições de
  cor embutidas (`PS3_LUT_PRESET`, quente / frio / filme / vívido), que
  agora também aparecem ali. Conferido headless no menu, mudando ao vivo
  pelo menu: sombras +1 clareia o painel escuro de 22 para 37 (de 255),
  realces -1 leva o texto do título de 95 para 85, o branco continua
  branco.
- [ ] Ainda a trazer dos outros ports: telas largas (ver Ultrawide acima).
  (A saída limpa já estava aqui: `PS3_QUIT_GRACE_MS`.)
- [ ] Atualização do app no lugar, assinada (precisa de uma chave do updater;
  `launcher/README.md`).

### Outras plataformas

- [ ] Android (em andamento, docs/ANDROID.md): o toolkit v0.20 com o
  backend Vulkan. A primeira build do NDK linka (23/12/2026, libmain.so,
  APK de 172 MB). Padrões pensando no aquecimento (sem travar o clock da
  GPU, ADPF só nas duas threads do quadro, present FIFO, voto de 30 Hz,
  alívio térmico); cada alavanca tem sua própria chave para o A/B no
  tablet. Meta: 720p a 30 estáveis sem chegar a 100 °C. Primeiros testes
  no tablet (23/12/2026, luta da vila, 240 s): 25,04 fps, pior trecho de
  5 s 17,9, 192% de um núcleo (a thread do RSX 64), 99,9 °C no pico.
  `SPU_LLAR_MULTI=1` ganhou (+32%, agora padrão); posicionamento de
  threads, present mailbox e as memos do draw engine perderam e ficam
  desligados. Tabela e a fila em docs/ANDROID.md.
- [ ] Windows e Linux, depois que o macOS estiver jogável.

### Fora do escopo por enquanto

- Recursos online, troféus, e pacotes de texturas ou assets que dependam de
  conteúdo de terceiros.

## Devolvendo ao upstream

- [ ] Mandar as correções genéricas do toolkit para o
  [sp00nznet/ps3recomp](https://github.com/sp00nznet/ps3recomp), cada uma com
  um teste: `sys_mempool`, o mapeador com controle e as reservas em ordem
  crescente, `ERROR_CBRESULT` para um callback de stat negativo, `cellKbRead`,
  read / lseek / fstat do lv2 num descritor do `cellFs`, a espera no guard e
  os eventos mandados pelos jobs no percorredor da cadeia, os campos do
  contexto de job antigo, PUTs de DMA no segmento só-leitura descartados.
- [ ] A divisão nos casos das tabelas de salto (`augment_functions.py`) como
  opção do lifter no upstream, para todo port ganhar.
- [x] O próprio repositório git (`afro-samurai-recomp`): os fontes do port, o
  patch do toolkit, README, a licença e um `.gitignore` que bloqueia dados do
  jogo, firmware, chaves e saves.
- [x] `CREDITS.md` (en + pt-BR).
- [x] O repositório publicado no GitHub:
  [erikomis/afro-samurai-recomp](https://github.com/erikomis/afro-samurai-recomp).
