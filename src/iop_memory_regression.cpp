#include "../vendor/PS2Recomp/ps2xIOP/src/emulator/core/iop_memory.h"
#include "../vendor/PS2Recomp/ps2xIOP/src/emulator/core/iop_cpu.h"
#include "../vendor/PS2Recomp/ps2xIOP/src/emulator/imports/iop_sysmem.h"
#include "../vendor/PS2Recomp/ps2xIOP/src/emulator/imports/iop_heaplib.h"
#include "../vendor/PS2Recomp/ps2xIOP/src/emulator/core/iop_kernel.h"
#include "../vendor/PS2Recomp/ps2xIOP/tests/iop_compat_test_support.h"
#include <chrono>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <memory>
#include <random>

namespace {
using namespace ps2x::iop::detail;

bool sameCpu(const IopCpuState &a,const IopCpuState &b) {
    return a.gpr==b.gpr && a.hi==b.hi && a.lo==b.lo && a.pc==b.pc && a.cop0==b.cop0 &&
        a.pendingLoad==b.pendingLoad && (!a.pendingLoad || (a.pendingLoadReg==b.pendingLoadReg && a.pendingLoadValue==b.pendingLoadValue)) &&
        a.branchPending==b.branchPending && (!a.branchPending || a.branchTarget==b.branchTarget) &&
        a.stopped==b.stopped && a.yielded==b.yielded && a.exception==b.exception;
}

// Random programs, one processor in bursts and another instruction by instruction:
// registers, memory and ownership marks must agree after every burst.
bool burstsMatchSingleSteps(uint64_t &instructions,double &singleNs,double &burstNs) {
    static constexpr uint32_t kFunctions[]={0,2,3,4,6,7,8,9,0x10,0x11,0x12,0x13,0x18,0x19,0x1a,0x1b,0x20,0x21,0x21,0x22,0x23,0x24,0x25,0x26,0x27,0x2a,0x2b,0x0c,0x3f};
    static constexpr uint32_t kOpcodes[]={0,0,0,0,1,2,3,4,5,6,7,8,9,9,9,0xa,0xb,0xc,0xd,0xe,0xf,0x10,0x20,0x21,0x22,0x23,0x23,0x24,0x25,0x26,0x28,0x29,0x2a,0x2b,0x2b,0x2e,0x33};
    std::mt19937 random(20261223u);
    auto single=std::make_unique<IopMemory>(),burst=std::make_unique<IopMemory>();
    instructions=0;
    for(unsigned program=0;program<48;++program) {
        // Code all over RAM, so that random jumps land on more of it.
        for(uint32_t at=0;at<IopMemory::RamSize;at+=4) {
            const uint32_t opcode=kOpcodes[random()%std::size(kOpcodes)],noise=random();
            uint32_t word=(opcode<<26)|(noise&0x03ffffffu);
            if(opcode==0) word=(noise&0x03ffffc0u)|kFunctions[(noise>>27)%std::size(kFunctions)];
            else if(opcode==2 || opcode==3) word=(opcode<<26)|(noise%(IopMemory::RamSize/4));
            else if(opcode==1) word=(opcode<<26)|(noise&0x03e0ffffu)|((noise>>26&1u)<<16)|((noise>>27&1u)<<20);
            if((noise>>24)==0x55u) word=0x03e00008u;
            if((noise>>24)==0x56u) word=0x24000000u|(noise&0xffffu);
            std::memcpy(single->ramBytes()+at,&word,4);
        }
        std::memcpy(burst->ramBytes(),single->ramBytes(),IopMemory::RamSize);
        IopCpuCore one(*single),many(*burst);
        IopCpuState a{},b{};
        const auto restart=[&] {
            a={};
            for(auto &value:a.gpr) value=(random()&3u)?random()%IopMemory::RamSize&~((random()&1u)?3u:0u):random();
            a.gpr[0]=0; a.pc=random()%IopMemory::RamSize&~3u;
            b=a;
        };
        restart();
        for(unsigned round=0;round<20000;++round) {
            const uint32_t limit=1u+random()%97u;
            uint32_t ran=many.executeBurst(b,limit);
            if(ran>limit) return false;
            if(ran==0) { (void)many.executeInstruction(b); ran=1; }
            for(uint32_t i=0;i<ran;++i) (void)one.executeInstruction(a);
            instructions+=ran;
            if(!sameCpu(a,b)) {
                std::printf("[IOP memory regression] burst differs at pc 0x%x / 0x%x (program %u round %u)\n",a.pc,b.pc,program,round);
                return false;
            }
            if((a.pc&0x1fffffffu)>=IopMemory::RamSize || (a.pc&3u) || (round&255u)==0) restart();
        }
        if(std::memcmp(single->ramBytes(),burst->ramBytes(),IopMemory::RamSize)!=0 ||
           std::memcmp(single->ownedBytes(),burst->ownedBytes(),IopMemory::RamSize)!=0) return false;
    }
    // A loop like the sound driver's: loads, adds, a store and a branch.
    const uint32_t loop[]={0x8c880000u,0x24840004u,0x25080001u,0xac88fffcu,0x24a5ffffu,0x14a0fffau,0x00000000u,0x0000000cu}; // ends at a syscall
    using Clock=std::chrono::steady_clock;
    double times[2]{};
    for(int mode=0;mode<2;++mode) {
        IopCpuCore core(*single);
        std::memcpy(single->ramBytes()+0x1000,loop,sizeof(loop));
        uint64_t count=0;
        const auto start=Clock::now();
        for(unsigned repeat=0;repeat<60;++repeat) {
            IopCpuState cpu{}; cpu.pc=0x1000; cpu.gpr[4]=0x20000; cpu.gpr[5]=5000;
            while(cpu.pc!=0x1000+sizeof(loop)-4) {
                const uint32_t ran=mode?core.executeBurst(cpu,256):0;
                if(ran==0) (void)core.executeInstruction(cpu);
                count+=ran?ran:1;
            }
        }
        times[mode]=double(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count())/double(count);
    }
    singleNs=times[0]; burstNs=times[1];
    return true;
}
}

