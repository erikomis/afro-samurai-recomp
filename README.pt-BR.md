# Afro Samurai — recompilação estática para PC (macOS)

🌐 [English](README.md) · **Português (BR)**

Port nativo do **Afro Samurai** (PS3, disco `BLUS30264`, v01.00) para
**macOS/arm64**, feito com recompilação estática: o código PowerPC e SPU do
jogo é traduzido para C/C++ e compilado como um executável nativo, com
gráficos em Metal. Não é um emulador.

**Ele chega à gameplay, e o jogo é desenhado corretamente.** O New Game roda
a cutscene de abertura e a fase do tutorial, e o Continue carrega um save na
vila: o Afro, o Ninja Ninja e as fases aparecem com textura e iluminação, com
controle, numa janela. O alvo são os 30 quadros por segundo do PS3 (29,3
medidos na vila), o áudio dentro do jogo soa certo, e um
[launcher](#o-launcher) instala e abre o jogo. O resto da história não foi
testado. Veja [Estado](#estado).


| | |
| --- | --- |
| [<img src="docs/screenshots/03-gameplay-village.png" width="420" alt="Afro de costas, espada na mão, na vila ao entardecer">](docs/screenshots/03-gameplay-village.png)<br>Gameplay: o Afro na vila | [<img src="docs/screenshots/04-ninja-ninja.png" width="420" alt="Ninja Ninja encostado numa árvore perto de uma lanterna acesa">](docs/screenshots/04-ninja-ninja.png)<br>Ninja Ninja |
| [<img src="docs/screenshots/01-main-menu.png" width="420" alt="Menu principal: Continue, New Game, Options, Treasures">](docs/screenshots/01-main-menu.png)<br>O menu principal | [<img src="docs/screenshots/02-loading.png" width="420" alt="A tela 3D de carregamento depois do New Game">](docs/screenshots/02-loading.png)<br>New Game: a tela de carregamento |

O código está em [github.com/erikomis/afro-samurai-recomp](https://github.com/erikomis/afro-samurai-recomp); problemas e
relatos vão para as [issues](https://github.com/erikomis/afro-samurai-recomp/issues).

Construído sobre o [ps3recomp](https://github.com/sp00nznet/ps3recomp), com a
organização e as ferramentas dos outros ports do mesmo autor
([inFAMOUS 2](https://github.com/erikomis/infamous2-recomp),
[Resistance: Fall of Man](https://github.com/erikomis/resistance-recomp),
[Resistance 2](https://github.com/erikomis/resistance2-recomp)).

> [!WARNING]
> **Trabalho em andamento.** Só a fase do tutorial e a vila foram vistas,
> nenhum chefe foi alcançado, e as texturas de grama e folhagem ainda
> aguardam a conferência visual final. Não há releases: você mesmo compila o jogo a partir do seu
> disco. Só macOS com Apple silicon. O que falta está no
> [ROADMAP.pt-BR.md](ROADMAP.pt-BR.md).

> **Este repositório não contém dados do jogo, firmware, chaves da Sony nem
> nada traduzido a partir deles.** Cada um gera tudo isso localmente a partir
> da própria cópia legítima. Projeto de fã, sem afiliação com a Bandai Namco
> Entertainment, a Sony Interactive Entertainment ou a GONZO.

## Metadados do projeto

Os metadados do projeto para catálogos e ferramentas ficam em [`.recomp.json`](.recomp.json),
conforme a [especificação do recomp.board](https://recomp.fyi/spec). Mantenha o arquivo
atualizado quando mudar o estado do projeto, a versão do jogo suportada ou as plataformas de destino.

## Estado

Em 14/11/2026: boot → heaps e construtores estáticos → SPURS e as threads do
jogo → o save é carregado → áudio ligado → os vídeos de logo e de créditos
(`bng.bik`, `two_headbands.bik`, `afro_credit.bik`) → o menu principal sobre
o `background_movie.bik` → New Game ou Continue → a tela 3D de carregamento →
a cutscene de abertura e o tutorial de combate, desenhados corretamente, com
controle (Xbox Series X e DualSense pelo SDL). O RPCS3 rodando o mesmo disco
foi a referência de como a cena deve ficar.

O trabalho mais recente (13 e 14/11/2026):

- **Um cache de vértices no motor de desenho:** a vila foi de 23,0-25,4 para
  28,2-29,3 fps num Mac carregado por outro trabalho
  (`PS3RECOMP_ENG_VCACHE=0` desliga). 10,6 milhões de acertos do cache
  comparados com o resultado sem ele saíram idênticos.
- **Texturas até 8 quadros atrasadas, corrigido:** a conferência rápida do
  cache de texturas perdia as que o jogo atualiza aos poucos.
- **Cada quadro apresentado uma vez:** todo flip aparecia duas vezes, o que
  também fazia os contadores de quadros marcarem o dobro.
- **Menu dentro do jogo e HUD** (F1, Cmd+, ou L3+R3): imagem, som, controles
  e desempenho, mudados durante o jogo.
- **DualSense:** gatilhos adaptativos, a barra de luz, o giroscópio na
  câmera.
- **Avisos de botão** que mostram letras do Xbox ou teclas quando o controle
  em uso não é PlayStation (os quatro botões da frente).
- **Supersampling, resolução interna 5K e geração de quadros**
  (experimental, macOS 26 ou mais novo, desligada por padrão).
- **Uma assistência de velocidade do jogo** (50-100%): o primeiro passo de
  um balanceamento mais justo. O dano ainda não muda.
- **Um teste headless de 25 minutos** na vila, andando e lutando, sem travar
  e sem crescer a memória de GPU.

A maior parte disso foi conferida com roteiros automáticos e testes, não à
mão: veja os problemas conhecidos.

As duas correções que levaram o jogo da geometria explodida a uma cena
correta (07/11/2026):

- **JOBLIST nas cadeias de jobs do SPURS.** O renderizador roda sua cadeia
  de skinning a cada quadro como [JOB paleta] → [JOBLIST de 5 jobs de
  skinning de vértices] → [JOB aviso de volta]. O percorredor HLE tratava o
  JOBLIST como nada, então os jobs de skinning nunca rodavam e uns 100 draws
  de cor por quadro liam sobras de outro escritor no anel visível ao RSX:
  triângulos gigantes esticados. Agora o percorredor roda os jobs de um
  JOBLIST (`SPURS_JC_JOBLIST=0` pula de novo).
- **Um ponteiro do contexto de job por entrada.** Esses jobs de skinning têm
  duas entradas de DMA, e o contexto de job antigo que eles leem lista um
  ponteiro de LS por entrada e depois um por buffer de cache; a entrada 1
  apontava para o cache, então os personagens eram deformados a partir dos
  dados errados (cacos nas cutscenes).

Depois disso (11/11/2026), o áudio e as texturas:

- **Áudio dentro do jogo (lento, borrado, ininteligível em jogo em janela),
  corrigido.** Uma amostra da sessão mostrou a thread SPU do mixer do FMOD
  gastando 84% do tempo no interpretador de SPU: o mixer copia cada um dos
  18 plugins de codec e DSP (imagens SPU 2-19) do EBOOT para um endereço de
  local store diferente daquele em que foram traduzidos, então toda chamada
  perdia o código traduzido e era interpretada, devagar demais para os
  blocos de 5,3 ms do mixer. O `tools/lift_fmod_plugins.sh` (rodado pelo
  `rebuild.sh spu`) agora os traduz como overlays relocáveis; a parte do
  interpretador caiu de 979 de 1162 amostras da thread do mixer para
  nenhuma, com o mesmo nível de saída. Confirmado de ouvido.
  `SPU_RELOC_OFF=1` volta ao interpretador (para comparação).
- **Alpha-to-coverage (cartões de grama e folhagem desenhados como
  retângulos escuros).** O título recorta esses cartões com
  alpha-to-coverage (`SET_ANTI_ALIASING_CONTROL`, `0x1D7C`), que o motor de
  desenho ignorava. Sem alvo multisampled, agora é emulado como um alpha
  test em 0,5 (`PS3RECOMP_ENG_A2C=0` volta a ignorar o registrador).
- **Blits 2D apagando o estado de alpha test do 3D.** Os blits de imagem
  escalada NV3089 do título (subcanal 5) caíam no arquivo de registradores
  3D porque o motor de desenho removia o subcanal, então todo cartão
  recortado depois do primeiro blit perdia o alpha test. Agora só os
  subcanais 3D chegam ao motor (`GCM_ENGINE_3D_SUBCH=1`, definida pelo
  port): os 83 draws despejados na vila leem o alpha test do título (antes
  era lixo em 966 de 1178).

Mais tarde no mesmo dia, velocidade e arrumação:

- **Taxa de quadros no jogo: 26,1 -> 28,9 fps.** Nos mesmos 60 s de uma
  caminhada headless na vila, o p95 foi de 64 para 42 ms, o p99 de 83 para
  57 ms, e os quadros acima de 50 ms de 12,4% para 2,0%. A JOBLIST de
  skinning de vértices rodava os jobs um depois do outro num único thread,
  94% ocupado, e o thread de render esperava por ela a cada quadro; agora
  ela roda em quatro threads, como o gerenciador de jobs do SPURS espalha
  uma lista pelas SPUs (`SPURS_JC_JOBLIST_PAR=4`, definida pelo port). A
  drenagem da FIFO também gasta menos CPU por draw (17,8 -> 14,3 ms por
  quadro): mapa direto na deduplicação de vértices, laço próprio para as
  normais compactadas `CMP32` e hash de textura em quatro faixas.
- **Traduções de shader guardadas entre execuções.** O `run.sh` exportava
  uma variável que nada lê, então cada execução traduzia cada shader de
  novo; agora ele define `PS3RECOMP_MSL_CACHE=cache/msl` (pior quadro nos
  primeiros minutos de jogo 481 -> 261 ms).
- **Sair do jogo.** Fechar a janela deixava o jogo rodando sem janela;
  agora fechar, Ctrl+C e SIGTERM saem como o Cmd+Q e o Quit Game do console
  (REQUEST_EXITGAME, depois exit 0 após `PS3_QUIT_GRACE_MS`, nunca com um
  save sendo gravado).
- **Sessões longas.** Dez minutos headless: memória estável em ~600 MB do
  quarto minuto em diante, nenhum "unresolved indirect call".

Antes, no mesmo dia, o slot inicial dos vertex programs: os destinos de
salto no microcódigo de vértice do RSX são absolutos, e traduzir todo
programa como se começasse no slot 0 deixava os programas com salto rodando
16.384 vezes por vértice (0,4–3 s de GPU por quadro).

O que foi preciso, com a causa de cada um:

- **Pools de memória:** o jogo cria e destrói milhares de `sys_mempool`
  pequenos (uns 3.800 em dois minutos; classes de 16, 32 e 64 bytes). O
  `sysPrxForUser` agora implementa `try_allocate` / `allocate` / `free` /
  `destroy`, escreve as contagens em big-endian e entrega handles marcados com
  geração, para que o handle de um pool destruído nunca seja reaproveitado por
  engano (`SYS_MEMPOOL_LOG=1` rastreia).
- **O mapeador de memória:** o jogo coloca as próprias páginas de heap de
  1 MB com `sys_mmapper_map_memory` ao lado desses pools de 256 KB. O cursor
  sem controle sobrepunha os dois (um array de blocos levava `memset` por
  cima de nós de lista vivos), depois ficava sem espaço de endereços e o jogo
  chamava `abort()`. O mapeador agora mantém um mapa de dono por página, com
  map / unmap / free de verdade e busca next-fit por reserva
  (`PS3_MMAPPER_TRACK=1`, ligado por padrão).
- **Seis reservas em ordem crescente:** o jogo reserva 512 MB mais
  5 × 256 MB de espaço de endereços e decide o `free()` pela faixa de reserva
  em que o ponteiro cai, então elas precisam vir em ordem crescente. Duas
  voltavam `ENOMEM`. Com `PS3_MAPPER_WIDE=1` (ligado por padrão) elas sobem
  e podem englobar as janelas do próprio runtime, que o mapeador com controle
  nunca entrega.
- **Os plugins SPU do FMOD:** a tarefa do mixer do FMOD Ex carrega seus
  plugins de DSP e codec como overlays e pula para dentro deles (LS
  `0x25A18`). Sem código traduzido ali o job terminava, e a thread de eventos
  do FMOD esperava para sempre pela event flag do mixer segurando o lwmutex
  de que a thread principal precisava (hoje eles são traduzidos, veja a
  correção do áudio acima). `SPU_INTERP_UNLIFTED` (ligado por
  padrão) interpreta o que não tem corpo traduzido, como no port do Deadpool.
- **Primeiro save:** sem save ainda, o callback de stat do jogo responde
  `ERR_NODATA`; o firmware transforma isso em `ERROR_CBRESULT`, que é como o
  jogo sabe que deve criar um. O toolkit respondia `ERROR_NODATA`, e o jogo
  dizia que os dados salvos "parecem estar danificados" e parava.
  `SAVEDATA_CBRESULT_STRICT=1` (ligado por padrão) responde como o firmware;
  agora o jogo grava e lê de volta o `AFRO_0.SAV`.
- **`cellKbRead`:** o jogo consulta o teclado a cada quadro por
  `cellKbRead` (NID `0xFF0A21B7`, o nome do SDK para `cellKbGetData`). Não
  estava resolvido, o caminho genérico respondia `CELL_OK` sem escrever nada,
  e o jogo lia o que estivesse na pilha como eventos de tecla.
- **Filas lock-free do SPURS:** `_cellSpursLFQueuePushBody` foi
  implementado sobre a linha canônica de 128 bytes da `CellSyncLFQueue` que o
  consumidor SPU lê, e uma tarefa que estaciona em `WAIT_SIGNAL` com a fila já
  tendo entradas continua em vez de dormir (os dois trazidos da árvore do
  Resistance 2; `SPURS_LFQ_NOWAKE=1` desliga o segundo).
- **Os vídeos (tela preta no boot):** o jogo abre cada vídeo com
  `cellFsOpen` e entrega o descritor ao Bink, que faz seek e lê com as
  syscalls cruas do lv2 (818/802). Elas têm a própria tabela de descritores e
  não sabiam nada de um descritor do `cellFs`, então todo vídeo falhava ao
  abrir e o boot ficava em quadros pretos depois do `bng.bik`. Agora read,
  lseek e fstat do lv2 recorrem à tabela do `cellFs`.
- **A cadeia de jobs de skinning (congelado depois do New Game):** a thread
  de render espera um evento da cadeia de skinning em SPU do NTG, e ninguém a
  percorria. Os binários dos jobs são blobs crus, não ELFs SPU, então nunca
  eram traduzidos ("dispatch MISS"); o `tools/lift_jobs.sh` traduz. A cadeia é
  disparada no boot e fica parada no guard até começar um jogo, e o
  desistir-depois-de-20-s do percorredor a encerrava
  (`SPURS_JG_WAIT_FOREVER=1`). O último job do anel manda o único evento por
  volta que a thread de render espera, numa fila de profundidade 1, e um
  evento sintético por job a enchia antes (`SPURS_JC_EVENT_FROM_JOB=1`). E o
  job lê a contagem de buffers e a tag de DMA além dos 48 bytes do contexto
  de job (um layout mais antigo); sem eles, parava no próprio guard ou fazia
  PUT de todo o local store por cima do código do jogo em `0x10000`
  (`SPURS_JOB_CTX_V1=1`). Um PUT de DMA no segmento só-leitura do executável
  agora é descartado, como dá falha no hardware.
- **Tabelas de salto (New Game girando num NULL):** o lifter resolve um
  `switch` só com os casos que estão dentro da função que ele traduziu, e os
  casos depois do ponto onde ele cortou uma função grande iam pelo fallback
  de chamada indireta, que precisa de uma função traduzida no endereço do
  caso. O despachante de mensagens do motor (`func_001EA288`, 4.191 casos)
  perdia o caso `0x1F079C` assim. O `tools/augment_functions.py` divide a
  lista de funções em cada alvo das tabelas do `tools/jumptables.txt` antes
  de traduzir.

Problemas conhecidos, sendo resolvidos:

- **A grama do pátio ainda não foi confirmada a olho.** As duas correções
  de textura acima foram conferidas em testes headless (os registradores de
  alpha saem certos nos 83 draws despejados; a grama aparece como lâminas na
  cutscene), mas a conferência final da grama do pátio numa sessão em janela
  está pendente. Outras texturas quebradas podem restar e ainda não foram
  reportadas: abra uma [issue](https://github.com/erikomis/afro-samurai-recomp/issues) com uma captura de tela.
- **Só a fase do tutorial (New Game) e a vila (Continue) foram vistas**, a
  vila por 25 minutos seguidos num teste por roteiro; o resto do jogo não
  foi testado e nenhum chefe foi alcançado. O jogo ainda não foi visto
  gravando um checkpoint novo mais adiante.
- **Não usados à mão:** o menu dentro do jogo, os gatilhos, a luz e o
  giroscópio de um DualSense de verdade, os avisos com um controle Xbox de
  verdade, a geração de quadros e o supersampling durante o jogo.
- **A geração de quadros** borra personagens em movimento rápido e interpola
  o HUD do jogo junto com o resto.
- **Memória:** 1,5-1,6 GB numa luta de 9 minutos com o cache de vértices
  ligado.
- **O ritmo dos quadros** ainda não é uniforme: na vila, com o cache de
  vértices, 29,3 fps com p99 de 54 ms numa máquina carregada; ainda não
  medido com a máquina livre nem em outras fases.
- **Teclado e mouse** não foram testados; o controle funciona.
- Um teste headless parou uma vez enquanto carregava a fase (depois que o
  `LoadRenderThreadProc` terminou); não se repetiu, não foi investigado.

## Como funciona

1. **Descriptografar** o `EBOOT.BIN` do seu disco (um SELF de disco,
   `key_rev 0x0001`, tipo APP) em `game/EBOOT.elf` com o
   `tools/decrypt_self.py` e o seu próprio arquivo de chaves. Não precisa do
   RPCS3.
2. **Analisar e traduzir** com o `ppu_loader.py` e o `ppu_lifter.py` do
   toolkit: 12.869 funções na tabela OPD, 32.951 emitidas pelo lifter, como
   C++ em `recompiled/BLUS30264/` (16 unidades de tradução). Antes da
   tradução, o `tools/augment_functions.py` acrescenta à lista de funções os
   alvos das tabelas de salto do `tools/jumptables.txt`.
3. **Código SPU:** os 20 ELFs SPU embutidos no EBOOT são recortados pelo
   `extract_spu_images.py` do toolkit e traduzidos pelo `tools/lift_spu.sh`
   em `port/spu/`: EDGE ZLIB inflate (`spu_0000`), o mixer SPURS do FMOD Ex
   (`spu_0001`, traduzido com o retorno de cada chamada como entrada, para os
   plugins voltarem para código traduzido) e 18 plugins de codec e DSP do
   FMOD (`spu_0002`–`spu_0019`). Os binários de job SPURS da cadeia de
   skinning não são ELFs: `tools/extract_jobs.py` os extrai do EBOOT e o
   `tools/lift_jobs.sh` traduz (o job de skinning de 17.552 bytes
   `8B2B4776E3A079D8` e o job de 112 bytes ao lado dele, `37DA975A7C220171`).
4. **Compilar** com CMake/Ninja contra o toolkit: o runtime (syscalls do
   LV2, bibliotecas de firmware em HLE, SPURS, o backend RSX em Metal) mais o
   código traduzido, em `build/BLUS30264/AfroSamuraiRecomp`.

O jogo usa o motor próprio da Namco Bandai, o **NTG** (caminhos
`nhi/ntg/...`), não a Unreal Engine 3: scripts e configuração em arquivos
`.ini` e `.ntg` dentro do `ps3.psarc` (2,7 GB, todo o conteúdo do jogo),
vídeos Bink, áudio FMOD Ex, NavPower para a navegação da IA e EDGE 1.2.3.0.
Não tem PRX próprio e importa 156 funções de firmware de 12 bibliotecas;
salva pelo `cellSaveData` e mantém um cache em `/dev_hdd0/game/ntg_cache` e
em `/dev_hdd1`. O inventário completo está em
[`docs/game-manifest.md`](docs/game-manifest.md).

O toolkit é o ps3recomp **v0.19.0** do upstream (`ae92407b`) mais as
mudanças deste port (os pools de memória, o mapeador com controle, a
resposta do primeiro save, `cellKbRead`, a fila lock-free e as cadeias de
jobs do SPURS, o cache de vértices, as opções de imagem, o menu dentro do
jogo com Dear ImGui, a geração de quadros, os extras do controle), que são
genéricas e controladas por variáveis de ambiente, guardadas num patch só:
[`patches/ps3recomp-ae92407b-afro.patch`](patches/). O
`tools/setup_toolkit.sh` clona o upstream, faz checkout do `ae92407b` e aplica
o patch ao lado deste repositório (`../ps3recomp-afro`); o
`tools/export_toolkit_patch.sh` grava um checkout alterado de volta no patch.

## Compilando a partir do código

### O que você precisa

- Um Mac com Apple silicon (macOS com Metal). Cada pedaço traduzido tem
  dezenas de MB de C++ e o clang usa 3–4 GB em um; o `tools/build.sh` limita
  a compilação a duas de cada vez e vigia a memória e o disco.
- O seu próprio **disco do Afro Samurai, `BLUS30264`**, em ISO. Coloque-o
  (ou um link para a pasta dele) em `game_iso/`; ele é montado só para
  leitura e nunca é alterado.
- Xcode Command Line Tools e Homebrew:

```sh
brew install cmake ninja sdl2 glslang spirv-cross spirv-tools ffmpeg python@3.12
```

### Preparando

```sh
git clone https://github.com/erikomis/afro-samurai-recomp.git
cd afro-samurai-recomp
tools/setup.sh              # toolkit, venv do Python, chaves; não compila
tools/setup.sh --check      # só confere
```

O `tools/setup.sh` coloca o toolkit ps3recomp em `../ps3recomp-afro`
(`PS3RECOMP_DIR` muda isso) com o `tools/setup_toolkit.sh`, cria o venv do
Python deste repositório (`.venv`, a partir do `python3.12`; `PYBIN` escolhe
outro) com o `requirements.txt` do toolkit e grava o arquivo de chaves do
SELF do disco com o `tools/fetch_keys.py`. As chaves vêm do `key_vault.cpp`
público do RPCS3 num commit fixo, conferido pelo SHA-256 (`--keys-source
ARQUIVO` usa o arquivo do disco); nenhuma chave fica neste repositório. O
arquivo vai para
`~/Library/Application Support/afro-samurai-recomp/keys/self_keys.txt`, modo
600 (`AFRO_KEYS` muda o lugar).

### Compilando

```sh
tools/rebuild.sh            # stage, decrypt, analyse, lift, spu, build
```

O `tools/rebuild.sh` roda estes passos (rode qualquer um sozinho pelo nome,
por exemplo `tools/rebuild.sh spu build`):

| Passo | O que faz |
| --- | --- |
| `stage` | monta a ISO só para leitura (`tools/mount.sh`) e copia o `EBOOT.BIN` e o `PARAM.SFO` para `game/` |
| `decrypt` | `tools/decrypt_self.py` com `$AFRO_KEYS` → `game/EBOOT.elf` |
| `analyse` | `ppu_loader.py` → `analysis/BLUS30264/` |
| `lift` | `ppu_lifter.py` → `recompiled/BLUS30264/` (`CHUNKS`, padrão 12; `JOBS` limita o paralelismo) |
| `spu` | `extract_spu_images.py` e `tools/lift_spu.sh` → `port/spu/` |
| `build` | CMake (uma vez) + `tools/build.sh` → `build/BLUS30264/AfroSamuraiRecomp` |

A etapa `spu` também extrai os dois jobs crus conhecidos da cadeia de skinning
diretamente do EBOOT descriptografado, valida SHA-256 e fingerprints do runtime
e os traduz. Não é necessário capturá-los em execução. Para fazer só isso, use
`tools/lift_jobs.sh`. Jobs adicionais ainda podem ser capturados com `SPU_DUMP_MISS`.

A primeira compilação passa por muito código gerado e demora. Compile
sempre pelo `tools/build.sh`: ele se recusa a começar enquanto outro Ninja
estiver rodando (inclusive o de outro port), para se a memória ficar baixa
(código de saída 99) e pede `BUILD_ALLOW_FULL=1` antes de recompilar muitos
pedaços traduzidos de uma vez (`tools/build.sh --check` diz o que seria
recompilado; `BUILD_JOBS` define as compilações em paralelo, padrão 2). As
ferramentas rodam no venv que o `tools/setup.sh` cria (`PY=<python>` escolhe
outro, Python 3.10 ou mais novo).
Os caminhos estão no [`tools/env.sh`](tools/env.sh).

## Jogando

A história vai do New Game até a primeira fase (veja o estado acima). Para rodar:

```sh
tools/run.sh
```

Ele monta a ISO, liga o `PS3_GAME` do disco à raiz do VFS e mantém o
`/dev_hdd0` e o `/dev_hdd1` na pasta `rpcs3/` deste repositório, nunca na
instalação do RPCS3, então um teste não mexe nos seus saves do RPCS3.
Argumentos a mais são variáveis de ambiente: `tools/run.sh PS3_VERBOSE=1`.

### O launcher

[`launcher/`](launcher/) é um app de desktop (Tauri) para instalar e jogar
sem terminal, feito como os launchers dos ports do inFAMOUS 2 e do
Resistance e com as cores do jogo. **Instalar o jogo** vai da imagem do seu
disco até o Jogar num botão só (as Command Line Tools, as ferramentas de
build do Homebrew, as fontes, o `tools/install.sh`: setup, stage, decrypt,
analyse, lift, SPU, build; retoma de onde parou). **Jogar** inicia o jogo com
o ambiente do `tools/run.sh` e as opções escolhidas (janela, tela cheia ou
sem bordas, a tela, vsync; resolução interna até 5K (experimental), geração de quadros (experimental), MetalFX,
FXAA/SMAA, nitidez, filtragem anisotrópica 16×, gama, vibrância, contraste,
vinheta, granulado, LUT de cor ou predefinição, a curva de tons e a
claridade; pacotes de textura e a extração de texturas; o cache de shaders, o skinning em paralelo; o
idioma do console, os vídeos, volume, saída de áudio, mudo; teclado, mouse e
controle remapeáveis, a câmera no mouse, vibração, os extras do DualSense, os
ícones dos botões; o menu dentro do jogo; a velocidade do jogo); **Parar** fecha o jogo
direito. Ele também tem gerenciador de saves (backups, cópias de e para o
RPCS3, .zip), modo de depuração com captura de quadros e resumo do log, o
log do jogo, o atalho Jogar, Adicionar à Steam, e o ícone no Dock e no jogo
rodando desenhado a partir do seu próprio disco. Para compilar:

```sh
tools/rebuild.sh launcher   # -> build/launcher/Afro Samurai Launcher.app (Node 20+, Rust)
```

Os saves dele ficam em `~/Library/Application Support/afro-samurai-recomp`, não
em `rpcs3/`: escolha essa pasta como pasta de jogo (Jogo > Pasta de jogo) para
dividir os saves com o `tools/run.sh`. Detalhes em
[`launcher/README.md`](launcher/README.md).

### Ambiente

| Variável | Efeito |
| --- | --- |
| `PS3RECOMP_DIR` | o checkout do toolkit (padrão `../ps3recomp-afro`) |
| `AFRO_KEYS` | o arquivo de chaves que o `fetch_keys.py` grava e o `decrypt_self.py` lê |
| `AFRO_VENV`, `PY` | o venv do Python (`.venv`) e o interpretador dele |
| `AFRO_ISO_DIR`, `AFRO_MOUNT` | onde está a ISO (`game_iso/`) e onde ela é montada (`/Volumes/AFRO_SAMURAI`) |
| `PS3_HDD0_ROOT`, `PS3_HDD1_ROOT` | as pastas de HDD do jogo (`rpcs3/dev_hdd0`, `rpcs3/dev_hdd1`) |
| `PS3_VERBOSE=1` | o log completo do runtime (desligado no `run.sh`) |
| `PS3_QOS=0` | deixa a prioridade de thread padrão do macOS (por padrão as threads do jogo rodam como user-interactive, fora dos núcleos de eficiência) |
| `PS3_MMAPPER_TRACK=0` | o mapeador de memória volta ao cursor sem controle (traz o `abort()` de volta) |
| `PS3_MAPPER_WIDE=0` | as seis reservas voltam à janela estreita (dois `ENOMEM`) |
| `PS3_MMAPPER_FIRSTFIT=1` / `PS3_MMAPPER_ZERO=1` | first-fit em vez de next-fit (medido pior) / zerar as páginas ao mapear |
| `SAVEDATA_CBRESULT_STRICT=0` | `ERR_NODATA` volta a ser `ERROR_NODATA` (a parada do "save danificado") |
| `SPU_INTERP_UNLIFTED` | interpreta o código SPU sem corpo traduzido (definida pelo `port/main.cpp`; ainda sem como desligar) |
| `SPU_RELOC_OFF=1` | deixa os 18 overlays de plugin do FMOD com o interpretador de SPU (A/B da correção do áudio) |
| `PS3RECOMP_ENG_A2C=0` | volta a ignorar o alpha-to-coverage (`0x1D7C`), e os cartões recortados saem inteiros |
| `GCM_ENGINE_3D_SUBCH=0` | os métodos de blit 2D voltam ao arquivo de registradores 3D (a grama perde o alpha test; o port define 1) |
| `PS3RECOMP_ENG_TEXHASH_FULL=1` | calcula o hash das texturas inteiras a cada quadro; desnecessário desde a correção das texturas atrasadas, mantido para comparação |
| `PS3RECOMP_ENG_TEXHASH_STATS=1` | mostra cada textura que a conferência rápida perdeu (dali em diante ela é conferida inteira em todo uso) |
| `AFRO_PRESENT_TWICE=1` | apresenta cada flip duas vezes, como antes de 13/11/2026 (para comparação) |
| `PS3_AUDIO_DOWNMIX=itu` | rebaixamento estéreo opcional da mixagem multicanal (desligado por padrão) |
| `SPURS_JC_JOBLIST_PAR=<n>` | roda os jobs de uma JOBLIST em até n threads (o port define 4; 0 = um depois do outro) |
| `PS3RECOMP_VTX_REMAP_HASH=1` | a deduplicação de vértices volta a usar o hash em todo draw (A/B) |
| `PS3RECOMP_MSL_CACHE=<pasta>` | onde ficam as traduções de shader (`run.sh`: `cache/msl`) |
| `PS3_QUIT_GRACE_MS` | quanto tempo uma saída espera o jogo antes de encerrá-lo (padrão 3000) |
| `PS3_RES_SCALE=1.5\|2\|3\|4` | resolução interna: os alvos de render em 1080p, 1440p, 4K ou 5K em vez de 1280×720 (experimental; 1,5 mediu -3% de taxa de quadros) |
| `PS3_DOWNSCALE=0` | supersampling desligado: por padrão uma imagem maior que a janela é reduzida para ela com um filtro Lanczos; `0` faz a amostragem bilinear de antes |
| `PS3_FRAMEGEN=1` (`PS3_FRAMEGEN_LOG=1`, `PS3_FRAMEGEN_TEST=<pasta>`, `PS3_FRAMEGEN_VPCONST`, `PS3_FRAMEGEN_VPCONST_ROWVEC`, `PS3_FRAMEGEN_LOG_CONSTS=<s>`) | geração de quadros, experimental, macOS 26+: uma imagem do MetalFX entre cada dois quadros do jogo, 60 na tela; o relatório a cada 10 s, o autoteste headless, onde a câmera está nas constantes de vértice (definido pelo port: slot 0, transposta), e um despejo das constantes para achá-la |
| `PS3RECOMP_ENG_VCACHE=0`, `PS3RECOMP_ENG_VCACHE_MB=<n>`, `PS3RECOMP_ENG_VCACHE_STATS=1`, `PS3RECOMP_ENG_VCACHE_VERIFY=1` | o cache de vértices do motor de desenho: desligado, o limite de memória (256 MB), contagem de acertos a cada 300 quadros, e um modo de teste que compara cada acerto com o resultado sem cache |
| `PS3_SHADER_TIMING=1` | registra quanto cada pipeline novo custou à thread do RSX: as duas funções e o estado do pipeline, em ms |
| `AFRO_GAME_SPEED=<50-100>` | assistência: o jogo inteiro mais lento, em porcentagem (inimigos, chefes, avisos de ataque e o tempo para responder); o som mantém o tom; 100 é o ritmo do console |
| `AFRO_BUTTON_ICONS=auto\|playstation\|xbox\|keyboard` | os avisos de botão: os símbolos PlayStation do jogo, A B X Y, ou as teclas configuradas; auto segue o controle conectado ao abrir |
| `PS3RECOMP_ENG_TEXDUMP=<pasta>` | desenvolvimento: despeja o primeiro nível de cada textura 2D pequena uma vez, para achar a arte de um jogo (como os ícones dos botões foram achados) |
| `AFRO_MEMSCAN=<pasta>` | desenvolvimento: um scanner da memória do jogo comandado por um arquivo (`port/memscan.cpp`), para achar onde o jogo guarda um valor |
| `PS3_UPSCALE=metalfx`, `PS3_VSYNC=0`, `PS3_WINDOW_MODE=fullscreen\|borderless`, `PS3_DISPLAY`, `PS3_WINDOW_SIZE` | ampliação MetalFX até a janela, sem vsync, o modo, a tela e o tamanho da janela (Cmd+F alterna) |
| `PS3_AA`, `PS3_SHARPEN`, `PS3_ANISO`, `PS3_VIBRANCE`, `PS3_CONTRAST`, `PS3_VIGNETTE`, `PS3_GRAIN`, `PS3_LUT` | o passe final: FXAA/SMAA, nitidez, filtragem anisotrópica, filtros de cor, um LUT no layout do ReShade |
| `PS3_SHADOWS`, `PS3_MIDTONES`, `PS3_HIGHLIGHTS`, `PS3_CLARITY` (-1..1), `PS3_LUT_PRESET=warm\|cool\|film\|vivid` | a curva de tons (preto e branco não mexem), o contraste local, um ajuste de cor embutido |
| `PS3_MODS=<pacote>,..`, `PS3_MODS_DIR=<pasta>`, `PS3_MODS_DUMP=<pasta>` | pacotes de textura: pastas de PNGs com o nome da chave de 16 dígitos da textura que trocam (o primeiro pacote vence, qualquer tamanho); o dump grava cada textura de cor uma vez como `<chave>.png` |
| `PS3_AUDIO_VOLUME=0..100`, `PS3_AUDIO_MUTE=1`, `PS3_AUDIO_DEVICE=<nome>` | volume geral, mudo, o dispositivo de saída |
| `PS3_INPUT_MAP=<input.toml>`, `PS3_INPUT_MODE`, `PS3_MOUSE*`, `PS3_RUMBLE*` | o arquivo de controles (`run.sh`: `port/input.toml`, o layout deste port), só teclado ou só controle, a câmera no mouse, vibração |
| `PS3_PAD_ADAPTIVE=<0-8>`, `PS3_PAD_LIGHT=<RRGGBB>\|off`, `PS3_PAD_LIGHT_HIT=0`, `PS3_PAD_GYRO=<0-400>` (`_MODE=always\|l1\|l2`, `_INVERT_Y=1`), `PS3_PAD_SDL=0` | DualSense: a resistência dos gatilhos (3; o gatilho segurado treme junto com a vibração), a cor da barra de luz (`run.sh`: dourado) e o brilho vermelho nos golpes, o giroscópio somado ao analógico da câmera (desligado); `PS3_PAD_SDL=0` ignora os controles físicos |
| `PS3_OVERLAY=0`, `PS3_OVERLAY_HUD=1`, `PS3_OVERLAY_INI=<arquivo>`, `PS3_OVERLAY_ACCENT=<RRGGBB>`, `PS3_OVERLAY_LANG=en\|pt`, `PS3_OVERLAY_PAD=0`, `PS3_INPUT_MAP_SAVE=<arquivo>` | o menu dentro do jogo e o HUD (F1 / fn+F1, Cmd+, ou L3+R3): desligado, o painel de desempenho desde o início, onde ele guarda o que o jogador muda (`run.sh`: `rpcs3/overlay.ini`, só em janela), a cor de destaque (`run.sh`: o vermelho do port), o idioma, sem L3+R3, e onde um botão remapeado nele é salvo (`run.sh`: `rpcs3/input.toml`, então o `port/input.toml` nunca é escrito) |
| `PS3_APP_ICON=<png>` | o ícone da janela do jogo no Dock (o launcher passa um desenhado do `ICON0.PNG` do seu disco) |
| `SPURS_LFQ_NOWAKE=1` | desliga a correção de despertar da fila LF (para comparação) |
| `SPURS_JG_WAIT_FOREVER=0` | o percorredor da cadeia de jobs volta a desistir de um guard fechado depois de 20 s (a cadeia de skinning morre antes do New Game) |
| `SPURS_JC_EVENT_FROM_JOB=0` | volta um evento sintético por job (o evento da thread de render se perde) |
| `SPURS_JOB_CTX_V1` | preenche os campos do contexto de job antigo que o job de skinning lê (definida pelo `port/main.cpp`; ainda sem como desligar) |
| `SPU_DUMP_MISS=<pasta>` | grava em `<pasta>` todo binário de job SPU sem código traduzido (para o `tools/lift_jobs.sh`) |
| `SYS_MEMPOOL_LOG=1`, `PS3_MEMTRACE=1`, `PS3_LFQ_LOG=<n>` | rastreia mempools / reservas de endereço / os n primeiros pushes na fila LF |
| `AFRO_TEXT_RO=1` | deixa o código do jogo só-leitura depois do carregamento, para uma escrita do host nele (uma cópia HLE, um DMA de SPU, uma leitura de arquivo) parar mostrando quem chamou; `AFRO_TEXT_RO_CONT=1` relata cada escritor uma vez e continua |
| `AFRO_WRAP=<programa>` | roda o jogo dentro de um wrapper (um script de depurador) |

Os padrões que a `afro_defaults()` define no [`port/main.cpp`](port/main.cpp),
a não ser que já estejam no ambiente: `PS3_MMAPPER_TRACK=1`,
`PS3_MAPPER_WIDE=1`, `SPU_INTERP_UNLIFTED=1`, `SAVEDATA_CBRESULT_STRICT=1`,
`SPURS_JG_WAIT_FOREVER=1`, `SPURS_JC_EVENT_FROM_JOB=1`, `SPURS_JOB_CTX_V1=1`,
`SPURS_JC_JOBLIST_PAR=4`, o ritmo de flip (`GCM_PREPAREFLIP_FIFO=2`,
`GCM_FLIPCB_ONTICK=1`, `GCM_SEMA_ACQUIRE=1`, `GCM_SEMA_ACQUIRE_MS=250`),
`GCM_ENGINE_3D_SUBCH=1` e a câmera da geração de quadros
(`PS3_FRAMEGEN_VPCONST=0`, `PS3_FRAMEGEN_VPCONST_ROWVEC=1`).

### Diagnóstico

`tools/probe.sh <rótulo> <segundos> [VAR=valor ...]` roda o build headless
com limite de tempo e grava `cache/probe/<rótulo>.log` e um dump de quadro,
`<rótulo>.ppm`, a cada 120 apresentações. `PROBE_SNAP=<s>` guarda uma cópia
do dump mais recente a cada `s` segundos, para o teste mostrar uma sequência
e não só o último quadro. Os botões vêm de um script,
`PAD_SCRIPT="<seg>:<máscara>,..."` (START `0x0008`, UP `0x0010`, DOWN
`0x0040`, CROSS `0x4000`, CIRCLE `0x2000`, SQUARE `0x8000`, TRIANGLE
`0x1000`; `PAD_CLOCK=flips` conta flips em vez de segundos). Ele só encerra o
processo que ele mesmo iniciou.

```sh
PROBE_SNAP=5 tools/probe.sh boot 80
```

Até o New Game, como testado (START a cada segundo de 85 a 100 s, pelos
vídeos e pela tela de título, depois CROSS a cada 2 s de 101 a 145 s pelo
menu; o tempo pode falhar, rode de novo se falhar):

```sh
B=""; for t in $(seq 85 100); do B="$B$t:0x0008,"; done
for t in $(seq 101 2 145); do B="$B$t:0x4000,"; done
PROBE_SNAP=10 tools/probe.sh newgame 240 PAD_SCRIPT="${B%,}" SPU_DUMP_MISS=$PWD/cache/jobs
```

Tempos de quadro: `PS3_FTRACE=<início s>:<segundos>:<arquivo>` grava uma
linha do tempo (o `include/ps3emu/ps3_ftrace.h` do toolkit), e o
`tools/frametimes.py <arquivo> [--kind flip|present]` mostra a taxa de
quadros, p50/p95/p99/máximo e a fração de quadros acima de 1,5x e 2x um
quadro de 30 fps; o `tools/ftrace_report.py` do toolkit diz o que cada
thread fez em cada quadro.

Com um save presente o menu abre em Continue, então o roteiro acima carrega
o save. Para o New Game, use uma pasta de saves nova, o que também deixa o
seu save de fora: acrescente `PS3_GAMEDATA_ROOT=<pasta vazia>
PS3_HDD0_ROOT=<pasta vazia>/dev_hdd0`. START pula os vídeos do boot:
apertado a cada 2 s a partir dos 12 s, o menu aparece em uns 18 s. Os testes
rodam mudos (`PS3_AUDIO_MUTE=0` entre as variáveis traz o som de volta).

Um ponto mais adiante do jogo: `tools/install_savedata.py <pasta do save>
<pasta de teste>/dev_hdd0/home/00000001/savedata` instala um save feito num
PS3 (decifra o `AFRO_0.SAV` com as chaves de
`~/Library/Application Support/afro-samurai-recomp/keys/savedata_keys.txt`,
nunca neste repositório), e `--level <nome>` aponta uma cópia para outra fase
(experimental). Rode com `PS3_GAMEDATA_ROOT=<pasta de teste>
PS3_HDD0_ROOT=<pasta de teste>/dev_hdd0`.

Iniciar o jogo pelo depurador não funciona direito; anexar o `lldb` ao
processo já rodando funciona, e a memória do guest é lida pelo símbolo
`vm_base` (big-endian).

## Organização

| Caminho | O que é |
| --- | --- |
| [`port/`](port/) | O port: `main.cpp` (boot, thread do guest, `afro_defaults()`), `stubs.cpp` (hook de PRX e substituições, vazio por enquanto), `glyphs.cpp` (os avisos de botão), `memscan.cpp` (um scanner de memória, só desenvolvimento), `input.toml` (os controles padrão), `CMakeLists.txt`, `spu/` (gerado pelo `tools/lift_spu.sh`: o código SPU traduzido e o `spu_workloads.c`, nunca vão para o repositório) |
| [`launcher/`](launcher/) | O app de desktop (Tauri: Rust + TypeScript); [`launcher/README.md`](launcher/README.md) |
| [`tools/`](tools/) | `install.sh` (a instalação em um botão do launcher), `setup.sh`, `setup_toolkit.sh`, `export_toolkit_patch.sh`, `fetch_keys.py`, `frametimes.py`, `rebuild.sh`, `build.sh`, `run.sh`, `probe.sh`, `mount.sh`, `env.sh`, `decrypt_self.py`, `extract_jobs.py`, `lift_fmod_plugins.sh`, `lift_spu.sh`, `lift_jobs.sh`, `augment_functions.py` e `jumptables.txt` (as tabelas de salto cujos casos viram funções) |
| [`docs/`](docs/) | `game-manifest.md`: o disco, o executável, o motor, os imports e as imagens SPU; `screenshots/` |
| [`patches/`](patches/) | O patch do toolkit sobre o ps3recomp v0.19.0 (`ae92407b`) |
| [`ROADMAP.pt-BR.md`](ROADMAP.pt-BR.md) | Estado e próximos passos |
| [`CREDITS.pt-BR.md`](CREDITS.pt-BR.md) | Em quem este port se apoia |
| `afro_samurai_ps3_recomp_enhanced.md` | O plano original, com as ideias da Enhanced Edition |

`game/`, `analysis/`, `recompiled/`, `build/`, `cache/` e `rpcs3/` são
gerados a partir do seu disco e nunca vão para o repositório.

## Licença

Código deste repositório: MIT ([LICENSE](LICENSE)). O toolkit é MIT, dos seus autores. Afro
Samurai © Bandai Namco Entertainment, publicado pela Namco Bandai Games e
baseado na obra de Takashi Okazaki e da GONZO. Este projeto não tem
afiliação com nenhum deles.
