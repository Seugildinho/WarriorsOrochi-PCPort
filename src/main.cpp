// ==========================================================================
// PONTO DE ENTRADA DO WarriorsOrochi.exe
// ==========================================================================
// Ordem do que acontece ao abrir o jogo (funcao main, abaixo):
//   1. Testes: "WarriorsOrochi.exe --test-xxx" roda um teste de regressao
//      e sai (usado por tools/run_regressions.py). Nao abre o jogo.
//   2. Le as configuracoes do Setup (orochi-settings.ini), entra na pasta
//      data\, liga o log data\port.log e extrai o executavel do PS2
//      (SLUS_216.62) da ISO escolhida. Sem ISO valida, abre o Setup.
//   3. Cria o runtime (CPU do PS2 recompilada, memoria, janela).
//   4. Aplica as configuracoes (variaveis OROCHI_*, tamanho da janela).
//   5. Escolhe o renderizador (OROCHI_RENDERER): "pcsx2" (padrao do Setup),
//      "d3d11" (renderizador proprio na placa de video) ou "auto"
//      (d3d11, com o renderizador por CPU como reserva).
//   6. Instala os "adaptadores": funcoes do jogo trocadas por versoes
//      nativas do PC (disco, controle, imagens, overlays, autosave,
//      distancia de desenho...).
//   7. Liga as traducoes do VU1 e a thread do VIF1, e roda o jogo
//      (runtime.run() so volta quando o jogo termina).
#include "ps2_runtime.h"
#include "native_cd.h"
#include "native_iop.h"
#include "diagnostics.h"
#include "graphics_trace.h"
#include "native_image.h"
#include "native_pad.h"
#include "native_overlay.h"
#include "native_sif.h"
#include "crash_dump.h"
#include "memory_watch.h"
#include "memory_path_regression.h"
#include "audio_regression.h"
#include "pacing_regression.h"
#include "movie_regression.h"
#include "crowd_regression.h"
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <vector>

int runDmaRegressionTests();
int runVSyncRegressionTests();
int runGifRegressionTests();
int runDisplayRegressionTests();
int runSwitchRegressionTests();
int runIopMemoryRegressionTests();
int runIopLoaderRegressionTests();
int runSyncVRegressionTests();
int runMpegAudioRegressionTests();
#include "native_mpeg.h"
#include "native_gpu.h"
#include "native_vu1.h"
#include "gs_thread_backend.h"
#include "game_patches.h"
#include "auto_save.h"
#include "cheats.h"
#include "draw_distance.h"
#include "disc_image.h"
#include "game_settings.h"
#include "orochi_settings.h"
#ifdef OROCHI_PCSX2_GS
#include "pcsx2_runtime.h"
#endif
#include "runtime/gs/gs_cpu_backend.h"
#include <orochi_addresses.h>
#include "game_patches.h"
#include "runtime/ee_scheduler.h"
#include "ps2x/iop/iop_subsystem.h"
#ifdef OROCHI_PCSX2_GS
#include "pcsx2_host.h"
#endif