int runIopMemoryRegressionTests() {
    uint64_t instructions=0; double singleNs=0,burstNs=0;
    const bool bursts=burstsMatchSingleSteps(instructions,singleNs,burstNs);
    std::printf("[IOP memory regression] %llu random instructions in bursts match one by one: %s (%.1f -> %.1f ns each)\n",
        static_cast<unsigned long long>(instructions),bursts?"PASS":"FAIL",singleNs,burstNs);
    using ps2x::iop::detail::IopMemory;
    IopMemory memory;
    const auto base=IopMemory::HeapBase, limit=IopMemory::HeapLimit, capacity=limit-base;
    bool reused=true;
    // The original music driver requests 0x52000 bytes for its 161-sector ring
    // buffer. Repeated scene changes must not consume already freed space.
    for(unsigned round=0;round<100;round++) {
        const auto buffer=memory.allocate(0x52000);
        reused &= buffer==base;
        if(!buffer || !memory.freeAllocation(buffer)) {reused=false;break;}
    }
    const auto fixed=memory.allocate(0x10000,16,base+0x20000);
    const bool fragmented=fixed==base+0x20000 && memory.maxFreeMemory()==capacity-0x30000 &&
        memory.totalFreeMemory()==capacity-0x10000;
    const auto hole=memory.allocate(0x18000);
    const bool filled=hole==base && memory.maxFreeMemory()==capacity-0x30000 &&
        memory.totalFreeMemory()==capacity-0x28000;
    const bool guarded=memory.allocate(0x20000,16,base+0x18000)==0 &&
        memory.allocate(0xffffffff)==0 && memory.allocate(16,3,0xfffffff0)==0 &&
        memory.allocate(16,24)==0;
    const bool released=memory.freeAllocation(fixed) && memory.freeAllocation(hole) &&
        !memory.freeAllocation(hole) && memory.maxFreeMemory()==capacity && memory.totalFreeMemory()==capacity;
    const auto aligned=memory.allocate(17,64);
    const auto aligned2=memory.allocate(17,64);
    const bool alignment=aligned==base && aligned2==base+64 && memory.ownsRamRange(aligned2,32) &&
        !memory.ownsRamRange(aligned2,33);
    std::cout << "[IOP memory regression] 100 music-buffer allocation/free cycles reuse space: " << (reused?"PASS":"FAIL") << '\n';
    std::cout << "[IOP memory regression] fragmented heap reports largest and total free bytes: " << (fragmented && filled && released?"PASS":"FAIL") << '\n';
    std::cout << "[IOP memory regression] fixed blocks, overflow, overlap, alignment and ownership: " << (guarded && alignment?"PASS":"FAIL") << '\n';
    // Exercise the public sysmem import, not merely the allocator helper.
    // FIRST and LAST must occupy opposite ends of real IOP RAM, in 256-byte units.
    using namespace ps2x::iop::detail;
    IopMemory sysMemory;
    iop_test::Host host;
    IopSysmem sysmem(host,sysMemory);
    IopCpuState cpu{};
    auto request=[&](uint32_t mode,uint32_t bytes,uint32_t address=0) {
        cpu.gpr[4]=mode;cpu.gpr[5]=bytes;cpu.gpr[6]=address;
        if(!sysmem.dispatchImport(4,cpu)) return uint32_t(0);
        return cpu.gpr[2];
    };
    const auto first=request(0,0x101),last=request(1,0x101);
    const bool oppositeEnds=first==base && last==limit-0x200 &&
        sysMemory.allocationContaining(first)->size==0x200 &&
        sysMemory.allocationContaining(last)->size==0x200;
    const auto fixedAt=base+0x50000;
    const auto fixedBlock=request(2,0x101,fixedAt);
    const auto spaceBeforeInvalid=sysMemory.totalFreeMemory();
    const bool invalidRejected=request(3,16)==0 && request(0,0)==0 &&
        request(1,0xffffffff)==0 && request(2,256,fixedAt+1)==0 &&
        request(2,0x200,fixedAt)==0 && sysMemory.totalFreeMemory()==spaceBeforeInvalid;
    const bool fixedUnits=fixedBlock==fixedAt && sysMemory.allocationContaining(fixedAt)->size==0x200;
    sysMemory.write32(first,0x12345678);sysMemory.write32(last,0x87654321);
    // The highest fitting gap is below an occupied high block; reusing a freed
    // high gap must not damage either live end or an unrelated fixed module.
    const auto high=request(1,0x1000),lowerHigh=request(1,0x1000);
    const bool freeHigh=sysMemory.freeAllocation(high);
    const auto highAgain=request(1,0x1000);
    const bool lastReuse=freeHigh && high==limit-0x1200 && lowerHigh==limit-0x2200 &&
        highAgain==high && sysMemory.read32(first)==0x12345678 && sysMemory.read32(last)==0x87654321;
    std::cout << "[IOP memory regression] sysmem FIRST/LAST use opposite ends and 256-byte blocks: "
        << (oppositeEnds?"PASS":"FAIL") << '\n';
    std::cout << "[IOP memory regression] sysmem ADDRESS, invalid modes/sizes and high-gap reuse: "
        << (fixedUnits && invalidRejected && lastReuse?"PASS":"FAIL") << '\n';
    // Each movie creates a heap with one 80-sector stream chunk and deletes the
    // heap without FreeHeapMemory. The third cycle used to starve the 0x52000
    // music buffer requested when a stage loads after the story scene.
    IopMemory heapMemory;
    IopHeaplib heaplib(heapMemory);
    auto heapCall=[&](uint16_t ordinal,uint32_t a0,uint32_t a1=0) {
        cpu.gpr[4]=a0;cpu.gpr[5]=a1;
        if(!heaplib.dispatchImport(ordinal,cpu)) return uint32_t(0xffffffffu);
        return cpu.gpr[2];
    };
    bool heapReleased=true;
    for(unsigned movie=0;movie<3;movie++) {
        const auto heap=heapCall(4,0x28000);
        const auto chunk=heapCall(6,heap,0x28000);
        heapReleased &= heap!=0 && chunk!=0 && heapCall(5,heap)==0 &&
            heapMemory.totalFreeMemory()==capacity;
    }
    const auto music=heapMemory.allocate(0x52000);
    const auto keep=heapMemory.allocate(0x100);
    const auto heap=heapCall(4,0x1000);
    const auto chunk=heapCall(6,heap,0x200);
    // A chunk already returned by FreeHeapMemory must not be freed again by
    // DeleteHeap, even after its address is reused by an unrelated block.
    const bool chunkFreed=heapCall(7,heap,chunk)==0;
    const auto reuse=heapMemory.allocate(0x200);
    const bool noDoubleFree=chunkFreed && reuse==chunk && heapCall(5,heap)==0 &&
        heapMemory.allocationContaining(reuse) && heapMemory.allocationContaining(keep);
    std::cout << "[IOP memory regression] heaplib DeleteHeap releases undeleted chunks; music buffer fits after 3 movies: "
        << (heapReleased && music!=0 && noDoubleFree?"PASS":"FAIL") << '\n';
    // The sound driver's own wait: GetSystemTimeLow until 200 us went by, 1000 turns at
    // most. Without it $v0 kept a leftover, the wait after keying a voice on ended at once,
    // and the task that looks for ended voices silenced about 1 battle line in 15.
    IopMemory clockMemory;
    IopKernel kernel(clockMemory);
    const auto scratch=clockMemory.allocate(16);
    auto waited=[&](uint64_t start,uint32_t leftover) {
        IopCpuState wait{};
        uint64_t now=start;
        auto timeLow=[&] { wait.gpr[2]=leftover; return kernel.dispatchThreadImport(43,wait,now) ? wait.gpr[2] : leftover; };
        const uint32_t from=timeLow();
        for(unsigned turn=0;turn<1000;++turn) {
            now+=22;
            clockMemory.write32(scratch,timeLow()-from);clockMemory.write32(scratch+4,0);
            wait.gpr[4]=scratch;wait.gpr[5]=0;wait.gpr[6]=scratch+8;
            if(!kernel.dispatchThreadImport(40,wait,now)) return uint64_t(0);
            if(clockMemory.read32(scratch+8)>200) break;
        }
        return now-start;
    };
    const auto near200=[](uint64_t cycles) { return cycles>=7373 && cycles<7500; }; // 36.864 MHz
    const bool clockLow=near200(waited(1000,0x8a788)) && near200(waited(0xfffff000ull,1)) &&
        near200(waited(5889702742ull,0));
    std::cout << "[IOP memory regression] GetSystemTimeLow times the sound driver's 200 us wait, also across the 32-bit wrap: "
        << (clockLow?"PASS":"FAIL") << '\n';
    return clockLow && bursts && reused && fragmented && filled && guarded && released && alignment &&
        oppositeEnds && fixedUnits && invalidRejected && lastReuse &&
        heapReleased && music!=0 && noDoubleFree?0:1;
}
