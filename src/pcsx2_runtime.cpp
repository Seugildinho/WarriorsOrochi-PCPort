// Wires PCSX2's GS (src/pcsx2_gs_bridge.cpp) to the runtime: the GS frontend's
// packet and VBlank taps go to it, and the frontend's raster backend becomes
// one that draws nothing.
// ==========================================================================
// LIGA O GS DO PCSX2 AO RUNTIME DO JOGO
// ==========================================================================
// O runtime (vendor/PS2Recomp/ps2xRuntime) tem o seu proprio "GS frontend":
// ele recebe os pacotes GIF do jogo e entende registradores de controle
// (CSR, SIGNAL, FINISH) que o jogo le de volta. Este arquivo:
//   1. Mantem esse frontend funcionando (o jogo depende dessas respostas),
//      mas troca o desenho dele por um que NAO desenha nada
//      (NullRasterBackend), para nao gastar CPU desenhando duas vezes.
//   2. Instala "torneiras" (taps): cada pacote GIF e cada VBlank que o
//      frontend recebe tambem e enviado ao GS do PCSX2, que e quem desenha
//      de verdade na tela (pcsx2_gs_bridge.cpp).
//   3. Define a resolucao interna (OROCHI_PCSX2_SCALE) e o formato 16:9.
#include "pcsx2_runtime.h"

#include "game_patches.h"
#include "pcsx2_host.h"
#include "ps2_runtime.h"
#include "runtime/ps2_memory.h"
#include "runtime/ee_scheduler.h"
#include "raylib.h"
#include "game_settings.h"
#include "graphics_trace.h"
#include "spike_detector.h"
#include "memory_watch.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <iostream>

// The movie picture the game last took (vendor MPEG.cpp; see movie_view.h).
extern std::atomic<uint64_t> g_orochiMoviePicture;

namespace
{
    // NullRasterBackend: substituto "mudo" do desenhista do runtime.
    // Todas as funcoes aceitam o comando e nao fazem nada, porque quem desenha
    // e o PCSX2. Limitacao conhecida: leituras da VRAM pelo jogo (GS -> EE,
    // ConsumeLocalToHostBytes/ReadVram) devolvem zero; ainda nao estao ligadas
    // a memoria do PCSX2. Se um efeito depender disso, ele aparecera errado e o
    // log mostrara "[Orochi:pcsx2-gs] local-to-host transfer not supported".
    // Textura esticada: ver spike_detector.h. Roda na thread que recebe os
    // pacotes, so com OROCHI_SPIKES=1 e o historico de captura ligado.
    std::atomic<bool> s_autoCaptured{false};

    // OROCHI_SPIKES=1 (with the history on): it needs every vertex decoded a second
    // time, so a performance test must not carry it.
    bool spikesWanted()
    {
        static const bool wanted = std::getenv("OROCHI_SPIKES") && std::getenv("OROCHI_GIF_CAPTURE") && std::getenv("OROCHI_GIF_HISTORY");
        return wanted;
    }

    void watchForSpikes(const GSPrimitiveBatch &batch)
    {
        const bool enabled = spikesWanted();
        const GSContext &context = batch.state.context;
        if (!enabled || batch.vertexCount != 3u || !batch.state.prim.tme)
            return;
        static SpikeDetector detector;
        std::array<SpikeDetector::Point, 3> points;
        float light = 0.0f; // the most it can add to a colour, 0-255
        for (size_t i = 0; i < 3u; ++i)
        {
            const GSVertex &v = batch.vertices[i];
            points[i] = {v.x - context.xyoffset.ofx / 16.0f, v.y - context.xyoffset.ofy / 16.0f, batch.state.prim.fst ? 1.0f : v.q};
            light = std::max(light, 2.0f * std::max({v.r, v.g, v.b}) * v.a / 128.0f);
        }
        // Additive blending (Cs*As + Cd) with a low alpha: dust and glows nobody sees.
        const bool additive = batch.state.prim.abe && (context.alpha & 0xFFu) == 0x48u;
        const bool visible = !additive || light >= 32.0f;
        const bool flat = batch.vertices[0].z == batch.vertices[1].z && batch.vertices[1].z == batch.vertices[2].z;
        SpikeDetector::Spike spike;
        if (!detector.add(context.tex0.tbp0, context.frame.fbp, static_cast<uint32_t>(batch.state.prim.type), points, flat, visible, spike))
            return;
        using Clock = std::chrono::steady_clock;
        static Clock::time_point lastCapture{};
        static unsigned logged = 0u, captured = 0u;
        const Clock::time_point now = Clock::now();
        // At most 6 captures of half a second, 8 s apart: the disc and the
        // folder must not suffer if the rule turns out to match something normal.
        const bool capture = captured < 6u && (captured == 0u || now - lastCapture > std::chrono::seconds(8)) &&
                             OrochiPcsx2Gs::RequestAutoCapture(30u);
        if (capture)
        {
            ++captured;
            lastCapture = now;
            s_autoCaptured = true;
            orochiSaveGuestMemory(); // where the bad data came from
        }
        if (capture || logged < 400u)
        {
            ++logged;
            char line[320];
            std::snprintf(line, sizeof(line),
                          "[Orochi:spike] frame=%u tex=0x%x fbp=0x%x prim=%u triangles=%u spikes=%u median=%.1f edge=%.0f "
                          "(%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f)%s",
                          orochiGameFrames(), spike.texture, spike.target, spike.primitive, spike.triangles, spike.spikes,
                          spike.median, spike.edge, spike.points[0].x, spike.points[0].y, spike.points[1].x, spike.points[1].y,
                          spike.points[2].x, spike.points[2].y, capture ? " captured" : "");
            std::cout << line << std::endl;
        }
    }

