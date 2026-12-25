# Handoff — Warriors Orochi PC port

## Migração para a versão europeia (SLES-54875) — 16/12/2026

Decisão do responsável: o port passa a mirar a ISO europeia (`Warriors Orochi (Europe)/Warriors Orochi (Europe).iso`),
rodando a **60 Hz por padrão, com opção de 50 Hz (PAL original)**. A USA continua como referência para traduzir endereços.

- **Feito:** `config/regions.json` + `tools/region.py` (região ativa; `OROCHI_REGION` sobrepõe; padrão `europe` desde o
  primeiro boot europeu). `tools/region_map.py build` prova o mapa de endereços USA→Europa (ELF, ovl_00, ovl_01) a partir
  dos discos originais e grava `local/eu-staging/address_map.json` (privado). `tools/region_map.py translate <end>` traduz.
  `tools/region_diff.py` lista as diferenças das funções alteradas (`local/eu-staging/changed_functions.txt`).
- **Resultado do mapa:** principal 5.734/5.922 funções iguais (fora relocações), 180 com corpo alterado; ovl_00 163/166;
  ovl_01 75/75. Módulos IOP idênticos. $gp 0x360170→0x361270; overlays 0x819000→0x81a800. 9 funções alteradas ainda sem
  início europeu provado (0x1e35d0, 0x1e35f0, 0x1e9480, 0x1e94a0, 0x2457c0, 0x245a20, 0x2b84d0, 0x2d64b0, 0x2d64c0).
- **PAL na Europa:** `sceGsResetGraph` com modo 3 nas três chamadas; alturas 224→256/448→512 e offsets de tela;
  ~230 contagens de quadros escaladas por 5/6 (1800→1500, 60→50, 30→25); floats 60.0/1/60 → 50.0/1/50; 33 blocos
  inseridos que convertem contagens lidas dos dados para 50 Hz (x·5/6 via 0x88888889, mínimo 1).
- **Plano 60 Hz:** variantes das funções afetadas geradas de uma cópia privada do ELF europeu com as instruções PAL
  trocadas pelos valores USA (e os blocos de conversão desviados); o runtime registra a variante conforme a opção
  50/60 Hz. O runtime já é NTSC (59,94 Hz); o modo 50 Hz exigirá VBlank PAL em `pcsx2_host.cpp`/patch 0042.
- **`config/europe/` gerado** por `tools/make_europe_profile.py` (precisa do mapa): 5.918 intervalos no principal, 166 no
  ovl_00, 78 no ovl_01; `analysis.json` completo (tabelas de construtores, indiretas e de saltos, chamadas diretas do
  overlay e 222 funções rastreadas conferidas byte a byte); overlays, `disc_layout.json` e `game_patches.json`.
  Zero itens sem prova; ajustes manuais documentados em `MANUAL_RANGES`/`MANUAL_NEW_RANGES`/`MANUAL_PATCHES` e listados
  em `config/europe/translation_report.json` (inclui a função nova da Europa 0x1e9190 e o fixedFieldOffset PAL 0x7808).
  Nenhuma lacuna com código fica descoberta além das que a USA também tem (stubs do SDK).
- **Mapa:** semelhança exige deslocamento de campo igual, salvo base vinda de LUI/$gp ou deslocamento ≥ 0x100
  (relocação de dados): isso separou setters como 0x245a20/0x245a30 (SH 590/592). Nomes repetidos no mapa USA
  (RFU091, RFU116_SetSyscall, thunks) são chaveados por nome@início.
- **Ferramentas por região** (`tools/region.py`) e **endereços de `src/` gerados**: `config/addresses.json` (nomes e
  valores USA) → `config/europe/addresses.json` (traduzido e conferido) → `generated/orochi_addresses.h`
  (`tools/generate_addresses.py`, chamado pelo configure-native). `src/` usa `OrochiAddr::...`; disco, Setup e
  impressões digitais do ELF/overlays também saem por região. Build USA + 15 regressões aprovadas depois disso.
- **Pendente de decisão no boot europeu:** `VMManager::GetDiscSerial()` (src/pcsx2_host.cpp) ainda responde SLUS-21662
  (afeta GameDB do PCSX2 e o cache de shaders pronto).
- **Primeiro boot europeu (16/12/2026):** região padrão agora é `europe` (`config/regions.json`; USA com
  `OROCHI_REGION=usa`, e o `generated/` USA anterior ficou em `local/generated-20261216-213327`). analyze + generate
  (6.314 funções, 12 linhas de patch) + build Release; regressões europeias `passed=true` (15 suítes, que executam o
  código original nos endereços europeus). `run_probe` 260 s com START/CROSS: logos Omega Force, vídeo de abertura,
  ovl_00 europeu conferido, acampamento de Shu e tutorial; nenhuma função ausente nem bloqueio. Capturas em
  `relatorios/imagens/europa-*.png`. Ainda PAL a 59,94 Hz do runtime (jogo ~20% rápido) e imagem estreita com faixas
  laterais (modo PAL de 512 linhas) — ambos devem ser resolvidos pela variante 60 Hz/NTSC.
- **60 Hz (opção `pal60`, ligada por padrão; `OROCHI_50HZ=1` desliga):** `tools/make_pal60.py` →
  `config/europe/pal60_patches.json` (381 patches de imediato: constantes, floats, fator 1,2→1,0, 35 blocos de
  conversão com a constante mágica 1/60→1/50 provados nos 65.535 valores, 7 divisões 50/75/3000/20→60/90/3600/24
  provadas por execução). `tools/apply_game_patches.py` reescrito: acha a instrução pelo comentário do recompilador
  (inclui delay slots), combina opções na mesma instrução por soma de deltas, guarda o original e é idempotente.
  Boot a 60 Hz: imagem NTSC de largura total, ~60 VSyncs/s, título/acampamento/tutorial; regressões ok
  (`--test-gs-thread` falhou uma vez por tempo e passou ao repetir).
- **Caixa no cabeçalho a 60 Hz: corrigida (17/12/2026).** `tools/bisect_pal60.py` (build de diagnóstico com
  `OROCHI_PATCH_MASK_BUILD=1`, subconjuntos por `OROCHI_PAL60_RANGES`, medição da região "STORY MODE" com
  `tools/png_stats.py`) achou em 17 testes o patch 0x2ae688: um número de recurso (16100 Europa / 16099 USA), não
  tempo; o LINKDATA europeu numera os arquivos de outro jeito. `make_pal60.py` agora mantém constantes inteiras que
  diferem até 5% (identificadores: 45) e o argumento 50/3 de 0x1ee518; os offsets XYOFFSET do GS continuam. 349
  patches. Boot: cabeçalho igual à USA (`relatorios/imagens/europa60-acampamento.png`), ~60 VSyncs/s, regressões ok.
- **Revisado (17/12):** `FUN_00162680` só troca a alocação de registradores (1.0 em `$f20`) e multiplica um limite
  por 1.1 quando o campo 0x148 vale 0x1C: mudança de jogabilidade da versão europeia, não de tempo; fica como está.
  Ovl_00: `FUN_00834e00` tem dois 50 → 60 (agora no pal60); as outras duas não têm constante de tempo.
