#pragma once
// ==========================================================================
// CORPOS DE SOLDADO (vagas de corpo inteiro na tela)
// ==========================================================================
// Alem do limite por distancia (draw_distance.cpp), o jogo tem uma tabela
// fixa de 45 "corpos": sem um corpo livre, o soldado fica so com a barra de
// vida. Cada corpo e uma estrutura de 0x230 bytes mais seis blocos de
// trabalho (matrizes, pontos, lista de desenho), criados no comeco da fase.
// Aqui ficam as contas para criar corpos a mais: copiar um corpo que ainda
// nao foi usado e apontar a copia para os proprios blocos. Nada daqui chama o
// jogo, por isso --test-crowd confere tudo sem o disco.
#include <cstdint>
#include <cstring>

namespace OrochiBodies {
constexpr uint32_t bodySize=0x230u,tableCount=45u;
// Fields of a body: joints and spare matrices give the size of its blocks.
constexpr uint32_t jointsField=0x200u,matricesField=0x21Cu,idField=0x203u,flagsField=0x20Cu,motionField=0x1E8u;
constexpr uint8_t inUse=1u;
// A soldier's cloth points are the one size its body does not keep: 0x2F for all 45.
constexpr uint32_t clothPoints=0x2Fu;
// The hit marks of an attack have one bit per body, 64 with OrochiGamePatches::wideHitMarks.
// The game numbers its own bodies 0-60; the new ones go on from there.
constexpr uint32_t firstId=61u,idCount=64u;

struct Block { uint32_t field,bytes; };
constexpr uint32_t blockCount=6u;

inline uint32_t word(const uint8_t *ram,uint32_t address) { uint32_t v; std::memcpy(&v,ram+address,4); return v; }
inline void setWord(uint8_t *ram,uint32_t address,uint32_t v) { std::memcpy(ram+address,&v,4); }

inline void blocksOf(const uint8_t *ram,uint32_t body,Block (&blocks)[blockCount]) {
    const uint32_t joints=ram[body+jointsField],matrices=ram[body+matricesField];
    blocks[0]={0x1E0u,joints*64u+32u}; blocks[1]={0x1E4u,joints*64u+32u};
    blocks[2]={0x1F0u,joints*112u};    blocks[3]={0x1F4u,clothPoints*112u};
    blocks[4]={0x1F8u,joints*16u};     blocks[5]={0x218u,matrices*32u};
}

// bytesPerBody: quanto cada corpo novo ocupa (estrutura + blocos), ou 0 se
// este corpo nao serve de modelo (em uso, ou sem os seis blocos).
inline uint32_t bytesPerBody(const uint8_t *ram,uint32_t body) {
    if((ram[body+flagsField]&inUse) || word(ram,body+motionField)!=0u || !ram[body+jointsField] || !ram[body+matricesField]) return 0u;
    Block blocks[blockCount]; blocksOf(ram,body,blocks);
    uint32_t total=bodySize;
    for(const Block &block:blocks) {
        if(!word(ram,body+block.field)) return 0u;
        total+=(block.bytes+15u)&~15u;
    }
    return total;
}

// copyBody: copia o corpo-modelo para "to" (estrutura seguida dos blocos) e
// troca todo ponteiro que levava a um bloco do modelo pelo bloco da copia. Os
// ponteiros ficam na estrutura e na lista de juntas (+0x1F8: duas matrizes por
// junta). Dois corpos novos do jogo so diferem neles e no numero.
inline void copyBody(uint8_t *ram,uint32_t from,uint32_t to,uint8_t id) {
    Block blocks[blockCount]; blocksOf(ram,from,blocks);
    std::memcpy(ram+to,ram+from,bodySize);
    uint32_t source[blockCount],copy[blockCount],at=to+bodySize;
    for(uint32_t i=0;i<blockCount;++i) {
        source[i]=word(ram,from+blocks[i].field)&0x1FFFFFFu; copy[i]=at;
        std::memcpy(ram+at,ram+source[i],blocks[i].bytes);
        at+=(blocks[i].bytes+15u)&~15u;
    }
    const auto repoint=[&](uint32_t start,uint32_t bytes) {
        for(uint32_t place=start;place<start+bytes;place+=4u) {
            const uint32_t value=word(ram,place);
            for(uint32_t i=0;i<blockCount;++i)
                if(value>=source[i] && value<source[i]+blocks[i].bytes) { setWord(ram,place,value-source[i]+copy[i]); break; }
        }
    };
    repoint(to,bodySize);
    repoint(copy[4],blocks[4].bytes);
    ram[to+idField]=id;
}

// freeBody: o primeiro corpo livre entre os novos, ou 0.
inline uint32_t freeBody(const uint8_t *ram,uint32_t first,uint32_t count,uint32_t stride) {
    for(uint32_t i=0;i<count;++i)
        if(!(ram[first+i*stride+flagsField]&inUse)) return first+i*stride;
    return 0u;
}
}
