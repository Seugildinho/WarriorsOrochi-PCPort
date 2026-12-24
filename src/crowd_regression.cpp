// Corpos de soldado a mais: a copia de um corpo so pode apontar para os proprios blocos.
#include "crowd_regression.h"
#include "soldier_bodies.h"
#include <cstdio>
#include <vector>

int runCrowdRegressionTests() {
    using namespace OrochiBodies;
    bool passed=true;
    const auto check=[&](const char *name,bool good) { passed&=good; std::printf("[Crowd regression] %-52s %s\n",name,good?"PASS":"FAIL"); };
    std::vector<uint8_t> memory(0x80000); uint8_t *ram=memory.data();
    for(size_t i=0;i<memory.size();++i) ram[i]=uint8_t(i*31u+(i>>8));
    // A body as the start of a stage leaves it (sizes read in a battle: 79 joints, 50 matrices).
    const uint32_t model=0x1000u; std::memset(ram+model,0,bodySize);
    ram[model+jointsField]=0x4F; ram[model+matricesField]=0x32; ram[model+idField]=56;
    Block blocks[blockCount]; blocksOf(ram,model,blocks);
    uint32_t at=0x2000u,expected=bodySize;
    for(const Block &block:blocks) { setWord(ram,model+block.field,at); at+=((block.bytes+15u)&~15u)+0x20u; expected+=(block.bytes+15u)&~15u; }
    setWord(ram,model+0x208u,word(ram,model+0x1F0u)+0x40u); // a pointer into the middle of a block
    setWord(ram,model+0x204u,0x31F650u);                    // and one that is not the body's own
    const uint32_t joints=word(ram,model+0x1F8u);           // two matrices for each joint
    for(uint32_t i=0;i<0x4Fu;++i) { setWord(ram,joints+i*16u,word(ram,model+0x1E0u)+16u+i*64u); setWord(ram,joints+i*16u+4u,word(ram,model+0x1E4u)+16u+i*64u); }
    const uint32_t stride=bytesPerBody(ram,model);
    check("size of a body and its six blocks",stride==expected && stride==27712u);
    const std::vector<uint8_t> before(memory.begin(),memory.begin()+0x20000);
    const uint32_t first=0x20000u,count=5u;
    for(uint32_t i=0;i<count;++i) copyBody(ram,model,first+i*stride,uint8_t((firstId+i)%idCount));
    check("the model and the memory before the copies untouched",std::memcmp(before.data(),ram,before.size())==0);
    bool own=true,same=true,ids=true;
    for(uint32_t i=0;i<count;++i) {
        const uint32_t body=first+i*stride; uint32_t next=body+bodySize;
        for(const Block &block:blocks) {
            own&=word(ram,body+block.field)==next;
            if(block.field!=0x1F8u) same&=std::memcmp(ram+next,ram+word(ram,model+block.field),block.bytes)==0;
            else for(uint32_t j=0;j<0x4Fu;++j)
                own&=word(ram,next+j*16u)==word(ram,body+0x1E0u)+16u+j*64u && word(ram,next+j*16u+4u)==word(ram,body+0x1E4u)+16u+j*64u &&
                    word(ram,next+j*16u+8u)==word(ram,joints+j*16u+8u);
            next+=(block.bytes+15u)&~15u;
        }
        own&=next==body+stride && word(ram,body+0x208u)==word(ram,body+0x1F0u)+0x40u && word(ram,body+0x204u)==0x31F650u;
        ids&=ram[body+idField]==(i<3u?61u+i:i-3u);
    }
    check("each copy points to its own blocks",own); check("with the model's content",same); check("numbers 61, 62, 63, 0, 1",ids);
    bool order=true;
    for(uint32_t i=0;i<count;++i) { const uint32_t body=freeBody(ram,first,count,stride); order&=body==first+i*stride; ram[body+flagsField]|=inUse; }
    order&=freeBody(ram,first,count,stride)==0u; ram[first+2u*stride+flagsField]&=uint8_t(~inUse); order&=freeBody(ram,first,count,stride)==first+2u*stride;
    check("handed out in order, none when full, reused when free",order);
    ram[model+flagsField]|=inUse; bool refused=bytesPerBody(ram,model)==0u; ram[model+flagsField]&=uint8_t(~inUse);
    setWord(ram,model+0x1F8u,0u); refused&=bytesPerBody(ram,model)==0u;
    check("a body in use or without blocks is no model",refused);
    return passed?0:1;
}
