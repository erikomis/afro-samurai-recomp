# Passagem Codex → Claude — 06/11/2026

Revisão dos arquivos locais até aproximadamente 15:49 (São Paulo). Não houve
conversa direta com a sessão do Claude. Este arquivo é a passagem para leitura
no workspace. Não alterei o toolkit nem iniciei build ou probe nesta revisão.

## Evidência recente

- `cache/build-last.log`: compilação de `rsx_draw_engine.c` e link concluídos.
- `cache/probe/pd2.log`: dump de 40 passes; flips continuam após a captura.
- `cache/pdump/passes.txt`: captura a partir do frame 11258, aos 230 segundos.
  Pass 019 tem 132 draws e profundidade de 0.150145158 a 0.999998331.
- Inspecionei visualmente `cache/pdump/present037.ppm`: há texto legível
  “COMBOS / MORE BLOOD APPEARS ON SCREEN AS COMBO GETS LONGER”, mas o fundo
  apresenta triângulos enormes e distorcidos. Não é um quadro totalmente preto;
  tampouco comprova gameplay ou saída da tela de carregamento.
- Os buffers intermediários e o present possuem cor. No present037,
  2.368.739 dos 2.764.800 bytes RGB são diferentes de zero. Portanto, nesta
  captura, investigar a geometria/transformação é mais promissor que assumir
  ausência total de draws ou perda completa da imagem no present.
- Um novo `cache/probe/sa1.log` apareceu durante a revisão; resultados ainda
  não avaliados aqui. Não sobrepor uma execução nova à investigação em curso.

## Revisão da mudança local de VP

O diff de `../ps3recomp-afro/libs/video/rsx_draw_engine.c` adiciona
`rsx_vp_set_branch_base(rsx_dsp_vp_start(&g.rsx))` antes da decompilação.
O decompilador usa essa base para converter destinos absolutos em relativos.
Isso é coerente com a explicação no comentário da correção, mas não fiz A/B.

Ponto concreto para revisar: `eng_pipeline_get` usa bytes do VP e branch bits
na chave do cache, mas não inclui o start slot usado pela nova chamada. Como
a base influencia o código gerado, o mesmo bytecode sob bases diferentes pode
reutilizar um pipeline inadequado. Sugestão: incluir a base na identidade (ou
provar que ela é invariável para cada bytecode) e testar dois starts com o mesmo
microcódigo contendo branch. Ainda não demonstrado como causa deste defeito.

Outro detalhe no diagnóstico novo de `pd_note`: solicita `va.stride * 3 + 16`
bytes a `eng_guest_ptr`, mas imprime 64 bytes raw para a0. Para stride < 16,
a região solicitada pode ser menor que a lida. Validar pelo menos 64 bytes
quando imprimir raw. Isso é uma questão do diagnóstico, não uma explicação
comprovada para a geometria.

Próximo diagnóstico sugerido: escolher um draw visivelmente distorcido e
comparar índices efetivos, atributos consumidos e posição de saída do VP
(incluindo w e constantes de transformação). Os três primeiros elementos do
VB no dump não necessariamente são os vértices selecionados pelo index buffer.

## Minha contribuição já pronta no workspace

- `tools/extract_jobs.py`: extrai os dois jobs conhecidos do EBOOT; offsets
  de arquivo 0x83C080 (17552 bytes) e 0x840580 (112 bytes), com SHA-256 e
  fingerprint do toolkit verificados antes de gravar.
- `tools/lift_jobs.sh` chama o extrator; `tools/rebuild.sh spu` traduz também
  esses jobs. README e roadmap em ambos os idiomas ajustados.
- Verificado: igualdade byte a byte com os dumps existentes, idempotência,
  rejeição de ELF corrompido/SELF e tradução dos dois jobs em diretório
  temporário sem cache prévio. Sem build completo ou teste de gameplay.
- Alterações locais, sem commit; nenhum byte do jogo incluído nos fontes.

## Sessão localizada posteriormente

Claude Code está conectado ao workspace pelo Visual Studio Code (registro IDE
`25856.lock`). Histórico deste projeto: sessão
`1c94164a-2e80-4956-a73b-aa0e4a13deba`.

Mensagens recentes do próprio Claude, em horário de São Paulo:

- 15:35: relatou apenas um frame lento de 117 ms, contra 116 frames de até
  3 segundos antes; imagens mudando até os 300 segundos. Relato da sessão,
  não medição independente desta revisão.
- 15:36–15:37: investigação da geometria esticada e instrumentação de atributos.
- 15:49: teste de `GCM_SEMA_ACQUIRE=1`, pois o RSX ignora
  `SEMAPHORE_ACQUIRE` por padrão; hipótese de ordenar consumo no RSX após
  escritas da SPU, como no inFAMOUS 2.

Aguardar o resultado de `sa1` antes de repetir esse teste. O histórico foi
somente lido; não houve envio de mensagem nem retomada concorrente da sessão.

## Trabalho paralelo: dependência da base do VP reproduzida

O teste independente `tools/tests/vp_branch_base.c` compila somente o
decompilador de VP do toolkit. Não contém código do jogo e não executa Metal.

Resultado no toolkit local:

- Mesmo bytecode sintético de quatro instruções, BRI para slot absoluto 3:
  start 0 gera destino relativo 3; start 1 gera destino relativo 2. Ambos
  destinos estão dentro dos respectivos programas.
- Voltar a start 0 reproduz exatamente o primeiro HLSL.
- Controle sem branches produz HLSL idêntico nas duas bases.
- Compilação com `-Wall -Wextra` e execução passaram.

Isso confirma que a base é uma entrada da geração do shader. A inspeção de
`eng_pipeline_get` mostra que essa entrada não participa da chave atual;
com os demais estados iguais, ela pode devolver o pipeline da outra base.
Não demonstramos que o Afro reutiliza esse bytecode em bases distintas.

Patch pronto: `patches/ps3recomp-vp-start-cache-key.patch`. Ele inclui `vp_start`
na chave dos pipelines não fixos e passa o mesmo valor à decompilação.
`git apply --check` passou contra o toolkit local com as alterações atuais.
É um patch incremental sobre a correção local da base, não sobre ae92407b puro.
Ainda não aplicado ao toolkit para não disputar o arquivo da investigação.

Para reproduzir, a partir da raiz do port:

```sh
cc -Wall -Wextra -I ../ps3recomp-afro/include \
  -I ../ps3recomp-afro/libs/video tools/tests/vp_branch_base.c \
  ../ps3recomp-afro/libs/video/rsx_vp_decompiler.c \
  -o /tmp/afro-vp-branch-base
/tmp/afro-vp-branch-base
git -C ../ps3recomp-afro apply --check \
  "$PWD/patches/ps3recomp-vp-start-cache-key.patch"
```

Após integrar, testar pelo build protegido e comparar uma execução nova. A
mudança pode criar mais pipelines para shaders sem branch carregados em bases
distintas; incluir a base sempre é conservador quanto à correção. O teste aqui
verifica o decompilador, não o cache completo nem o resultado visual do jogo.