- **pal60 em todos os módulos:** `make_pal60.py` agora percorre principal, ovl_00 e ovl_01 (patches por módulo e
  endereço; `apply_game_patches.py` aplica o ovl_01 só nos `zzz_ovl01_*`) e também as funções "iguais": nelas,
  floats em LUI com a escala exata 6/5 (50→60, 1/50→1/60, π/200→π/240…) passam a valer 60 Hz. 427 patches
  (eram 349). Fora da escala, revisados à mão (`Pal60.MANUAL`): 0x291194 (contador +1/quadro, limite 16 → 20) e
  0x2a22ec/0x2a22f4 (limite 22/15 → 25/18 do contador que agora anda 1/18 por quadro): 430 patches. Fica como
  na Europa só 0x1ed744 (detecção de passagem em 2.0 contra 1.0 na USA: não é proporção de tempo).
- **Código reescrito da EU revisado (17/12):** comparação instrução a instrução com a USA (script
  `sidebyside` sobre `generated/` das duas regiões) das 90 funções em `review`. Quase tudo que era tempo o gerador
  já cobria; faltavam: **limite de tempo da batalha** (minutos × 3000 → × 3600 em 0x1a2674 e 0x2b10e8; a 60 Hz uma
  batalha de 50 min acabava em 41min40s), o cronômetro que some aos 30000 quadros (36000 não cabe no `slti`:
  novo patch "wide", só no C), 250 → 300 quadros em 0x28e0f0 e as velocidades −2.0/2.0 → −1.6667/1.6667 exatas
  (LUI sem ORI, também "wide"). `FUN_00276630` (×600 contra ×620) não é tempo. 434 patches.
- **Serial no PCSX2:** o GS recebe o serial da região do build (SLES-54875 na europeia); o GameDB do PCSX2 não tem
  correções para nenhuma das duas, então muda só o nome de dumps/capturas e a pasta `textures/<serial>`.
- **Resolução interna automática (padrão):** `scale=auto` escolhe o menor multiplicador que cobre a altura do
  monitor (corrigido em 22/12: a imagem final tem 512x224, não 640x448): 1080p → 5x (2560x1120), 1440p → 6x,
  4K → 8x. Quem já tem um número fixo em `scale=` precisa
  escolher "Automática" no Setup.
- **USA conferida com os patches 0057–0074 (17/12):** `OROCHI_REGION=usa` analyze + generate + configure + build
  Release + regressões `passed=true`; depois a europeia foi regerada do zero e também passou. Trocar de região
  exige analyze + generate (o configure-native sozinho aplica os patches da região nova sobre o `generated/`
  antigo e falha no `apply_game_patches`).
- **Renderizador próprio em 4:3:** patch 0074 apresenta sempre em 4:3 (o PAL de 512 linhas saía 1,25:1, estreito).
- **PS2Recomp (17/12/2026):** base continua `eb8688b`; 16 correções do oficial (até `a25c97a`) entraram como patches
  0057-0072 (instruções MOVZ/MOVN, MMI, CVT.S.W, VU1 vf0/EFU/VCALLMSR, memórias do VU, DMA de pacotes, retornos de
  thread do EE/IOP, timer do IOP, MPG que dá a volta na micro memória, FLG=3). De fora: #359 (reformulação do IOP que
  colide com os patches de IOP/SPU2/áudio do port), #313 (já coberta por 0001/0049), #452, #446. Lista em
  `config/toolchain.json`. Europa: código regerado, build, regressões ok, boot ok. USA: não recompilada com eles.
- **Opção 50 Hz (17/12/2026):** Setup > Jogo > Frequência (`refresh=60/50` no ini; `OROCHI_50HZ=1` manda). Com 50 Hz
  na Europa: patch 0073 põe o VBlank do EE em 20 ms e as esperas de VBlank do IOP em 50 Hz; o PCSX2 recebe PAL/50 Hz
  e SMODE1 padrão com CMOD=3. Medido: 50 VSyncs/s; com o renderizador PCSX2 a imagem PAL ocupa a tela toda
  (`relatorios/imagens/europa50-selecao-historia.png`). O renderizador próprio mostrava a tela PAL estreita (corrigido pelo patch 0074).
  `run_probe.py --renderer pcsx2` agora captura a imagem do PCSX2 (o que o jogador vê).
- **Batalha europeia a 60 Hz (17/12/2026):** com controle ao vivo (`run_probe --live-inputs` + `control_probe`):
  menu → História → Shu → acampamento → NEXT → Ueda → dificuldade → narração (TRIANGLE encerra) → preparação
  com o mapa 3D → FIGHT → cena de abertura (START) → batalha com HUD, minimapa e controle respondendo
  (`relatorios/imagens/europa60-batalha-ueda.png`). Ritmo: ~51–58 VSyncs/s nos primeiros ~8 s, depois 60/s; nenhuma pausa
  ≥100 ms (renderizador próprio, capturas ligadas, interior do castelo, poucos inimigos). Menus com repetição
  automática: apertos de 8 quadros andam uma posição (20 quadros andam duas).
- **VU1 em thread própria:** já existe (patch 0028, VIF1 + microprogramas do VU1 numa thread, ligada por padrão; mais
  a tradução AOT do VU1). O "75% no VU1" de `config/vu1_programs.json` é de 24/10, antes disso.
- **Documentação para a Europa (17/12):** README, LEIA-ME do jogador, COMPILAR e LEIA-ME-PRIMEIRO pedem a ISO
  europeia (SLES-54875), explicam 60/50 Hz e como compilar a USA (`OROCHI_REGION=usa` + `make generate`).
  `region.iso()` aceita a ISO no caminho de `regions.json` ou com o mesmo nome ao lado de `port_pc`.