    class NullRasterBackend final : public GSRasterBackend
    {
    public:
        void Initialize(uint8_t *, uint32_t) override {}
        void Reset() override {}
        void Submit(const GSPrimitiveBatch &batch) override { watchForSpikes(batch); }
        // PCSX2 draws: without the detector nobody here looks at the vertices.
        bool DrawsPrimitives() const override { return spikesWanted(); }
        void LoadClut(const GSTex0Reg &, const GSTexClutReg &) override {}
        void BeginTransfer(const GSTransferCommand &) override {}
        void UploadImage(const uint8_t *, uint32_t) override {}
        void Flush() override {}
        void TextureFlush() override {}
        void Sync(GSSyncReason) override {}
        PresentationFrame Present(const GSPresentationRequest &) override { return {}; }
        bool ClearFramebuffer(const GSContext &, uint32_t) override { return true; }
        uint32_t ConsumeLocalToHostBytes(uint8_t *, uint32_t) override
        {
            // GS-to-EE transfers would need PCSX2's local memory (not wired yet).
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                std::cerr << "[Orochi:pcsx2-gs] local-to-host transfer not supported\n";
            }
            return 0u;
        }
        uint32_t ReadVram(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) const override { return 0u; }
        void WriteVram(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) override {}
        void SnapshotVram(std::vector<uint8_t> &out) const override { out.clear(); }
        GSTransferSnapshot GetTransferSnapshot() const override { return {}; }
    };
}

// Resized: chamada pela janela (pcsx2_window.cpp) quando o tamanho muda;
// repassa ao GS para ele redimensionar a imagem.
void OrochiPcsx2Window::Resized(unsigned width, unsigned height)
{
    OrochiPcsx2Gs::Resize(width, height);
}

// CaptureKey: tecla F9 -> pede captura de diagnostico de quadros.
bool OrochiPcsx2Window::CaptureKey()
{
    orochiSaveGuestMemory();
    return OrochiPcsx2Gs::RequestCapture();
}

bool OrochiPcsx2Window::TakeAutoCapture()
{
    return s_autoCaptured.exchange(false);
}

// CaptureChordHeld: L3+R3 (apertar os dois analogicos) fazem o mesmo que o F9,
// para quem joga com controle. So e consultada com a captura ligada.
bool OrochiPcsx2Window::CaptureChordHeld()
{
    for (int pad = 0; pad < 4; ++pad)
        if (IsGamepadAvailable(pad) && IsGamepadButtonDown(pad, GAMEPAD_BUTTON_LEFT_THUMB) &&
            IsGamepadButtonDown(pad, GAMEPAD_BUTTON_RIGHT_THUMB))
            return true;
    return false;
}

