// ==========================================================================
// DISTANCIA DE DESENHO DOS SOLDADOS ("Soldados desenhados" no Setup)
// ==========================================================================
// No jogo original, so os N personagens mais proximos sao desenhados de
// corpo inteiro; os outros aparecem so como barra de vida flutuando. Isso
// e o "pop-in" de soldados. Este arquivo aumenta esse N.
// Valor configurado: OROCHI_CROWD (Setup, aba Graficos). 51 = original.
//
// So o N maior nao basta: o jogo tem 45 "corpos" para soldados, e um grupo
// grande na frente da camera ja usa todos. Por isso, com a opcao ligada, cada
// fase ganha corpos a mais (soldier_bodies.h), feitos com a memoria que
// sobrou do proprio jogo depois que a fase carregou.
#include "draw_distance.h"
#include "game_patches.h"
#include "soldier_bodies.h"
#include "ps2_runtime.h"
#include "runtime/ps2_memory.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <orochi_addresses.h>

// Read every time the game sets the limit; tests change it in a running game.
// g_orochiCrowdTarget: quantos personagens o usuario quer (ex.: 100).
// Global e lida a cada chamada para que testes possam muda-la com o jogo
// rodando.
int32_t g_orochiCrowdTarget=0;

namespace {
// How many characters the game draws in full. Each frame it ranks the
// officers and soldiers on the field by distance (orochi_block_197648) and
// only the nearest N get a body; the rest show just their health bar until
// they come closer. FUN_001f2110 sets N in gp-0x7B2C: a per-stage value
// (at most 51), 30 with two players, 20 in one special mode. The ranking
// loop only compares against it, so a larger N needs no bigger tables; the
// pool holds 147 characters.
// Enderecos do jogo (da regiao do build, generated/orochi_addresses.h; USA entre parenteses):
//   limitPc      : funcao do jogo que define o limite N da fase (0x1f2110).
//   limitAddress : onde o limite fica na memoria (gp - 0x7B2C).
//   gameMaximum  : maior limite que o jogo usa (51).
//   poolSize     : quantos personagens a tabela comporta (147); nunca
//                  passamos disso.
constexpr uint32_t limitPc=OrochiAddr::drawLimit;
constexpr uint32_t gp=OrochiAddr::gp,limitAddress=gp+OrochiAddr::drawLimitOffset;
constexpr int32_t gameMaximum=51,poolSize=147;

// limitOriginal: a funcao original do jogo, chamada antes do nosso ajuste.
PS2Runtime::RecompiledFunction limitOriginal{},takeBodyOriginal{},createOriginal{},releaseOriginal{};

// The bodies added to the stage being played: one block of the game's memory.
struct { uint32_t block,first,count,stride; } extra{};
constexpr uint32_t characterSize=0x9C0u,characterBody=0x14Cu;
// Left for the game. A battle asks for no memory once its stage is loaded
// (measured), so this only covers what was not seen.
constexpr uint32_t memoryReserve=384u*1024u;

void setReg(R5900Context *ctx,int reg,uint32_t value) { ctx->r[reg]=_mm_set_epi64x(0,static_cast<int32_t>(value)); }

// callGame: chama uma funcao do jogo ate o fim, com uma copia dos
// registradores. O codigo gerado pode parar no meio de uma chamada para dar a
// vez a outra tarefa; aqui ele continua de onde parou. "first" e a funcao
// original quando "pc" ja foi trocada por uma nossa.
uint32_t callGame(uint8_t *ram,const R5900Context *ctx,PS2Runtime *runtime,uint32_t pc,uint32_t a0,uint32_t a1=0u,
                  PS2Runtime::RecompiledFunction first=nullptr) {
    R5900Context call=*ctx;
    const uint32_t back=getRegU32(ctx,31);
    setReg(&call,4,a0); setReg(&call,5,a1); call.pc=pc;
    for(int turns=0;call.pc!=back;++turns) {
        const auto function=turns==0 && first?first:runtime->lookupFunction(call.pc);
        if(!function || turns>1000000) { std::cerr << "[Orochi:draw] game function 0x" << std::hex << pc << std::dec << " did not return\n"; return 0u; }
        function(ram,&call,runtime);
    }
    return getRegU32(&call,2);
}

// addBodies: chamada quando a fase acabou de carregar. Usa como modelo o
// ultimo corpo da tabela, que ainda nao foi usado.
void addBodies(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    if(extra.block || g_orochiCrowdTarget<=gameMaximum) return;
    const uint32_t model=OrochiAddr::soldierBodies+(OrochiBodies::tableCount-1u)*OrochiBodies::bodySize;
    const uint32_t stride=OrochiBodies::bytesPerBody(ram,model);
    const uint32_t left=OrochiBodies::word(ram,OrochiAddr::gameMemoryFree);
    if(!stride || left<=memoryReserve) { std::cout << "[Orochi:draw] no room for more soldier bodies (" << left/1024u << " KB left)\n"; return; }
    uint32_t count=std::min(uint32_t(g_orochiCrowdTarget-gameMaximum),(left-memoryReserve)/stride);
    if(!count) return;
    const uint32_t block=callGame(ram,ctx,runtime,OrochiAddr::gameAlloc,64u,count*stride);
    if(!block) { std::cout << "[Orochi:draw] the game had no block of " << count*stride/1024u << " KB\n"; return; }
    extra={block,block&0x1FFFFFFu,count,stride};
    for(uint32_t i=0;i<count;++i)
        OrochiBodies::copyBody(ram,model,extra.first+i*stride,uint8_t((OrochiBodies::firstId+i)%OrochiBodies::idCount));
    std::cout << "[Orochi:draw] " << count << " more soldier bodies in this stage (" << count*stride/1024u << " of " << left/1024u << " KB)\n";
}

// takeBody: o jogo pede um corpo livre. Primeiro os dele, depois os novos, so
// para os personagens da batalha: os atores das cenas tambem pedem aqui, e nao
// ha como saber se largam o corpo antes da fase devolver a memoria.
void takeBody(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    const uint32_t back=getRegU32(ctx,31);
    takeBodyOriginal(ram,ctx,runtime);
    if(ctx->pc!=back || getRegU32(ctx,2)!=0u || !extra.count || back==OrochiAddr::sceneBodyReturn) return;
    setReg(ctx,2,OrochiBodies::freeBody(ram,extra.first,extra.count,extra.stride));
}

// createBodies: comeco de fase. O que restou da anterior nao vale mais.
void createBodies(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    extra={};
    createOriginal(ram,ctx,runtime);
}

// releaseBodies: fim de fase. Devolve a memoria antes do jogo devolver a dele,
// e nenhum personagem continua apontando para ela.
void releaseBodies(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    if(extra.block) {
        for(uint32_t i=0;i<uint32_t(poolSize);++i) {
            const uint32_t field=OrochiAddr::characters+i*characterSize+characterBody,body=OrochiBodies::word(ram,field);
            if(body>=extra.first && body<extra.first+extra.count*extra.stride) OrochiBodies::setWord(ram,field,0u);
        }
        callGame(ram,ctx,runtime,OrochiAddr::gameFree,extra.block);
        extra={};
    }
    releaseOriginal(ram,ctx,runtime);
}

// setLimit: substitui a funcao 0x1f2110 do jogo.
//   1. Roda a original (ela grava o limite da fase).
//   2. Le esse limite e aumenta NA MESMA PROPORCAO:
//        novo = limite * alvo / 51, no maximo 147.
//   3. So grava se o novo valor for maior (nunca reduz).
// Exemplos com alvo 100: fase com 51 -> 100; dois jogadores (30) -> 58;
// fase com 40 -> 78. Com alvo 147: 51 -> 147.
void setLimit(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    // To the end, even if it is interrupted: what comes next reads its result.
    callGame(ram,ctx,runtime,limitPc,0u,0u,limitOriginal);
    int32_t limit;
    std::memcpy(&limit,ram+limitAddress,4);
    // Scale the stage's own value, so busier stages stay busier.
    const int32_t raised=std::min(poolSize,limit*g_orochiCrowdTarget/gameMaximum);
    if(raised>limit) std::memcpy(ram+limitAddress,&raised,4);
    addBodies(ram,ctx,runtime);
    ctx->pc=getRegU32(ctx,31);
}
}