- **Despejo de falha (17/12):** `src/crash_dump.cpp` instala um filtro de exceção (e SIGABRT): numa falha grava
  em `data\` `crash-<data>.txt` (exceção, endereço, pilha x64 em módulo+deslocamento, pc/registradores do EE),
  `.dmp` (minidump; abre no Visual Studio com o PDB, `OROCHI_CRASH_DUMP=full` grava a memória toda) e `-ee.bin`
  (RAM do EE). `python tools/crash_symbols.py <crash.txt>` resolve a pilha com o `WarriorsOrochi.pdb` do build
  (função, arquivo:linha e endereço PS2 de `FUN_xxxxxxxx`). `OROCHI_CRASH_TEST=1` força uma falha para testar:
  resolveu em `main.cpp:144`. As paradas "missing function" do runtime não são falhas do Windows: seguem no log.
- **Save da outra versão (17/12):** USA e Europa gravam o mesmo save (mesmos arquivos e formato, sem serial
  dentro; as diferenças das funções do cartão 0x23c010… são só os blocos de conversão 50 Hz que o pal60 desvia),
  só em pastas com o serial (`BASLUS-21662` / `BESLES-54875`). Ao abrir pelo Setup, se o cartão tem o save da
  outra versão e não o seu, `orochiImportOtherRegionSave()` (auto_save.cpp) copia uma vez com o nome do build;
  o original fica. `OROCHI_IMPORT_SAVE=0` desliga. Não testado jogando.
- **Vídeos lentos corrigidos (18/12, patch 0075):** relato do responsável: abertura e cenas em vídeo lentas. Os
  vídeos europeus são 640x512/640x408 a 25 qps (os americanos 640x448/640x360 a 29,97). O ritmo em VSyncs estava
  certo (25 quadros a cada 60), mas durante o vídeo o VBlank caía para ~30/s (sem SPU2) ou ~40/s (com SPU2):
  com a fila de quadros decodificados cheia, `sceMpegDemuxPssRing` devolvia 0 na hora e a thread do vídeo
  (0x114070) girava no laço de demux, gastando tempo do PC sem avançar o tempo do EE. Agora, com a fila cheia,
  a thread dorme até o próximo VBlank (`OROCHI_MPEG_BACKPRESSURE_WAIT=0` volta ao antigo). Medido: 25 quadros a
  cada 1000 ms e 60 VSyncs/s. Diagnóstico com amostras de pilha do cdb (WinDbg) durante a abertura.
  Observação: `run_probe` roda sem SPU2; o jogo do Setup liga `OROCHI_SPU2=1`, e sem ele as RPCs de som
  (SID 0x4b534e48, função 181) rodam em linha e gastam o limite de 2M instruções esperando `PollSema(4)`.
  Ainda abertos do mesmo teste: tremedeira nos diálogos do combate, texturas esticadas em ataques,
  estalos no áudio, queda de velocidade com muitos inimigos.
- **Lentidão em batalha (18/12, em andamento):** sem como reproduzir aqui (jogar fica com o responsável), o port
  agora registra no `port.log` cada segundo abaixo de 57 VBlanks (`[Orochi:speed] vsyncs=.. vsync=.. at=..`,
  relógio igual ao `perf_counter`) e `tools/profile_play.py` (atalho `Medir desempenho (perfil).cmd`) abre o
  jogo e lê o RIP de cada thread ~200x/s (SuspendThread/GetThreadContext, sem pausas perceptíveis); ao fechar,
  grava `relatorios/perfil-<data>.txt` com CPU por thread e funções mais frequentes, geral e só nos segundos
  lentos (nomes pelo PDB do build). Achados no teste de carga (vídeo com a espera do 0075 desligada):
  `PS2Memory::advanceEeTimers` gastava 10,8% da thread do EE (divisões de 64 bits a cada desvio): patch 0076
  acumula os ciclos e só atualiza os temporizadores antes do próximo evento, a cada 2048 ciclos ou num acesso
  aos registradores (32,9 → 35,2 VBlanks/s no teste). Patch 0077 guarda o ponteiro da thread atual
  (`EeScheduler::currentThread`, 3,3%). Próximo maior custo: interpretador do IOP (~14% sem SPU2).
- **Perfil de batalha do responsável (22/12, 833 s):** só 6 segundos abaixo de 57 VBlanks: 4 nos vídeos/boot e 2 na
  batalha, estes com a thread do VU1 a 98-99% (média geral: VU1 63%, EE 50%; os 63% da thread GIF são quase
  todos a espera ativa de 50 us). VBlank não mostra quadro perdido pelo jogo (VIF1/VU1 assíncronos), então
  `[Orochi:speed]` agora traz `frames=` (chamadas de `sceGsPutDispEnv` por segundo) e também registra os segundos
  com menos de 57 quadros; vídeos aparecem com 25-26, o normal deles. Trocado `fegetround/fesetround` por MXCSR
  nas traduções do VU1 (~2,5% da thread); patch 0078: `publishSnapshot` do EE só com diagnóstico ligado. O atalho
  de medição grava entradas dos programas 0, 1, 5 e 12 do VU1 em `Warriors Orochi/data/vu1_samples` para o
  `orochi_vu1_bench` (gravação ainda não exercitada: a abertura não usa esses programas). Próximo: com as
  amostras, otimizar o programa 0 (30% da thread do VU1), `fmac<3,14>` e `commitReadyPipelines`.
- **VU1 mais rápido (22/12):** segunda medição (902 s): nas partes cheias o jogo cai para 44-56 quadros/s, sempre com
  a thread do VU1 a 93-100% e folga no resto. Com amostras reais da batalha em `local/vu1_samples` (100 por programa)
  e o `orochi_vu1_bench` (0 diferenças para o interpretador): traduções compiladas com `/arch:AVX2`, FMAC com flags
  na forma curta, `_mm_blend_ps` na escrita parcial e memória do VU como constante. Programa 0: ~4240 → ~3000 ns;
  soma dos programas 0/1/5/12: ~11100 → ~9450 ns. Patch 0079: `unpackContiguous` do VIF1 (~7% da thread) escolhe o
  formato uma vez (até 7x nos de 32 bits; igual ao antigo em 40 mil casos aleatórios). Falta medir em batalha.
  A gravação de amostras agora para em 200 por programa (a anterior, de 2000, deu 1,7 GB e travou o jogo; uma pausa
  de 46 s com o EE preso em `NtWriteFile` do port.log veio provavelmente daí) e saiu do atalho de medição.
  Se faltar: `resetScheduler`/`commitReadyPipelines` por programa e dispensar a normalização de operandos já normais.
- **Estalos no áudio (22/12, patches 0080 e 0081):** o som do SPU2 saía limpo (WAV da abertura), mas a fila até a
  placa não tinha reserva: ~230 esvaziamentos em 45 s de abertura/menus, mais com o jogo lento. `ps2_spu2_queue.h`
  guarda 30-100 ms, repete ou pula 5-20 ms no ponto em que a onda mais combina (WSOLA, sem mudar o tom) e
  abaixa/volta o volume se secar. Simulação com o som do jogo a 45 quadros/s: 1299 → 1 estalo; na abertura real:
  4 esvaziamentos, todos em carregamentos. `OROCHI_SPU2_WAV` agora registra também `queueDry/repeated/skipped`.
  0081: endereço de laço escrito pelo driver depois do key-on prevalece sobre as marcas do ADPCM (como o PCSX2) e
  o port.log avisa uma vez (`[Orochi:spu2] not emulated`) se o jogo usar ruído, modulação ou sweep de volume.
  Não conferido em batalha. Se restar ruído em sons específicos: reverb, interpolação gaussiana e o aviso acima.
- **Tremedeira nos diálogos (22/12):** o jogo desenha campos alternados meia linha fora de lugar; o Bob TFF do PCSX2
  desfazia isso contando VBlanks, o que só vale com um quadro novo por VBlank: quadro repetido ou atrasado saía no
  sentido errado, e os trechos de altura fixa (0x7900 em 0x1fe720, 0x228f54, 0x234498, 0x234804...) tremiam sempre.
  O campo vem de um só lugar: o tratador de VBlank 0x101550 lê CSR.FIELD para `-0x7C00($gp)` e a troca de buffer
  0x1016b0 usa o oposto. `fixedFieldOffset` agora são dois patches (0x101568 ANDI e 0x101764 XORI → 0) no lugar dos
  cinco XYOFFSET, ligado também com o PCSX2, que passa a `deinterlace=1` (sem compensação); fica desligado só com
  "Automático (mistura os campos)". Medido no menu: diferença entre quadros 0 (era ±0,5 linha). Batalha: não
  conferida. USA: mesmos endereços e palavras, build não refeito.
- **Texturas esticadas em ataques: aberto.** Log de batalha sem aviso gráfico. O atalho de medição liga
  `OROCHI_GIF_HISTORY=180`: F9 grava os últimos 3 s de pacotes GIF em `logs/defeito-<hora>.ogif` (+ `.vram` e
  screenshot) para `tools/gif_capture.py` e `pcsx2_gs_replay` acharem o primitivo e de onde ele vem.
- **VU1, trabalho em volta dos programas (22/12, patch 0082):** com os pipelines vazios (todo `m_nextCommit` em
  "nunca"), `resetScheduler` e as varreduras de início e fim são dispensadas; o pacote do XGKICK é copiado de uma
  vez dentro do GIFtag; as últimas 8 imagens de microcódigo são reconhecidas por comparação em vez de refazer o
  hash de 16 KB. Benchmark com amostras da batalha: soma ~9450 → ~9050 ns (era ~11100 em 22/12 de manhã), 0
  diferenças, também no modo novo `chained` (programa iniciado logo após outro). Reset e hash ficam fora do
  benchmark (~5% da thread no perfil). Falta medir em batalha.
- **Dados do executável europeu conferidos (22/12):** alinhados com a USA de 0x2e8000 ao fim, não há tabela nem
  constante em proporção 5/6 fora do pal60; diferem só serial, números de arquivo e endereços. As texturas
  esticadas não vêm daí; dependem da captura com F9.
- **SPU2 mais fiel (22/12, patch 0083):** cada core aplica o MVOL e o core 0 entra no core 1 pelo AVOL (o driver põe
  tudo no máximo no início e não mexe até o menu; o comentário antigo, de MVOL sempre 0, era de antes das RPCs em
  thread); interpolação gaussiana do hardware (tabela do PCSX2) no lugar da cúbica: -6 dB acima de 16 kHz, -3 dB em
  10-16 kHz, resto igual. `OROCHI_SPU2_TRACE` mostra toda mudança de MVOL.
- **Vídeos a 50 Hz (22/12, patch 0084):** o intervalo entre quadros e os PTS supunham 59,94 Hz; com `OROCHI_50HZ` os
  vídeos de 25 qps sairiam a ~21. Medido na abertura: 25 quadros/s com 50 VBlanks.
- **Vídeo travava com o disco lento (22/12, patch 0085):** pacote de áudio do vídeo recusado pelo jogo por mais de
  1,5 s era descartado, com o prazo no relógio do PC; uma leitura lenta (disco frio, ISO recém-gravada) para o jogo
  junto, o prazo vencia em poucos quadros e um pacote perdido deixa o jogo esperando para sempre no fim do vídeo
  (tela preta, VBlank a 60, 0 quadros). O prazo agora é de 90 VBlanks. Reproduzido com pausas de 1,7 s no segundo
  vídeo: trava antes, segue depois. O mesmo patch faz a espera do 0075 devolver 0 ao jogo após um VBlank em vez de
  insistir dentro do stub (o laço dele acorda quem mostra os quadros). Ritmo dos vídeos igual: 25 quadros/s.
- **ISO europeia PT-BR (22/12):** aceita pelo port: só muda texto dentro da janela permitida do executável; os
  LINKDATA deslocados são achados pelo diretório do disco. Vistos em português: base, equipe e tutorial. `run_probe.py --iso <imagem>` testa outra imagem.
- **Texturas esticadas, o que já foi descartado (22/12):** tabelas em 50 Hz; instruções sem tradução (nenhuma em
  `generated/`); COP2 do jogo: `vopmula/vopmsub`, `vmr32`, `vsqrt/vdiv` + leitura de Q por `cfc2 $vi22` (125 usos),
  `vftoi/vitof`; consulta de MAC/clip por `cfc2` não existe no jogo (o defeito de Kessen II e DW3 no PCSX2 não se
  aplica); o GameDB não tem ajuste para Orochi nem de clamp para a série. Falta a captura do quadro: com o atalho de
  medição, L3+R3 no controle faz o mesmo que o F9 (bipe confirma). O F9 foi testado; o L3+R3, não.
- **Detector de textura esticada (22/12):** com o atalho de medição, `src/spike_detector.h` olha cada grupo de
  triângulos texturizados seguidos: borda acima de 700 px e 25x a mediana dos vizinhos (até 1/4 do grupo) vira
  `[Orochi:spike]` no port.log e uma captura automática de 30 VBlanks (`logs/defeito-auto-<hora>.ogif`, no máximo 6
  por jogo, 8 s entre elas) com a imagem. `tools/find_spikes.py <captura>` aplica a mesma regra e mostra textura,
  pacote GIF (laços e registradores, que separam programa do VU1 de código do EE) e vértices vizinhos.
  `OROCHI_SPIKE_TEST=<vblank>` força uma captura. Testado com faixas fabricadas e na abertura (0 alarmes); menus e
  batalha não. Limites escolhidos sem ter visto o defeito: se não acusar, usar a captura manual (F9 ou L3+R3).
- **Detector refeito (22/12, depois do teste do responsável):** as 6 capturas automáticas e os 341 avisos daquela
  partida eram alarmes falsos: chão, folhas e árvores encostados na câmera (textura 0x1760, 0x1620, 0x22d3...; no
  mundo só 2x a mediana) e poeira quase invisível (0x3120; tirá-la muda no máximo 10 em 255). Agora a borda também é
  medida no mundo (pixels x 1/Q; 6x a mediana, 25x para partículas), poeira aditiva com menos de 32/255 de luz não
  conta e um vértice atrás da câmera (Q <= 0) acusa sempre. C++ e `find_spikes.py` dão o mesmo resultado: 0 alarmes nas
  6 capturas, 12 de 12 defeitos fabricados acusados. **O defeito real ainda não foi capturado.**
- **Menus borrados e botões duplicados (22/12), resolvido:** a cópia final para a tela (`FUN_00101c30`) monta um pacote
  para a batalha (uma cópia, alvo de 224 linhas) e outro para os menus (alvo de 448 linhas), que copia duas vezes com
  meia linha de diferença a 50% (filtro contra tremulação de TV). A opção `sharpFrameCopy` de `game_patches.json`
  anula a segunda (alfa 0, descartada pelo teste de alfa) e troca o CLAMP de cada tira de 64 pixels, que repetia a
  última coluna com upscale e deixava um degrau por emenda. `OROCHI_TV_FILTER=1` volta ao original. O ajuste de borda
  do PCSX2 (`patches/pcsx2/0002`) deixou de valer para texturas que o próprio GS desenhou: na batalha ele deslocava
  cada tira em 1 pixel. Medido com `pcsx2_gs_replay` nas capturas do responsável e visto no jogo (Team Info).
- **Texturas esticadas: causa achada e corrigida (23/12, patch 0086).** O runtime guardava as fichas dos servidores RPC
  (`t_SifRpcServerData`) em 0x01F10000, no topo da RAM, que é do jogo: ele carrega modelos ali. A ficha do driver de som
  virava vértices, `server->buf` virava um float (0x3d6bfed6 → 0x16bfed6) e cada `SifCallRpc` copiava 1088 bytes de
  comandos de som para lá: em Ueda, em cima do modelo do Zhao Yun (membro 137 do LINKDATA.BNS). No sentido contrário, o
  port também escrevia nas fichas e sujava o modelo carregado ali. Depende da fase, por isso ia e vinha. As quatro reservas
  (pacotes, servidores, TLS, bootmode) foram para 0xD0000-0x100000, abaixo da imagem; o heap do runtime termina em 0xD0000.
  Teste: `--test-sif`, "RPC calls leave the game's memory alone". Confirmado pelo usuário jogando em 23/12;
  na gravação das 10h23 o modelo do Zhao Yun está inteiro em 30 de 30 quadros, na mesma fase.
- **Vigia de memória (`src/memory_watch.cpp`, `OROCHI_WATCH`):** breakpoints de dados do processador; cada escritor novo sai
  no log com a pilha (`tools/crash_symbols.py <log>` dá função e linha). `find:<hex>+<desl>` acha o modelo em qualquer
  endereço. Limite: com um endereço armado, a janela para de responder (sem controles, sem botões do `run_probe`); o jogo
  segue e registra. Ao gravar um defeito, a memória do jogo também é salva (`logs/defeito-memoria-<hora>.bin`).
- **Medição de 23/12, 10h23 (5x, 16:9, Ueda, PC livre):** nenhum segundo de batalha abaixo de 57 em ~50 s; os 11 segundos
  lentos são vídeos e a entrada na fase. GameThread 34%, GIF 33%, VU1 31%, GS 26% do tempo.
- **Memória do jogo conferida contra o emulador (23/12):** 231 arquivos do disco presentes na RAM do port em Ueda; os
  modelos, texturas e animações mudam nos mesmos pontos que no PCSX2 (o próprio jogo ajusta ponteiros). A mesma conta na
  memória de 22/12 23h58 acusa o buraco de 1092 bytes no Zhao Yun e 5 trechos de 44 bytes em outro modelo (membro 136).
- **Thread GIF sem vértices repetidos (23/12, patch 0087):** com o PCSX2 desenhando, o frontend do runtime só acompanha
  registradores e transferências (`GSRasterBackend::DrawsPrimitives`). `orochi_gif_bench` (tools/gif_bench_main.cpp) passa
  gravações reais pelos dois modos: estado e chamadas iguais em 450 VBlanks; batalha 2,01 → 0,36 ms por VBlank. A ponte
  (`OrochiPcsx2Gs::Packet`) junta os pacotes que a thread do GS ainda não pegou, em blocos de até 128 KB.
- **Acesso à memória mais curto (23/12, patch 0088):** a memória rápida (scratchpad, contas de matriz) ia pelo caminho geral,
  e cada gravação de 32 bits nela pegava uma tranca só para saber se algum DMA terminou: 19,2 → 2,8 ns. A RAM comum passa
  por um teste de faixa em vez de seis. `--test-memory` compara com o caminho geral em todos os endereços e tamanhos.
- **IOP: bibliotecas por número (23/12, patch 0089):** cada chamada de sistema do processador de som comparava o nome com
  até 19 textos. Som do driver nos menus idêntico amostra por amostra ao da versão anterior (4,5 s, `OROCHI_SPU2_WAV`).
  GameThread no menu: 127 → 99 ms por segundo (uma medição; IOP e SPU2 ainda são metade disso). Falta medir em batalha: o
  relatório do atalho agora soma cada thread por tipo ("por tipo:").
- **IOP em rajadas (23/12, patch 0090):** o processador de som roda várias instruções seguidas até a próxima interrupção,
  evento ou acesso a registrador, em vez de voltar ao laço geral a cada uma. `--test-iop-memory` compara 1,66 milhão de
  instruções sorteadas, uma a uma e em rajada: iguais; 8,2 → 4,7 ns cada. Batalha em Ueda jogada pelo Claude (Modo Livre,
  cópia do save): GameThread 264 → 187 ms por segundo, sem segundos lentos (cenas parecidas, não idênticas).
  `OROCHI_GIF_SPIN_US` muda quanto a thread GIF espera acordada (padrão 50).
- **Som sem estouro nem pulos (23/12, patch 0091):** gravação de 184 s com batalha: 137 trechos cortados no volume máximo
  (os golpes somam mais que 16 bits; o console também satura aqui) e um pulo de 5-20 ms a cada ~5 s, porque o jogo produz
  0,1-0,2% mais som do que a placa toca. Agora um limitador (`iop_spu2_limiter.h`, 2 ms de antecipação, solta em 80 ms)
  abaixa o volume por instantes em vez de cortar, sem mudar uma amostra do som normal, e a fila toca até 0,5% mais rápido ou
  devagar seguindo o próprio nível. Pular/repetir ficou só para o jogo realmente lento. `OROCHI_SPU2_LIMITER=0` volta ao corte.
  Batalha em Ueda jogada pelo Claude, 236 s gravados: nenhum corte e 2 pulos (antes: 137 e 28 em 184 s).
- **Mistura do som em blocos (23/12, patch 0093):** cada voz passa pelo bloco inteiro de uma vez; 10,2 → 5,6 ms por segundo de
  som, saída idêntica em 6,5 milhões de amostras sorteadas. `--test-audio` guarda a soma da versão antiga e testa limitador
  e fila.
- **Funções do jogo sem otimização (23/12, patch 0092 + `/d2OptimizeHugeFunctions`):** o MSVC compila calado, em nível de
  debug, funções acima de um tamanho: eram 16, entre elas a mais usada (0x15c020) e 0x1674b0, 0x1bacd0, 0x1af800, 0x1b5720,
  com até 1 MB de pilha cada, numa thread de 1 MB. A opção já era usada nas traduções do VU1, mas não no código do jogo.
  As macros READ/WRITE viraram uma comparação, um `mov` e uma chamada para o caso raro (antes: lambda, máscara, teste de
  borda e uma chamada a `ps2TraceGuestWrite`, vazia, em cada gravação), e os vetores vão em registradores (`__vectorcall`).
  0x15c020: 2872 → 273 KB de código, 585 KB → 72 bytes de pilha. Executável: 65 → 37 MB. A pilha das threads passou a 64 MB de reserva por segurança.
  `register_functions.cpp` fica fora (54 mil linhas que rodam uma vez e prendiam o otimizador por mais de 10 minutos). Build
  completo: ~20 min; a função 0x1674b0 sozinha leva ~14 min e 4,6 GB de RAM.
  `tools/stack_frames.py` lista a pilha por função e as regressões falham se uma função do jogo passar de 64 KB.
  Mesma cena de Hasedō (capítulo 2 de Shu, imagens iguais), PC livre, 30 s: GameThread 215 → 176 ms por segundo. No meio da
  tropa, 25 s: GameThread 252, VU1 380, GIF 374, GS 357, nenhum segundo lento; 90 s de luta sem defeito de imagem. O maior
  peso agora é o interpretador do IOP (49-64 ms por segundo, 2,6 milhões de instruções).
  Só embutir os atalhos, sem a opção, piorava: a batalha caiu por estouro de pilha em 0x161420 → 0x1674b0.
- **Medir tremedeira:** `pcsx2_gs_replay` com `OROCHI_REPLAY_SEQUENCE=<prefixo>` salva todos os quadros de uma gravação e
  `tools/measure_shaking.py <pasta> [região em %]` dá o deslocamento entre quadros (0,5 = meia linha, o defeito antigo).
  Nas 5 gravações de batalha com caixa de texto (22/12) o texto fica parado: 0,001 a 0,055 ponto em 640 linhas, nenhuma ida
  e volta. A tremedeira relatada em 22/12 não aparece mais nos dados; falta o usuário confirmar jogando.
- **Fases testadas pelo Claude (23/12):** as três liberadas no save (Ueda, Hasedō nos dois modos e a do pântano à noite),
  90-110 s de luta cada: imagem normal, nenhum corte no som, memória estável (0,95-1,07 GB). As pausas de 100-500 ms vistas
  nos testes eram efeitos (shaders) compilados na primeira vez, porque a pasta de teste começou com o cache vazio; o cache do
  jogador tem 41 MB prontos e o registro dele mostra uma pausa só. Testes agora partem de uma cópia desse cache.
- **Fluidez na tela (23/12, patch 0094, `display_pacer.h`, `screen_rate.h`):** o jogo entregava 60 quadros por segundo sem
  saber quando o monitor atualiza. Se a tela tem a taxa do jogo (ou múltiplo), o período do VBlank ganha até 0,36% para o
  quadro chegar sempre a 30% do intervalo, e a apresentação passa a Mailbox; nas outras segue imediata (FreeSync possível).
  `OROCHI_PACING=0` desliga; `OROCHI_PACING_LOG=1` imprime a cada 300 quadros quantos duraram mais ou menos que os outros.
  As atualizações vêm de `IDXGIOutput::WaitForVBlank` no monitor onde a janela está: as estatísticas da swap chain descrevem
  sempre o monitor principal. Medido no de 60,002 Hz: ponto 0,30 ± 0,03 estável; antes andava 0,018 a cada 5 s, cruzando a
  zona de tremor por ~16 s a cada 4,6 min. `--test-pacing` simula monitores de 50 a 144 Hz e o relógio com atrasos.
  Batalha de Hasedō com a tropa, 60 Hz: todos os quadros com a mesma duração, nenhum segundo lento. Opção do monitor
  conferida no Acer KG240Y E3 (100 Hz): 60 Hz ao entrar na tela cheia (0 de 300 quadros desiguais; antes 100 de 300), 100 Hz
  de volta com F10, ao fechar e até quando o processo é derrubado; a taxa guardada pelo Windows não muda.
  O monitor principal do usuário está a **100 Hz**: 1 em cada 3 quadros dura 10 ms e os outros 20, sempre. Opção nova no
  Setup, aba Jogo, *Monitor na tela cheia* = *Acompanhar o jogo* (`screen_rate=match`, desligada por padrão): 60 Hz só
  enquanto a tela cheia estiver aberta (modo temporário do Windows, `CDS_FULLSCREEN`).
- **Teste longo (23/12, build `f5fed08`):** 15 min de batalha em Hasedō jogados por um piloto automático: memória entre 951 e
  961 MB, sem segundo lento na batalha, nenhum corte nos 10 min de som gravados, nenhuma falha. Modo 50 Hz em tela de 100 Hz:
  em passo, todos os quadros iguais. Fechar pela janela: 0,2 s, código 0.
- **Mais soldados na tela, de verdade (23/12, `soldier_bodies.h`, `draw_distance.cpp`):** a opção *Soldados desenhados* só subia o
  limite por distância, e quase ninguém a mais aparecia: o jogo tem uma tabela fixa de 45 corpos (EU 0x506F20, 0x230 bytes
  cada) e numa tropa cheia ela já esgota com o limite original (46 com o jogador, nos dois casos). Agora, com a opção acima de
  51, cada fase ganha corpos a mais, num bloco pedido à memória do próprio jogo depois que a fase carregou (27.712 bytes por
  corpo; ficam 384 KB de reserva). Cada um é cópia do último corpo da tabela, ainda sem uso, com os ponteiros refeitos: 6 na
  estrutura e 158 na lista de juntas (+0x1F8); comparando dois corpos novos na memória, só isso e o número mudam.
  Entrega (0x1e0d00): primeiro a tabela, depois os novos, só para personagens da batalha (atores de cena, 0x2035d0, ficam com
  a tabela). Fim de fase (0x1e1fd0): o bloco é devolvido e nenhum personagem
  aponta mais para ele; memória livre depois de sair, igual à de antes (20.980 KB, 105 blocos). A batalha não pede nem
  devolve memória depois de carregada. Livre por fase: Hasedō 1.704 KB (48 corpos), Jing 2.762 (87), Kuzegawa 2.150 (65).
  Visto: 93-100 corpos em Jing. `[Orochi:draw]` no log diz quantos entraram; regressão `--test-crowd`.
- **Golpes que não pegavam (patch de jogo `wideHitMarks`):** cada golpe marca quem já acertou num campo de 64 bits, mas o jogo
  desloca o bit em 32 (SLLV), então dois soldados com números a 32 de distância dividem a marca e um deles não leva o golpe.
  Já acontece no original (números até 60); com mais corpos pioraria. SLLV vira DSLLV em 4 lugares, só com a opção acima de
  51. `apply_game_patches.py` aprendeu essa troca.
- **Todos os programas do VU1 traduzidos (23/12):** com 60-90 corpos em Jing a thread do VU1 batia em 100% (45-56 quadros/s) e
  quase metade era o interpretador: o programa da chuva nunca tinha sido visto. Agora `generate_vu1.py` lê do executável todos
  os programas (33 cadeias de envios MPG do VIF; 117 pontos de entrada, 103 funções) e não só os capturados em
  `config/vu1_programs.json`. A tradução é reconhecida pelo código que ela usa: o jogo carrega um programa por cima do outro, e
  o mesmo programa com sobras diferentes em volta caía no interpretador. Entradas iguais são escritas uma vez (9,1 → 6,1 MB
  antes dos novos). Se algo ainda faltar, o log avisa: `not translated, runs on the interpreter (slow)`.
  Novos no gerador: OPMULA/OPMSUB, retorno (JR) que pula chamadas ou usa cópia do endereço, entrada que é só um desvio, e uma
  cópia só de cada sub-rotina (o JR escolhe a volta entre as chamadas alcançadas): antes era uma por chamada, e um dos programas
  novos dava 63 mil linhas e 7 GB de RAM no link; agora 17 mil, e o programa 12 ficou ~10% mais rápido.
- **Programa dos soldados ~18% mais rápido:** o resultado do DIV é entregue pelo próprio código (sem `queueQ` e
  `commitReadyPipelines`, que ainda obrigavam a calcular marcas mortas), operandos que já saíram de outra conta não são
  normalizados de novo (`skip_normalized`, prova por fluxo de dados) e "vezes 1" não multiplica. Amostras de batalha: programa 0
  2845 → 2335 ns. Thread do VU1 com 47-59 corpos em Jing: 948 → 550-600 ms por segundo; 60-74 corpos: 987 → 609, nenhum segundo lento.
- **Conferência sem o jogo:** `orochi_vu1_bench --random <n> local/vu1 build-tools/vu1/generated/images` roda toda tradução com
  registradores e memória sorteados e compara tudo com o interpretador, inclusive o pacote enviado: 105.300 comparações, 0
  diferenças. Entra nas regressões se o alvo `orochi_vu1_bench` estiver compilado e em dia. `OROCHI_VU1_ONLY=0,1,5` gera só
  essas funções, para medir uma ideia em segundos.
- **Pasta do jogador arrumada (25/12):** no topo de `Warriors Orochi/` ficam só os dois programas, o LEIA-ME, `data` e `programa`.
  `programa` é um assembly privado do Windows: os dois programas declaram a dependência (`src/setup_win32.cpp`) e
  `tools/program_libraries.py` junta lá as bibliotecas que eles importam de fato e escreve `programa.manifest`. Sem essa pasta ao
  lado o programa não abre, nem na pasta de compilação: `run_regressions.py` e `make_helper.py` a montam. De 31 bibliotecas
  ficaram 18; faltava a `msvcp140_2.dll`, sem a qual um PC sem o Visual C++ não abriria o jogo. `orochi-settings.ini` foi para
  `data`, e o antigo é movido na primeira abertura. `make_helper.py player-zip` gera `WarriorsOrochi-Port-Windows.zip`;
  testado extraído em outra pasta, até a batalha. O `reinstall` só reclama de programas abertos a partir desta pasta.
- **VU1/VU0 sem capturas (25/12):** num clone sem `local/vu1`, o programa do VU0 (`2668d7d5b2dd6f5d`) e a entrada 0x60 de três
  programas do VU1 rodavam no interpretador (lento, avisado no port.log). O VU0 está inteiro no executável; o 0x60 é o código logo
  depois da tabela de saltos. `generate_vu1.py` tira os dois de lá: 105 funções com ou sem as capturas, e todas as 119 entradas
  desta pasta têm equivalente na limpa.
- **Programa pronto publicado (25/12), decisão do Seugildinho** ("publicar pronto"), sabendo que ele contém o código do jogo
  traduzido. A Release leva o zip do `player-zip`; README e NOTICES dizem o que ele contém. O formulário aceita do Claude só
  arquivos até 10 MB: o zip é ele quem arrasta.
- **Compilação do zero conferida (25/12):** num clone limpo, seguindo o README, o `make generate` usava o recompilador sem os patches
  do port (só o `configure-native` os aplicava), e 334 arquivos saíam errados, entre eles o som 3D e as divisões do VU0.
  `workflow.py` agora aplica os patches em toda configuração; o código gerado do zero ficou igual ao desta pasta.
- **Falas mudas na batalha (24/12, patch 0098):** cerca de 1 em 15 falas saía sem som, ao acaso (a mesma fala 3467 falhou numa
  partida e tocou na outra). O driver da Koei liga a voz 0.20 (`0xf704` do IRX, comando 1 do servidor "KSNJ"), espera 200 µs com
  `GetSystemTimeLow` (thbase 43) e só então solta o semáforo; a tarefa que procura falas terminadas (`0xe5c8`) lê o ENVX e manda
  KOFF se for 0. O port não tinha a função 43 e deixava em $v0 o que sobrasse, então a espera acabava na hora. Medido pedindo falas
  sem parar em Hasedō: 7 mudas em 118 antes, 0 em 190 depois. Função de sistema que faltar agora devolve 0 e sai uma vez no
  port.log (`[IOP] not implemented`). Teste em `--test-iop-memory`.
  Como a fala funciona: `0x23a960` mostra (tipo 1 = voz `@n`, arquivo n-1), `0x241430` lê o arquivo direto na RAM do IOP,
  `0x241500` toca; objeto da mensagem em `0x4B4CD0` (texto +8, voz +0x110, tipo +0x14c), estado em `0x4B5150`.
- **Sons do cenário altos demais (23/12, patch 0097):** o jogador ouviu a cachoeira e as pedras de Hasedō muito altas. O EE codifica
  `sqrt.s fd, ft`, e o recompilador lia `fs` (sempre f0): 9 das 50 raízes do executável saíam erradas. Em `FUN_00120dd0` (som 3D:
  ganho E/D e distância) a distância dava menos de 1, então toda fonte tocava em volume cheio de qualquer ponto do mapa, combates
  distantes também, e o direito era a raiz do esquerdo. Fonte a 2.264 de distância: ganho 0,419 = fórmula do jogo. Mesmo ponto de
  Hasedō: 18 → 6 vozes; mesmo passeio: -6 dB, segundos no limitador 50 → 9 de 60. As outras cinco são quatérnios de restrição de
  ossos (`0x2d7de0`, `0x2d8060`, `0x2d8320`, `0x2db380`) e o passo máximo de um rastro (`0x2d2420`): efeito visual não medido.
  Só os 6 arquivos afetados de `generated/` foram trocados (gerando à parte e comparando). `tools/check_sqrt.py` entra nas
  regressões. Os volumes medidos em 22-23/12 (limitador, 137 trechos cortados) são de antes desta correção.
  Fontes de som: 0x70 bytes, posição, +0x20 perto, +0x24 longe, +0x28 queda, +0x34/+0x38 ganhos, +0x40/+0x44 alcance.
- **Arrumação da pasta (23/12):** `docs/PASTAS.md` diz o que é cada pasta; as notas de outubro foram para `docs/historico`. O F12
  salva em `data/capturas` (antes, solto em `data`). A configuração, o `port.log`, o cache de shaders e as capturas de quem joga
  saíram do repositório (`.gitignore`); quem clona começa com a configuração padrão. `generate_supplemental.py` só cria a cópia do ELF enquanto gera uma função: guardadas, as ~220 cópias
  somavam 535 MB por região e eram regravadas a cada configuração. `image-decode-input.bin` só sai com `OROCHI_DIAG_DUMPS`.
- **Capturas e gravações de teste** são apagadas depois de lidas (pedido do usuário em 23/12). As
  `logs/defeito-*` de 22 e 23/12 citadas acima também foram apagadas, com o OK dele: para repetir aquelas medições é preciso
  gravar de novo (F9 no atalho de medição).
- **Espera da thread GIF (23/12, patch 0095):** de 50 para 5 µs (`OROCHI_GIF_SPIN_US`): 138 → 110 ms por segundo na mesma cena,
  sem mudar as outras threads. Testado e descartado: IOP em lotes de 4096 ciclos do EE em vez de 1024 (`OROCHI_IOP_BATCH`),
  sem ganho mensurável (interpretador do IOP 49 contra 41 ms). O que resta do IOP só cai com menos instruções interpretadas:
  o custo está no desvio de cada instrução, não em volta dele.
- **Vídeos na proporção deles em 16:9 (23/12, patch 0096, `src/movie_view.h`):** os vídeos do disco foram feitos com ponto
  quadrado (o cabeçalho MPEG declara isso) e saíam esticados com o resto. Dois formatos: abertura e logos ocupam o quadro
  (640x512, originais 640x448 = 10:7) e ganham laterais pretas; as 5 cenas da história (640x408; 640x360 = 16:9 na USA) vêm
  com faixas pretas em cima e embaixo, que saem, e a cena ocupa a tela 16:9 inteira. O jogo mostra 400 das 408 linhas, sempre
  da 24 à 424: centralizado a 60 Hz (448 linhas), alto demais a 50 Hz (512). Sinal: `g_orochiMoviePicture`, gravado pelo
  `sceMpegGetPicture`; o fim é o `sceMpegReset` (nem sempre visto: um último quadro pode vir depois) ou a tela refeita pelo
  jogo, 3 VBlanks após o último quadro (altura 447 por instantes). A troca cai na tela preta entre o vídeo e o menu. O PCSX2 aplica a
  proporção antes do recorte: por isso `frameRatio()`. Conferido com formas redondas (bola da KOEI, esferas da abertura).
  `OROCHI_MOVIE_VIEW=0` volta ao de antes; o log tem `[Orochi:movie]`; regressão `--test-movie`. O logo da Dolby é imagem
  parada entre dois vídeos: segue a proporção deles (só depois do primeiro vídeo do jogo, no máximo 240 VBlanks).
- **Detector de textura esticada:** agora só com `OROCHI_SPIKES=1` (ele precisa dos vértices, então pesa na medição) e
  ignora o que está fora da tela: 0 alarmes na gravação de 23/12 10h23, 10 acertos na de 22/12 23h58.
- **Lentidão com render de vídeo em segundo plano (22/12 23h19 e 23/12 01h07, 35 a 50 quadros/s):** medido em 23/12 na mesma
  cena do jogo: a GameThread gasta 115 ms de CPU por segundo com o PC livre e 474 com uma carga igual à do render (12
  processos). Prioridade não resolve (acima do normal 474, alta 487, render em mínima 488; render com 4 processos 342): a
  disputa é por memória e cache. Sem render, Ueda ficou em 60 (22/12 23h58). O atalho de medição agora avisa antes de abrir
  o jogo se outros programas usam 15% ou mais do processador, e o relatório traz a linha "Outros programas". O jogo continua
  em prioridade acima do normal (`OROCHI_PRIORITY=normal` desliga), sem ganho medido.
- **Próximos passos:** (1) medir uma batalha cheia (campo aberto) com o PCSX2 e achar o gargalo atual;
  (2) repetir batalha, áudio e saves na Europa a 60 e a 50 Hz (testes práticos ficam com o responsável).
  Serial e tela PAL no renderizador próprio: feitos.
- Ambiente desta máquina: Git em `C:\Program Files\Git`; a pasta foi criada por outro usuário do Windows, então use
  `git -c safe.directory=E:/Ps2/Warriors/port_pc ...` (ou adicione a exceção global). Commits só locais na branch `claude`
  até pedido de envio.

## Estado anterior (outubro/novembro de 2026)
- **Stack:** C++20/x64 (MSVC), CMake, Python 3.12+, PS2Recomp (`eb8688b2fd191129f103a39543002c005b33409c`), FFmpeg 7.1 shared libraries; Windows/D3D11, raylib/OpenGL presentation.
- **Build silencioso (PowerShell, em `port_pc`):** `python tools/workflow.py configure-native *> $null; & 'C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe' --build build-tools --config Release --target ps2EntryRunner --parallel 4 *> $null`
- **Regressões silenciosas:** `python tools/run_regressions.py *> $null` (escreve `relatorios/regressoes.json`; confira `passed`).
- Requer `vendor/PS2Recomp`, FFmpeg configurado e a ISO original USA ao lado da pasta `port_pc`.
- `config/attach_game.cmake` — integra fontes, otimizações Release e exclusão de `native_gpu.cpp` dos lotes unity do Windows.
- `config/analysis.json` — funções verificadas, funções suplementares e tabelas de saltos derivadas do ELF original.
- `tools/generate_supplemental.py` — recompila funções verificadas ausentes e gera entradas locais protegidas por hash.
- `src/native_gpu.cpp` / `src/gpu_sprite_shader.h` — aceleração D3D11 parcial de sprites RGBA32, profundidade e uploads.
- `src/native_overlay.cpp` — adapta a função vazia do menu e registra funções suplementares com validação dos bytes originais.
- `tools/run_probe.py` / `tools/run_regressions.py` — teste longo do jogo e suítes automatizadas.
- **Pronto:** sincronização do quadro no VBlank + solicitação de VSync; D3D11 automático com fallback CPU; funções ausentes `0x1f2360`, `0x294ba0` e `0x2949a0` verificadas e corrigidas; correção de compilação unity para D3D11.
- **Verificação:** build atual compila; 15 suítes passam, incluindo 452 comparações de VRAM e 80 sprites reais validados contra CPU. ELF original permanece intacto.
- **Desempenho:** menu medido em ~19 atualizações visuais/s; ainda abaixo da velocidade normal. Batalha não validada.
- **Estado:** nenhum arquivo está em edição neste momento; nenhuma suíte está falhando. Último probe (`local/tests/performance-20261023/final-two-geometry.json`) chega ao título/menu e para numa chamada indireta ausente.
- **Bug atual:** salto `0x2e3c84 → 0x2e2020`; origem lê alvo de uma tabela indexada por `$a3` na região `0x3508c0`. Mapa existente inclui `FUN_002e2080`, mas não o alvo `0x2e2020`.
- **Próximo passo imediato:** inspecionar instruções originais e limites da rotina iniciada em `0x2e2020`; registrar/recompilar a função ou caso de tabela comprovado em `config/analysis.json`/mapa e adaptar `tools/generate_supplemental.py` apenas se necessário. Depois reconstruir, rodar regressões e repetir `tools/run_probe.py` para descobrir a próxima falha.
- Atualizações do GitHub estão pausadas; não enviar alterações sem novo pedido.