// installOrochiPcsx2Gs: escolhe e liga o PCSX2 como renderizador.
// Chamada uma vez em main.cpp, antes do jogo comecar. Passos:
//   1. Se o patch widescreen esta ativo e o Setup nao posicionou a janela,
//      usa uma janela 960x540 (16:9).
//   2. Cria a janela filha onde o Direct3D 11 desenha.
//   3. Resolucao interna: automatica pela altura do monitor (1080p = 5x); OROCHI_PCSX2_SCALE fixa.
//      Exemplo: OROCHI_PCSX2_SCALE=4 -> 2048x896 (4 x 512x224, a imagem que o jogo exibe).
//      O Setup grava esse valor a partir da aba Graficos.
//   4. Inicia o GS; se falhar retorna false e main.cpp usa outro renderer.
//   5. Troca o desenhista do runtime pelo NullRasterBackend e instala as
//      taps de pacote e de VBlank.
bool installOrochiPcsx2Gs(PS2Runtime &runtime)
{
    const bool widescreen = OrochiGamePatches::widescreen;
    // A 16:9 window for the 16:9 picture, unless the setup screen placed it.
    if (widescreen && !orochiSetupPlacedWindow)
        SetWindowSize(960, 540);
    unsigned width = 0, height = 0;
    void *window = OrochiPcsx2Window::Create(GetWindowHandle(), width, height);
    if (!window)
        return false;
    // Internal scale: OROCHI_PCSX2_SCALE (1..8), or "auto"/0/unset = the smallest multiplier
    // that covers the monitor height (F10 can go full screen at any time). The game shows a
    // 512x224 picture (one field), so 3x is only 672 lines, not the 1344 it looks like:
    // 1080p -> 5x (2560x1120), 1440p -> 6x (3072x1344, 7x is not offered), 2160p -> 8x.
    unsigned upscale = 0;
    if (const char *scale = std::getenv("OROCHI_PCSX2_SCALE"))
        upscale = static_cast<unsigned>(std::max(0, std::atoi(scale)));
    if (upscale == 0)
    {
        const int monitorHeight = std::max({GetMonitorHeight(GetCurrentMonitor()), GetScreenHeight(), 448});
        upscale = std::min(8u, static_cast<unsigned>((monitorHeight + 223) / 224));
        if (upscale == 7)
            upscale = 6;
    }
    // The player folder keeps them in "programa"; the build folder, beside the program.
    std::string resources = OrochiPcsx2Window::ExecutableDirectory() + "/programa/pcsx2-resources";
    if (std::error_code error; !std::filesystem::is_directory(resources, error))
        resources = OrochiPcsx2Window::ExecutableDirectory() + "/pcsx2-resources";
    if (!OrochiPcsx2Gs::Start(resources.c_str(), window, width, height, upscale, widescreen))
        return false;
    runtime.gs().setRasterBackend(std::make_unique<NullRasterBackend>());
    runtime.gs().setPacketTap([](const uint8_t *data, uint32_t size) { OrochiPcsx2Gs::Packet(data, size); });
    // Tap de VBlank: roda uma vez por quadro (cerca de 60 vezes por segundo).
    // "tick" conta os VBlanks desde o inicio; par = campo par, impar = campo
    // impar (ultimo argumento de VSync()).
    runtime.gs().setVsyncTap([](const GSRegisters &r, uint64_t tick) {
        // OROCHI_SPIKE_TEST=<VBlank>: one automatic capture then, without a defect.
        static const uint64_t spikeTest = std::getenv("OROCHI_SPIKE_TEST") ? std::strtoull(std::getenv("OROCHI_SPIKE_TEST"), nullptr, 10) : 0u;
        if (spikeTest != 0u && tick == spikeTest && OrochiPcsx2Gs::RequestAutoCapture(30u))
            s_autoCaptured = true;
        // Pauses the player would feel ("travadas"): a frame later than 100 ms.
        // Loading screens show here too; the log line carries the tick to tell.
        {
            using Clock = std::chrono::steady_clock;
            static Clock::time_point last{};
            static int reported = 0;
            const Clock::time_point now = Clock::now();
            const auto gap = std::chrono::duration_cast<std::chrono::milliseconds>(now - last).count();
            if (last != Clock::time_point{} && gap >= 100 && reported < 300)
            {
                ++reported;
                // Linha original desativada: agora o log tambem diz QUANDO a pausa
                // terminou ("at", ms do relogio steady_clock = QueryPerformanceCounter,
                // o mesmo de time.perf_counter() no Python), para cruzar com um
                // perfilador. Ex.: "[Orochi:hitch] vsync=549 ms=330 at=81234567.8".
                // std::cout << "[Orochi:hitch] vsync=" << tick << " ms=" << gap << std::endl;
                // Fixed notation: "at=3.32137e+06" lost the milliseconds (and the profiler read 3.3).
                char at[32];
                std::snprintf(at, sizeof(at), "%.1f", std::chrono::duration<double, std::milli>(now.time_since_epoch()).count());
                std::cout << "[Orochi:hitch] vsync=" << tick << " ms=" << gap << " at=" << at << std::endl;
            }
            last = now;
            // Slow seconds: every wall-clock second with fewer than 57 VBlanks or
            // fewer than 57 frames shown by the game (it can miss frames while the
            // VBlanks stay at 60) leaves one line, with the time on the same clock
            // as "at" above and as tools/profile_play.py, e.g.
            // "[Orochi:speed] vsyncs=60 vsync=18342 at=81234567.8 frames=41".
            static Clock::time_point secondStart{};
            static uint64_t secondTick = 0;
            static unsigned secondFrames = 0;
            static int slowReported = 0;
            if (secondStart == Clock::time_point{})
            {
                secondStart = now;
                secondTick = tick;
                secondFrames = orochiGameFrames();
            }
            else if (now - secondStart >= std::chrono::seconds(1))
            {
                const double seconds = std::chrono::duration<double>(now - secondStart).count();
                const int perSecond = static_cast<int>((tick - secondTick) / seconds + 0.5);
                const unsigned gameFrames = orochiGameFrames();
                const int framesPerSecond = static_cast<int>((gameFrames - secondFrames) / seconds + 0.5);
                if ((perSecond < 57 || framesPerSecond < 57) && slowReported < 3600)
                {
                    ++slowReported;
                    char at[32];
                    std::snprintf(at, sizeof(at), "%.1f", std::chrono::duration<double, std::milli>(now.time_since_epoch()).count());
                    std::cout << "[Orochi:speed] vsyncs=" << perSecond << " vsync=" << tick << " at=" << at << " frames=" << framesPerSecond << std::endl;
                }
                secondStart = now;
                secondTick = tick;
                secondFrames = gameFrames;
            }
        }
        // The BIOS's SetGsCrt writes SMODE1 and SYNCV, which the runtime leaves
        // at zero: PCSX2 reads CMOD 0 as VESA, and an even SYNCV.VFP as not
        // interlaced, so field-mode frames (SMODE2.FFMD, the pause menu) were
        // shown without their field offset and the gaps between fields showed
        // as dashed lines. These are the BIOS's NTSC interlaced values; PAL (the
        // European game at 50 Hz) differs in SMODE1.CMOD (3 instead of 2).
        const uint64_t smode1 = r.smode1 ? r.smode1 : (EeScheduler::palVideo() ? 0x740836504ull : 0x740834504ull);
        const uint64_t syncv = r.syncv ? r.syncv : 0xC7800601A01801ull;
        // Copia os registradores de video atuais para o formato da ponte e envia
        // o quadro. Pode BLOQUEAR aqui se o GS estiver 2 quadros atrasado (veja
        // OrochiPcsx2Gs::VSync): e isso que segura o jogo no ritmo da tela.
        const OrochiPcsx2Gs::Registers registers{r.pmode, smode1, r.smode2, r.srfsh, r.synch1, r.synch2, syncv,
                                                 r.dispfb1, r.display1, r.dispfb2, r.display2, r.bgcolor,
                                                 r.csr.load(std::memory_order_relaxed)};
        // Um video na tela e mostrado na proporcao dele, nao na do jogo (movie_view.h).
        // OROCHI_MOVIE_VIEW=0: como antes, tudo na mesma proporcao.
        static const bool movies = !std::getenv("OROCHI_MOVIE_VIEW") || std::atoi(std::getenv("OROCHI_MOVIE_VIEW")) != 0;
        const uint64_t display = (r.pmode & 2u) != 0u ? r.display2 : r.display1;
        const int lines = static_cast<int>((display >> 44u) & 0x7FFu) + 1;
        static OrochiMovieWatch watch;
        const uint64_t picture = g_orochiMoviePicture.load(std::memory_order_relaxed);
        const OrochiMovieView movie = movies ? watch.look(picture, tick, lines) : OrochiMovieView{};
        static OrochiMovieView before;
        if (!(movie == before))
        {
            before = movie;
            std::cout << "[Orochi:movie] vsync=" << tick << " shape="
                      << (movie.shape == OrochiMovieView::Shape::Scene ? "scene" : movie.shape == OrochiMovieView::Shape::Full ? "full" : "game")
                      << " out=" << movie.above << '+' << movie.below << " lines=" << lines << " picture=" << (picture >> 32u) << (((picture >> 31u) & 1u) != 0u ? " closed" : "") << std::endl;
        }
        OrochiPcsx2Gs::VSync(registers, (tick & 1u) != 0u, movie);
    });
    std::cout << "[Orochi] PCSX2 GS renderer (Direct3D 11), internal scale " << upscale << "x, window "
              << width << 'x' << height << (widescreen ? ", 16:9" : ", 4:3") << '\n';
    return true;
}
