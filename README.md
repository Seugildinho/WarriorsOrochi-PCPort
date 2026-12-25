<div align="center">

<img src="assets/orochi-logo.png" alt="Warriors Orochi - Port para PC" width="220">

# Warriors Orochi — Port nativo para PC

**O clássico de PS2 rodando nativamente no Windows, por recompilação estática.**<br>
Não é emulação do jogo inteiro: o código do PS2 vira código C++ e é compilado para x64.

[![Baixar para Windows](https://img.shields.io/badge/BAIXAR-para%20Windows-c0392b?style=for-the-badge&logo=windows&logoColor=white)](https://github.com/Seugildinho/WarriorsOrochi-PCPort/releases/latest/download/WarriorsOrochi-Port-Windows.zip)

[![Versão](https://img.shields.io/github/v/release/Seugildinho/WarriorsOrochi-PCPort?label=vers%C3%A3o&style=flat-square)](https://github.com/Seugildinho/WarriorsOrochi-PCPort/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Seugildinho/WarriorsOrochi-PCPort/total?style=flat-square&label=downloads)](https://github.com/Seugildinho/WarriorsOrochi-PCPort/releases)

![Plataforma](https://img.shields.io/badge/plataforma-Windows%2010%2F11%20x64-0078d6?style=flat-square&logo=windows)
![Direct3D 11](https://img.shields.io/badge/gr%C3%A1ficos-Direct3D%2011-5c2d91?style=flat-square)
[![Licença](https://img.shields.io/badge/licen%C3%A7a-GPL--3.0-2ea44f?style=flat-square)](LICENSE)

[**Trailer**](https://youtu.be/VsZDSi4nk3A) · [**Baixar e jogar**](#-baixar-e-jogar) · [**Recursos**](#-recursos) · [**Controles**](#-controles) · [**Compilar**](#-compilar-a-partir-do-código) · [**Como funciona**](#-como-funciona) · [**Problemas**](#-reportar-problemas)

<a href="https://youtu.be/VsZDSi4nk3A"><img src="assets/trailer.jpg" alt="Assistir ao trailer do port no YouTube" width="720"></a><br>
**[▶ Assista ao trailer no YouTube](https://youtu.be/VsZDSi4nk3A)** (1min30)

</div>

---

> [!IMPORTANT]
> **Você precisa da sua própria ISO** do *Warriors Orochi* europeu (**SLES-54875**). O port não abre sem ela: imagens, sons, vídeos e textos são lidos do seu disco e não vêm no download.
> O programa pronto contém o código do jogo traduzido para PC. Neste repositório fica só o código do port.
> O port roda essa versão a **60 Hz** (no ritmo e na imagem da americana) ou, se preferir, a 50 Hz como o PAL original.
> Traduções feitas sobre a versão europeia que mudam só textos também funcionam: escolha a ISO traduzida no Setup.
> Quem tem a versão americana (SLUS-21662) pode compilar o port para ela: veja [Compilar](#-compilar-a-partir-do-código).

## 🎮 Baixar e jogar

1. **[Baixe o port](https://github.com/Seugildinho/WarriorsOrochi-PCPort/releases/latest/download/WarriorsOrochi-Port-Windows.zip)** e extraia o zip. Se preferir, [compile](#-compilar-a-partir-do-código) o seu. A pasta fica assim:

   ```text
   Warriors Orochi\
     WarriorsOrochi.exe          o jogo
     WarriorsOrochi-Setup.exe    escolha da ISO e das opções
     LEIA-ME.txt
     data\                       seus saves, capturas e configurações
     programa\                   arquivos de que o jogo precisa
   ```

2. Abra **`WarriorsOrochi-Setup.exe`**.
3. Na aba **Jogo**, escolha a sua ISO em *Selecionar outra ISO*. A pasta pode ir para qualquer lugar com permissão de escrita (não use *Arquivos de Programas*).
4. Na mesma aba, *Frequência* escolhe 60 Hz (padrão) ou 50 Hz, e *Monitor na tela cheia* põe um monitor
   de 75, 100 ou 144 Hz na taxa do jogo enquanto ele cobre a tela (movimento mais regular).
5. Ajuste as abas **Gráficos**, **Áudio**, **Controles** e **Trapaças** como quiser e clique em **Salvar e jogar**. Em *Gráficos*, a resolução *Automática* acompanha a tela (1080p usa 5x; se a placa de vídeo não aguentar, escolha menos).

Depois disso, basta abrir **`WarriorsOrochi.exe`**. Para trocar a ISO ou as opções, abra o Setup de novo.

> [!TIP]
> Quer jogar em português? A **[tradução PT-BR](https://github.com/Seugildinho/warriors-orochi-ptbr)** para a versão europeia funciona aqui: aplique na sua ISO e escolha a ISO traduzida no Setup.

### Requisitos

| | Mínimo |
|---|---|
| Sistema | Windows 10 ou 11, 64 bits |
| Processador | x64 com **AVX2** |
| Vídeo | Placa com **Direct3D 11** |
| Jogo | Sua ISO do *Warriors Orochi* (Europa, SLES-54875) |

## ✨ Recursos

| | |
|---|---|
| 🚀 **Nativo** | Código do jogo recompilado para x64; todos os programas do processador vetorial VU1 também são traduzidos antecipadamente para C++. |
| 🖥️ **Gráficos em alta resolução** | Renderizador baseado no GS do PCSX2 (Direct3D 11), com upscale, **16:9** e correção das linhas e emendas que aparecem ao aumentar a resolução. |
| ⚔️ **Batalhas cheias a 60 fps** | Na batalha mais lotada que testamos, o jogo se manteve a 60 fps com upscale 8x. |
| 👥 **Mais soldados na tela** | O original mostra no máximo uns 46 soldados e oficiais de corpo inteiro ao mesmo tempo; aqui o padrão chega a 94, a 60 fps nas batalhas testadas. Em *Gráficos → Soldados desenhados*. |
| 🔊 **Áudio** | Música, vozes e efeitos com o volume por distância do jogo original e volume geral ajustável no Setup. |
| 💾 **Saves seguros** | Memory card em `data\mc0`, com cópia automática do save anterior em `data\mc0-backup`. |
| 🕹️ **Controles** | Teclado e controles de jogo conectados ao Windows. O controle só age quando a janela do jogo está em foco. |
| 🧪 **Trapaças opcionais** | Invencível, vida infinita, musou infinito e pontos de crescimento infinitos. Todas vêm desligadas. |
| ⚙️ **Setup com abas** | Jogo · Gráficos · Áudio · Controles · Trapaças. |

## ⌨️ Controles

| Tecla | Ação |
|---|---|
| `Enter` | Start |
| Setas | Direcional |
| `W` `A` `S` `D` | Mover |
| `X` | Confirmar |
| `C` | Voltar |
| `F10` | Alternar tela cheia / janela |
| `F12` | Salvar screenshot em `data\capturas\` |
| `Alt` + `F4` | Fechar o jogo |

A lista completa e a troca de teclas ficam na aba **Controles** do Setup.

## 🛠️ Compilar a partir do código

Baixe o código (*Code → Download ZIP*, ou `git clone`) para um **caminho curto** (por exemplo `C:\WO`): a compilação cria arquivos muito fundos e o Windows não aceita caminhos com mais de 260 caracteres. Deixe a ISO ao lado da pasta, com o nome exato `Warriors Orochi (Europe).iso` (ou dentro de uma pasta `Warriors Orochi (Europe)` ao lado).

Para compilar para a versão americana, defina `OROCHI_REGION=usa` antes dos comandos (`$env:OROCHI_REGION='usa'` no PowerShell) e use a ISO `Warriors Orochi (USA).iso`. Cada compilação serve a uma versão só; ao trocar, rode `make generate` de novo.

```powershell
winget install ezwinports.make   # depois feche e abra o terminal
make deps       # instala Git, Python e VS 2022 Build Tools (C++) e baixa PS2Recomp e PCSX2 nas versões certas
make check      # confere se está tudo presente
make generate   # lê a ISO e gera o código do jogo (demora na primeira vez)
make install    # compila e monta a pasta "Warriors Orochi"
make test       # testes de regressão
```

| Comando | Para quê |
|---|---|
| `make reinstall` | Depois de alterar o código: recompila só o que mudou e troca os programas na pasta do jogo (saves e configurações ficam). |
| `make run` | Abre o Setup. |
| `make package` | Gera um zip com programa, código e logs, para você guardar. |
| `make help` | Lista todos os comandos. |

<details>
<summary><b>Sem make (passo a passo)</b></summary>

```powershell
git clone https://github.com/ran-j/PS2Recomp.git vendor/PS2Recomp
git -C vendor/PS2Recomp checkout eb8688b2fd191129f103a39543002c005b33409c
git clone https://github.com/PCSX2/pcsx2.git thirdparty/pcsx2
git -C thirdparty/pcsx2 checkout fd9d310ccbb6b8b62c976da8886a3c8fd3a10ff3
git -C thirdparty/pcsx2 apply ../../patches/pcsx2/0001-gs-d3d11-without-dx12-vulkan.patch
git -C thirdparty/pcsx2 apply ../../patches/pcsx2/0002-sprite-edge-inset.patch
git -C thirdparty/pcsx2 apply ../../patches/pcsx2/0003-swap-chain-accessor.patch
python tools/inspect_game.py
python tools/workflow.py tools
python tools/workflow.py analyze
python tools/workflow.py generate
python tools/workflow.py native
python tools/make_helper.py install
python tools/run_regressions.py
```

Requisitos: Windows 10/11 x64 com AVX2, Visual Studio 2022 Build Tools com C++, Python 3.12+ e Git.
</details>

## 🔬 Como funciona

```text
 ISO do jogo ──► ELF do PS2 (MIPS R5900)
                     │  PS2Recomp: análise + recompilação estática
                     ▼
               código C++ gerado ──┐
                                   ├──► WarriorsOrochi.exe (x64)
 adaptadores do port (src/) ───────┤
 GS do PCSX2 (Direct3D 11) ────────┘
```

- **CPU (EE):** as funções do jogo são traduzidas para C++ e compiladas com otimização total.
- **VU1:** os microprogramas gráficos são traduzidos antecipadamente para C++ e conferidos contra um interpretador.
- **GS:** o processador gráfico é o do PCSX2 embutido, em Direct3D 11, com correções próprias para upscale.
- **IOP e áudio:** os serviços do processador de entrada e saída e o SPU2 são atendidos de forma nativa pelo runtime.
- **Correções do port:** patches versionados em `patches/` sobre versões fixas do PS2Recomp e do PCSX2.

<details>
<summary><b>Estrutura do repositório</b></summary>

| Pasta | Conteúdo |
|---|---|
| `src/` | Adaptadores do port: Setup, configurações, trapaças, distância de desenho, ponte com o GS, VU1 nativo |
| `config/` | Configuração da compilação e da recompilação |
| `tools/` | Pipeline (`workflow.py`), `make_helper.py`, geradores e testes |
| `patches/` | Correções aplicadas ao PS2Recomp e ao PCSX2 |
| `assets/` | Ícone, logo e textos que acompanham o programa |

</details>

## 🐞 Reportar problemas

Abra uma [issue](https://github.com/Seugildinho/WarriorsOrochi-PCPort/issues) com:

- o arquivo **`data\port.log`** (registro da última execução);
- um screenshot tirado com **F12** no momento do problema (fica em `data\capturas\`);
- em que parte do jogo aconteceu.

### Limitações conhecidas

- Em resolução alta, ainda podem aparecer emendas leves em alguns efeitos de pós-processamento.
- Algumas barras de vida distantes podem aparecer sem o corpo do soldado (comportamento do original, atenuado pela opção *Soldados desenhados*; quantos cabem depende da memória livre de cada fase).

## 📜 Licença e créditos

O código do port está sob **[GPL-3.0](LICENSE)** (veja também `NOTICES.md`).

- **[PS2Recomp](https://github.com/ran-j/PS2Recomp)** — recompilador estático de PS2 (GPL-3.0).
- **[PCSX2](https://github.com/PCSX2/pcsx2)** — renderizador GS (GPL-3.0).

*Warriors Orochi* é marca registrada da Koei Tecmo. Este é um projeto de fãs, sem fins lucrativos e sem vínculo com a Koei Tecmo ou a Sony. Nenhum arquivo do disco é distribuído aqui.

<div align="center"><sub>Feito com 🗡️ por fãs de Musou.</sub></div>