// installOrochiDrawDistance: chamada por main.cpp. Sem OROCHI_CROWD, ou com
// valor ate 51, nao muda nada (comportamento original) e retorna true.
// Acima de 51, troca a funcao 0x1f2110 por setLimit. Retorna false so se a
// funcao original nao existir no codigo gerado.
bool installOrochiDrawDistance(PS2Runtime &runtime) {
    const char *value=std::getenv("OROCHI_CROWD");
    if(!value) return true;
    g_orochiCrowdTarget=std::clamp(std::atoi(value),0,poolSize);
    if(g_orochiCrowdTarget<=gameMaximum) return true;
    std::cout << "[Orochi:draw] characters drawn in full: up to " << g_orochiCrowdTarget << " (game: " << gameMaximum << ")\n";
    OrochiGamePatches::wideHitMarks=true;
    limitOriginal=runtime.lookupFunction(limitPc);
    takeBodyOriginal=runtime.lookupFunction(OrochiAddr::soldierBodyTake);
    createOriginal=runtime.lookupFunction(OrochiAddr::stageBodiesCreate);
    releaseOriginal=runtime.lookupFunction(OrochiAddr::stageBodiesRelease);
    return limitOriginal && takeBodyOriginal && createOriginal && releaseOriginal &&
        runtime.hasFunction(OrochiAddr::gameAlloc) && runtime.hasFunction(OrochiAddr::gameFree) &&
        runtime.replaceFunction(limitPc,setLimit) && runtime.replaceFunction(OrochiAddr::soldierBodyTake,takeBody) &&
        runtime.replaceFunction(OrochiAddr::stageBodiesCreate,createBodies) && runtime.replaceFunction(OrochiAddr::stageBodiesRelease,releaseBodies);
}