// Native EE prototype. Game data stays on the user's original local disc image.
// Formas de chamar:
//   WarriorsOrochi.exe                    -> jogo normal, usa o Setup
//   WarriorsOrochi.exe <elf> <iso>        -> ferramentas de teste escolhem
//                                            o ELF e a ISO diretamente
//   WarriorsOrochi.exe --test-gpu (etc.)  -> so roda um teste e sai
// Codigos de saida: 0 ok, 2 uso/ISO errada, 3 janela, 4 ELF,
// 5 adaptadores, 6 renderizador.
int main(int argc, char **argv)
{
    std::cout.setf(std::ios::unitbuf);
    std::cerr.setf(std::ios::unitbuf);
    if (argc == 2 && std::string(argv[1]) == "--test-dma") return runDmaRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-movie") return runMovieRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-crowd") return runCrowdRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-pacing") return runPacingRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-audio") return runAudioRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-memory") return runMemoryPathRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-vsync") return runVSyncRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-gif") return runGifRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-display") return runDisplayRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-pad") return runPadRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-overlay") return runOverlayRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-switch") return runSwitchRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-sif") return runSifRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-iop-memory") return runIopMemoryRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-iop-loader") return runIopLoaderRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-syncv") return runSyncVRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-mpeg-audio") return runMpegAudioRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-mpeg-transport") return runMpegTransportRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-gpu") return runGpuRegressionTests();
    if (argc == 2 && std::string(argv[1]) == "--test-gs-thread") return runGsThreadRegressionTests();
    if (argc != 1 && argc != 3) {
        std::cerr << "Usage: WarriorsOrochi [<" << OrochiAddr::elfName << "> <disc.iso>]\n";
        return 2;
    }
    try {
        // Without arguments the game starts as the setup program left it.
        // The tools name their own ELF and disc, and set their own options.
        const bool fromSettings = argc == 1;
        const OrochiSettings settings = fromSettings ? orochiLoadSettings() : OrochiSettings{};
        std::filesystem::path iso, gameElf;
        std::string discError;
        if (fromSettings) {
            // The memory cards are found from the ELF's folder.
            const auto data = orochiProgramFolder() / "data";
            std::filesystem::create_directories(data);
            std::filesystem::current_path(data);
            orochiLogToFile(data / "port.log");
            orochiInstallCrashDump(data);
            iso = orochiPathFromUtf8(settings.disc);
            gameElf = data / OrochiAddr::elfName;
            if (iso.empty() || !orochiExtractDiscElf(iso, gameElf, discError)) {
                std::cerr << "[Orochi] No usable disc configured. " << discError << '\n';
                return orochiRunProgram(kOrochiSetupProgram) ? 0 : 2;
            }
        } else {
            const auto elf = std::filesystem::absolute(argv[1]);
            iso = std::filesystem::absolute(argv[2]);
            if (!std::filesystem::is_regular_file(elf) || !std::filesystem::is_regular_file(iso)) {
                std::cerr << "The private game ELF or original disc image is missing.\n";
                return 2;
            }
            gameElf = elf.parent_path() / "disc-selected.elf";
            orochiInstallCrashDump(elf.parent_path());
            if (!orochiExtractDiscElf(iso, gameElf, discError)) {
                std::cerr << "[Orochi] " << discError << '\n';
                return 4;
            }
        }
        // Daqui em diante o "PS2" existe: runtime = CPU EE recompilada + memoria +
        // GS/VIF/DMA + IOP. Funcoes do jogo que nao existirem no codigo gerado
        // param o jogo (policy Stop) e aparecem como "missing" no log.
        PS2Runtime runtime;
        orochiCrashDumpAttachRuntime(&runtime);
        struct DetachCrashDump { ~DetachCrashDump() { orochiCrashDumpAttachRuntime(nullptr); } } detachCrashDump;
        installOrochiDiagnostics(runtime);
        // Teste do despejo de falha (tools e quem for conferir): cai aqui de proposito.
        if (const char *crashTest = std::getenv("OROCHI_CRASH_TEST"); crashTest && *crashTest == '1') {
            std::cerr << "[Orochi] OROCHI_CRASH_TEST: forcing an access violation.\n";
            *static_cast<volatile int *>(nullptr) = 0;
        }
        runtime.setMissingFunctionPolicy(PS2Runtime::MissingFunctionPolicy::Stop);
        std::cout << "[Orochi] Experimental native EE build; gameplay is unverified.\n";
        if (!runtime.initialize("Warriors Orochi | Native PS2 prototype")) {
            std::cerr << "[Orochi] Window/runtime initialization failed.\n";
            return 3;
        }
        showOrochiWindow();
        if (fromSettings) applyOrochiSettings(settings);
        // Video timing: PAL (50 Hz) only for the European game with the 60 Hz patches off
        // (Setup: Frequencia 50 Hz, or OROCHI_50HZ=1); everything else runs at NTSC 59.94 Hz.
        {
            const bool palVideo = OrochiAddr::palVideo && !OrochiGamePatches::pal60;
            EeScheduler::setPalVideo(palVideo);
            ps2x::iop::setPalVideoTiming(palVideo);
#ifdef OROCHI_PCSX2_GS
            OrochiPcsx2Host::SetPalVideo(palVideo);
            OrochiPcsx2Host::SetDiscSerial(OrochiAddr::serial);
#endif
            std::cout << "[Orochi] video timing: " << (palVideo ? "PAL 50 Hz" : "NTSC 59.94 Hz") << '\n';
        }
        auto paths = PS2Runtime::getIoPaths();
        paths.cdImage = iso;
        PS2Runtime::setIoPaths(paths);
        std::cout << "[Orochi] ELF: " << gameElf << "\n[Orochi] Disc: " << iso << '\n';
        if (!runtime.loadELF(gameElf.string())) {
            std::cerr << "[Orochi] ELF loading failed.\n";
            return 4;
        }
        // The player's card (not the tools' test folders) may hold the other version's save.
        if (fromSettings)
            orochiImportOtherRegionSave();
        // ESCOLHA DO RENDERIZADOR (quem desenha a imagem):
        //   pcsx2 -> GS do PCSX2 em Direct3D 11 (upscale, 16:9). E o padrao.
        //   d3d11 -> renderizador proprio do port na GPU (src/native_gpu.cpp).
        //   auto  -> tenta d3d11; se falhar, desenha na CPU (GSCpuBackend).
        // O 16:9 so existe no pcsx2: com os outros, o patch widescreen e desligado.
        const auto renderer=std::getenv("OROCHI_RENDERER");
        const std::string rendererMode=renderer ? renderer : "auto";
        std::unique_ptr<GSRasterBackend> raster;
        if (OrochiGamePatches::widescreen && rendererMode!="pcsx2") {
            // The own renderers present the 640x448 frame at its own aspect.
            std::cerr << "[Orochi] OROCHI_WIDESCREEN needs OROCHI_RENDERER=pcsx2; showing 4:3.\n";
            OrochiGamePatches::widescreen=false;
        }
        if (rendererMode=="pcsx2") {
#ifdef OROCHI_PCSX2_GS
            if(!installOrochiPcsx2Gs(runtime)) {
                std::cerr << "[Orochi] PCSX2 GS renderer could not start.\n";
                return 6;
            }
#else
            std::cerr << "[Orochi] This build has no PCSX2 GS (configure with OROCHI_PCSX2_GS=ON).\n";
            return 6;
#endif
        }
        if (rendererMode=="auto" || rendererMode=="d3d11") {
            std::string error;
            raster=createOrochiGpuBackend(error);
            if(!raster) {
                std::cerr << "[Orochi] Hardware renderer unavailable: " << error << '\n';
                if(rendererMode=="d3d11") return 6;
                std::cerr << "[Orochi] Continuing with the CPU renderer.\n";
            }
        }
        // GS rasterization runs on its own thread unless OROCHI_GS_THREAD=0;
        // queued commands keep their order and every read drains the queue.
        // Para os renderizadores proprios (d3d11/CPU): o desenho roda numa thread
        // separada (gs_thread_backend.cpp) para nao atrasar o jogo. O PCSX2 ja tem
        // a sua propria thread (pcsx2_gs_bridge.cpp), por isso fica de fora.
        const auto gsThread=std::getenv("OROCHI_GS_THREAD");
        if (rendererMode!="pcsx2" && (!gsThread || std::string(gsThread)!="0")) {
            if(!raster) raster=std::make_unique<GSCpuBackend>();
            raster=createOrochiThreadedBackend(std::move(raster));
            std::cout << "[Orochi] GS rasterization runs on a separate thread.\n";
        }
        if(raster) runtime.gs().setRasterBackend(std::move(raster));
        // ADAPTADORES: cada install* troca funcoes do jogo por codigo nativo do PC.
        // Exemplos: leitura do disco vira leitura da ISO; controle vira teclado e
        // XInput; installOrochiDrawDistance aumenta quantos soldados aparecem.
        // Se qualquer um falhar, o jogo nao abre (codigo 5).
        if (!installOrochiDiscFunctions(runtime) || !installOrochiSifFunctions(runtime) || !installOrochiIopFunctions(runtime) ||
            !installOrochiGraphicsTrace(runtime) || !installOrochiImageFunctions(runtime) ||
            !installOrochiPadFunctions(runtime) || !installOrochiSupplementalFunctions(runtime) || !installOrochiOverlayFunctions(runtime) ||
            !installOrochiMpegFunctions(runtime) || !installOrochiAutoSave(runtime) || !installOrochiCheats(runtime) ||
            !installOrochiDrawDistance(runtime)) {
            std::cerr << "[Orochi] Could not bind native game adapters.\n";
            return 5;
        }
        // Liga os microprogramas do VU1 traduzidos para C++ (native_vu1.cpp): o
        // VU1 e o processador que transforma os modelos 3D em triangulos; rodar a
        // traducao e muito mais rapido do que interpretar instrucao por instrucao.
        installOrochiVu1Translations();
        // VIF1 DMA (VU1 microprograms and their GIF output) runs on its own
        // thread in parallel with the EE; OROCHI_VIF1_THREAD=0 keeps it inline.
        {
            const char *vif1Thread = std::getenv("OROCHI_VIF1_THREAD");
            const bool asyncVif1 = !vif1Thread || std::string(vif1Thread) != "0";
            runtime.enableAsyncVif1(asyncVif1);
            std::cout << "[Orochi:vif1] async=" << asyncVif1 << '\n';
        }
        // Diagnostico (OROCHI_WATCH): quem grava num endereco da memoria do jogo.
        installOrochiMemoryWatch(runtime);
        std::cout << "[Orochi] Entering recompiled PS2 code.\n";
        // O jogo roda aqui ate fechar a janela.
        runtime.run();
        // Diagnostico opcional: com OROCHI_CAPTURE_RAM=1, ao fechar, salva a
        // memoria do EE, scratchpad, registradores e o estado do IOP na pasta do
        // ELF, para investigar travamentos.
        if(std::getenv("OROCHI_CAPTURE_RAM")) {
            const auto directory=gameElf.parent_path();
            std::ofstream dump(directory/"ee-memory-after-stop.bin",std::ios::binary);
            dump.write(reinterpret_cast<const char *>(runtime.memory().getRDRAM()),PS2_RAM_SIZE);
            std::ofstream scratch(directory/"ee-scratchpad-after-stop.bin",std::ios::binary);
            scratch.write(reinterpret_cast<const char *>(runtime.memory().getScratchpad()),PS2_SCRATCHPAD_SIZE);
            std::ofstream context(directory/"ee-context-after-stop.txt");
            context << "pc=0x" << std::hex << runtime.cpu().pc << '\n';
            for(unsigned reg=0;reg<32;reg++) context << 'r' << std::dec << reg << "=0x" << std::hex
                << getRegU32(&runtime.cpu(),reg) << '\n';
            std::vector<uint8_t> iopRam(2*1024*1024);
            if(runtime.readIopMemory(0,iopRam.data(),iopRam.size())) {
                std::ofstream iopDump(directory/"iop-memory-after-stop.bin",std::ios::binary);
                iopDump.write(reinterpret_cast<const char *>(iopRam.data()),iopRam.size());
            }
            const auto iop=runtime.iopDebugSnapshot();
            std::ofstream iopState(directory/"iop-state-after-stop.txt");
            iopState << "cycles=" << iop.emulatorCycles << " instructions=" << iop.emulatorInstructions
                << " modules=" << iop.emulatorLoadedModules << " threads=" << iop.emulatorThreads
                << " rpcServers=" << iop.emulatorRpcServers << '\n';
            for(const auto &message:iop.diagnostics) iopState << message << '\n';
            for(const auto &service:iop.services) {
                iopState << "service=" << service.name << " active=" << service.active << '\n';
                for(const auto &metric:service.metrics)
                    iopState << "  " << metric.name << '=' << metric.value << '\n';
            }
            std::cout << "[Orochi:diagnostic] EE RAM captured after runtime stop\n";
        }
        std::cout << "[Orochi] Runtime stopped; inspect logs for guest errors.\n";
        runtime.gs().setRasterBackend(nullptr);
        // Matches upstream shutdown: some PS2 subsystems keep background threads.
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(0);
    } catch (const std::exception &error) {
        std::cerr << "[Orochi] Fatal exception: " << error.what() << '\n';
    } catch (...) {
        std::cerr << "[Orochi] Unknown fatal exception.\n";
    }
    std::cout.flush();
    std::cerr.flush();
    std::_Exit(1);
}
