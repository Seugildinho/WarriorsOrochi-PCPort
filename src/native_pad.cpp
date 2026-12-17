// ==========================================================================
// LEITURA DO CONTROLE PELO JOGO
// ==========================================================================
// O teclado/controle do PC vira um controle de PS2 no runtime
// (vendor/PS2Recomp/ps2xRuntime/src/lib/ps2_pad.cpp: mapeamento de
// teclas, controles do Windows via raylib, e so le o controle com a
// janela em foco).
// Este arquivo corrige um detalhe da versao USA: a funcao de leitura do
// controle do jogo (scePadRead, em 0x18eb70) deve devolver 32 (bytes
// lidos), mas o stub generico devolve 1. Sem a correcao o jogo achava que
// a leitura falhou e ignorava os botoes.
#include "native_pad.h"
#include "ps2_runtime.h"
#include "runtime/ps2_memory.h"
#include "../vendor/PS2Recomp/ps2xRuntime/src/lib/Kernel/Stubs/Pad.h"
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <orochi_addresses.h>

namespace {
constexpr uint32_t orochiPadReadPc=OrochiAddr::padRead;
PS2Runtime::RecompiledFunction orochiPadReadOriginal{};

// readOrochiPad: substitui scePadRead (0x18eb70).
// Argumento a2 (registrador 6) = endereco onde gravar o pacote de 32 bytes.
//   1. Se esse endereco for invalido ou o pacote passar do fim da memoria,
//      retorna 0 (falha) sem gravar nada.
//   2. Chama a leitura original (preenche botoes e analogicos).
//   3. Se ela deu certo (1), troca o retorno para 32, que e o que o jogo
//      confere em 0x10416c. Porta desconectada continua 0.
void readOrochiPad(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    const auto address=getRegU32(ctx,6);
    auto *data=getMemPtr(ram,address);
    // The SDK writes a complete 32-byte packet. Reject spans that cross a
    // memory mapping or wrap around instead of letting the generic stub write.
    if(!data || address>0xffffffe0u || getMemPtr(ram,address+31)!=data+31) {
        setReturnS32(ctx,0);
        ctx->pc=getRegU32(ctx,31);
        return;
    }
    orochiPadReadOriginal(ram,ctx,runtime);
    // USA libpad returns the byte count, checked by the caller at 0x10416c.
    // Only a successful real read is converted; disconnected ports stay 0.
    if(getRegU32(ctx,2)==1u) setReturnS32(ctx,32);
}
}

// installOrochiPadFunctions: chamada por main.cpp; troca 0x18eb70 por
// readOrochiPad. Falha se a funcao original nao existir.
bool installOrochiPadFunctions(PS2Runtime &runtime) {
    const auto original=runtime.lookupFunction(orochiPadReadPc);
    if(!original || original==readOrochiPad) return false;
    orochiPadReadOriginal=original;
    return runtime.replaceFunction(orochiPadReadPc,readOrochiPad);
}

// runPadRegressionTests (--test-pad): confere retorno 32, que o pacote
// gravado e igual ao original, que o codigo real do jogo aceita o pacote,
// e que porta fechada / endereco no limite da RAM nao gravam nada.
int runPadRegressionTests() {
    auto ownedRuntime=std::make_unique<PS2Runtime>();
    auto &runtime=*ownedRuntime;
    if(!runtime.memory().initialize()) return 2;
    auto *ram=runtime.memory().getRDRAM();
    R5900Context context{};
    auto reg=[&](unsigned index,uint32_t value) {context.r[index]=_mm_set_epi64x(0,value);};
    ps2_stubs::scePadInit(ram,&context,&runtime);
    reg(4,0); reg(5,0); reg(6,0x4000);
    ps2_stubs::scePadPortOpen(ram,&context,&runtime);
    if(getRegU32(&context,2)!=1) return 3;
    ps2_stubs::setPadOverrideState(0xfff7u,11,22,33,44);
    reg(6,0x5000); reg(31,OrochiAddr::padCallerReturn);
    std::memset(ram+0x4fff,0xaa,34);
    runtime.lookupFunction(orochiPadReadPc)(ram,&context,&runtime);
    uint8_t baseline[32]; std::memcpy(baseline,ram+0x5000,32);
    const bool genericSuccess=getRegU32(&context,2)==1u;
    if(!installOrochiPadFunctions(runtime)) return 4;
    context.pc=orochiPadReadPc;
    runtime.lookupFunction(orochiPadReadPc)(ram,&context,&runtime);
    const bool packet=genericSuccess && getRegU32(&context,2)==32u &&
        !std::memcmp(baseline,ram+0x5000,32) && ram[0x4fff]==0xaa && ram[0x5020]==0xaa &&
        ram[0x5002]==0xf7 && ram[0x5003]==0xff && ram[0x5004]==33 && ram[0x5006]==11;
    std::cout << "[Pad regression] successful read returns 32 and preserves packet/guards: "
        << (packet?"PASS":"FAIL") << '\n';
    // Execute the actual recompiled caller's return-value check, without an ISO.
    context.pc=OrochiAddr::padCallerResume; reg(16,0x6000); reg(19,0); reg(29,0x9000);
    runtime.lookupFunction(OrochiAddr::padCaller)(ram,&context,&runtime);
    const bool caller=context.pc==OrochiAddr::padCallerAccepted;
    std::cout << "[Pad regression] original game caller accepts the packet: " << (caller?"PASS":"FAIL") << '\n';
    reg(4,1); reg(5,0); reg(6,0x5000); reg(31,OrochiAddr::padCallerReturn);
    std::memset(ram+0x5000,0xaa,32);
    runtime.lookupFunction(orochiPadReadPc)(ram,&context,&runtime);
    const bool closed=getRegU32(&context,2)==0u &&
        std::all_of(ram+0x5000,ram+0x5020,[](uint8_t byte){return byte==0xaa;});
    std::cout << "[Pad regression] unopened port stays a failed read without writes: " << (closed?"PASS":"FAIL") << '\n';
    reg(4,0); reg(6,PS2_RAM_SIZE-16);
    std::memset(ram+PS2_RAM_SIZE-16,0xaa,16);
    runtime.lookupFunction(orochiPadReadPc)(ram,&context,&runtime);
    const bool boundary=getRegU32(&context,2)==0u &&
        std::all_of(ram+PS2_RAM_SIZE-16,ram+PS2_RAM_SIZE,[](uint8_t byte){return byte==0xaa;});
    std::cout << "[Pad regression] packet crossing RAM boundary fails without writes: " << (boundary?"PASS":"FAIL") << '\n';
    ps2_stubs::clearPadOverrideState();
    return packet && caller && closed && boundary?0:1;
}
