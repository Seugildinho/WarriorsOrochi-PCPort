// Os atalhos de acesso a memoria (patch 0088) dao o mesmo resultado que o caminho
// geral, em todos os enderecos da memoria rapida (scratchpad) e tamanhos?
#include "memory_path_regression.h"
#include "ps2_runtime.h"
#include "runtime/ps2_address.h"
#include "runtime/ps2_memory.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>

namespace {
// Ps2IsSpecialAddress as it was: every range, one by one.
bool specialByRanges(uint32_t address) {
    if(Ps2IsKseg23Address(address)) return true;
    return Ps2IsPhysicalSpecialAddress(Ps2PhysicalAddress(address));
}

struct Memory {
    std::unique_ptr<PS2Runtime> runtime=std::make_unique<PS2Runtime>();
    R5900Context context{};
    std::vector<uint8_t> pattern=std::vector<uint8_t>(PS2_SCRATCHPAD_SIZE);
    uint8_t *ram() { return runtime->memory().getRDRAM(); }
    uint8_t *scratch() { return runtime->memory().getScratchpad(); }
    void refill() { std::memcpy(scratch(),pattern.data(),pattern.size()); }
};

// One size: `load`/`store` go through the runtime, `read`/`write` through the general path.
template<typename T,typename Load,typename Store,typename Read,typename Write>
bool sameEverywhere(Memory &m,Load load,Store store,Read read,Write write) {
    std::vector<uint8_t> after(PS2_SCRATCHPAD_SIZE);
    for(uint32_t offset=0;offset<PS2_SCRATCHPAD_SIZE;offset+=sizeof(T)) {
        const uint32_t address=PS2_SCRATCHPAD_BASE+offset;
        m.refill();
        const T loaded=load(address),expected=read(address);
        if(std::memcmp(&loaded,&expected,sizeof(T))!=0) return false;
        T value;
        std::memset(&value,int(0x5au^(offset>>4)),sizeof(T));
        store(address,value);
        std::memcpy(after.data(),m.scratch(),after.size());
        m.refill();
        write(address,value);
        if(std::memcmp(after.data(),m.scratch(),after.size())!=0) return false;
    }
    return true;
}
}

int runMemoryPathRegressionTests() {
    bool ranges=true;
    for(uint64_t page=0;page<0x100000u;++page)
        for(const uint32_t offset:{0u,1u,0x7ffu,0xffcu,0xfffu}) {
            const uint32_t address=uint32_t(page<<12)|offset;
            ranges&=Ps2IsSpecialAddress(address)==specialByRanges(address);
        }
    std::cout << "[Memory regression] special addresses recognised as before: " << (ranges?"PASS":"FAIL") << '\n';

    Memory m;
    if(!m.runtime->memory().initialize()) return 2;
    for(size_t i=0;i<m.pattern.size();++i) m.pattern[i]=uint8_t(i*31u+(i>>8)*7u+3u);
    auto &runtime=*m.runtime; auto &memory=runtime.memory(); auto *ram=m.ram(); auto *context=&m.context;
#define SAME(T,bits) sameEverywhere<T>(m,[&](uint32_t a){return runtime.Load##bits(ram,context,a);}, \
        [&](uint32_t a,T v){runtime.Store##bits(ram,context,a,v);},[&](uint32_t a){return memory.read##bits(a);}, \
        [&](uint32_t a,T v){memory.write##bits(a,v);})
    const bool sizes=SAME(uint8_t,8) && SAME(uint16_t,16) && SAME(uint32_t,32) && SAME(uint64_t,64) && SAME(__m128i,128);
#undef SAME
    std::cout << "[Memory regression] scratchpad loads and stores match the general path: " << (sizes?"PASS":"FAIL") << '\n';

    // The neighbours and misaligned accesses must not take the shortcut: the
    // general path refuses them, and nothing may be written past the end.
    m.refill();
    std::memset(ram,0,64);
    runtime.Store32(ram,context,PS2_SCRATCHPAD_BASE+2u,0xffffffffu);
    runtime.Store128(ram,context,PS2_SCRATCHPAD_BASE+8u,_mm_set1_epi8(-1));
    runtime.Store32(ram,context,PS2_SCRATCHPAD_BASE-4u,0xffffffffu);
    runtime.Store32(ram,context,PS2_SCRATCHPAD_BASE+PS2_SCRATCHPAD_SIZE,0xffffffffu);
    const bool edges=std::memcmp(m.scratch(),m.pattern.data(),m.pattern.size())==0;
    std::cout << "[Memory regression] misaligned and outside accesses leave the scratchpad alone: " << (edges?"PASS":"FAIL") << '\n';

    // Cost of a 32-bit store, as before (general path and the DMA question under its lock) and now.
    using Clock=std::chrono::steady_clock;
    constexpr uint32_t kStores=4000000u;
    const auto start=Clock::now();
    for(uint32_t i=0;i<kStores;++i) {
        try { memory.write32(PS2_SCRATCHPAD_BASE+(i&0xfffu)*4u,i); (void)memory.consumeCompletedDmacCauses(); } catch(const std::exception &) {}
    }
    const auto middle=Clock::now();
    for(uint32_t i=0;i<kStores;++i) runtime.Store32(ram,context,PS2_SCRATCHPAD_BASE+(i&0xfffu)*4u,i);
    const auto end=Clock::now();
    const auto nanoseconds=[](auto d){return double(std::chrono::duration_cast<std::chrono::nanoseconds>(d).count())/kStores;};
    std::printf("[Memory regression] 32-bit scratchpad store: %.1f ns before, %.1f ns now\n",nanoseconds(middle-start),nanoseconds(end-middle));
    return ranges && sizes && edges?0:1;
}
