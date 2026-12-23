#include "native_sif.h"
#include "ps2_runtime.h"
#include "runtime/ps2_memory.h"
#include "runtime/ee_scheduler.h"
#include "../vendor/PS2Recomp/ps2xRuntime/src/lib/Kernel/Stubs/SIF.h"
#include "../vendor/PS2Recomp/ps2xRuntime/src/lib/Kernel/Syscalls/RPC.h"
#include <array>
#include <algorithm>
#include <cstring>
#include <iostream>
#include <memory>
#include <vector>
#include <orochi_addresses.h>

namespace {
constexpr uint32_t commandData=OrochiAddr::sifCommandData,softwareRegs=OrochiAddr::sifSoftwareRegs;
// sceSifFreeIopHeap (wrapper) and sceSifFreeSysMemory (USA 0x13f100, 0x13f088).
constexpr uint32_t freeIopHeapPc=OrochiAddr::sifFreeIopHeap,freeSysMemoryPc=OrochiAddr::sifFreeSysMemory;
PS2Runtime::RecompiledFunction originalInitCmd{},originalInitRpc{},originalSetSregHandler{};
// sceSifAllocIopHeap (0x13ef98) is a native stub that allocates from the
// emulated IOP heap, but the matching frees stayed as the original SIF RPC
// client, which never returns memory to that allocator. Each movie leaked its
// 0x28010-byte stream buffer until the 0x52000 stage music buffer no longer fit.
void freeIopHeap(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    ctx->pc=getRegU32(ctx,31);
    ps2_stubs::sceSifFreeIopHeap(ram,ctx,runtime);
}
void freeSysMemory(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    ctx->pc=getRegU32(ctx,31);
    ps2_stubs::sceSifFreeSysMemory(ram,ctx,runtime);
}
unsigned packetLogs{};
std::array<uint32_t,32> lastRegisterValues{};
std::array<bool,32> seenRegisters{};
void observeSetSreg(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    const auto packet=getRegU32(ctx,4);
    const auto index=runtime->memory().read32(packet+16),value=runtime->memory().read32(packet+20);
    originalSetSregHandler(ram,ctx,runtime);
    // Keep the initial packets and later state changes visible. Periodic zero
    // reports otherwise consume the log budget before a music request occurs.
    if(index<32 && (packetLogs<16 || !seenRegisters[index] || lastRegisterValues[index]!=value)) {
        ++packetLogs;
        std::cout << "[Orochi:sif-sreg] index=" << index << " received=0x" << std::hex << value
            << " guest=0x" << runtime->memory().read32(softwareRegs+index*4) << std::dec << '\n';
    }
    if(index<32) {seenRegisters[index]=true;lastRegisterValues[index]=value;}
}
void initializeCommands(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    originalInitCmd(ram,ctx,runtime);
    ensureOrochiSifCommandHandlers(*runtime);
}
void initializeRpc(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    originalInitRpc(ram,ctx,runtime);
    ensureOrochiSifCommandHandlers(*runtime);
}
unsigned testMainCalls{};
bool testReaderPassed{};
void sifTestMain(uint8_t *ram,R5900Context *ctx,PS2Runtime *runtime) {
    if(runtime->memory().read32(softwareRegs+24*4)==1) {
        // Exercise the game's actual sound-status reader and its GetSreg call.
        R5900Context reader{};reader.pc=OrochiAddr::sifStatusReader;
        reader.r[28]=_mm_set_epi64x(0,OrochiAddr::gp);
        reader.r[29]=_mm_set_epi64x(0,0x9000);
        reader.r[31]=_mm_set_epi64x(0,0x100104);
        runtime->lookupFunction(reader.pc)(ram,&reader,runtime);
        testReaderPassed=getRegU32(&reader,2)==1 && reader.pc==0x100104;
        ctx->pc=0;runtime->requestStop();return;
    }
    if(++testMainCalls>1000) {ctx->pc=0;runtime->requestStop();return;}
    ctx->pc=0x100100;
}
}

void ensureOrochiSifCommandHandlers(PS2Runtime &runtime) {
    auto &memory=runtime.memory();
    // Exact command-data layout from original sceSifInitCmd (USA 0x139ac0).
    // Native SDK initialization skips this guest structure, while the game's
    // recompiled GetSreg still reads it. Repeated init must preserve live data.
    if(memory.read32(OrochiAddr::sifInitFlag)==0) {
        memory.write32(OrochiAddr::sifInitFlag,1);
        for(uint32_t address=OrochiAddr::sifSystemHandlers;address<OrochiAddr::sifSystemHandlersEnd;address+=4) memory.write32(address,0);
        memory.write32(commandData,0x20000000u|OrochiAddr::sifSendBuffer);
        memory.write32(commandData+4,0x20000000u|OrochiAddr::sifReceiveBuffer);
        memory.write32(commandData+8,0);
        memory.write32(commandData+12,OrochiAddr::sifSystemHandlers);
        memory.write32(commandData+16,32);
        memory.write32(commandData+20,0);
        memory.write32(commandData+24,0);
        memory.write32(commandData+28,softwareRegs);
        memory.write32(OrochiAddr::sifSystemHandlers,OrochiAddr::sifCmdHandler);
        memory.write32(OrochiAddr::sifSystemHandlers+4,commandData);
        memory.write32(OrochiAddr::sifSystemHandlers2,OrochiAddr::sifSetSregHandler);
        memory.write32(OrochiAddr::sifSystemHandlers2+4,commandData);
    }
    // Route genuine IOP packets to the original SDK system-command handlers.
    for(const auto item:std::array<std::array<uint32_t,2>,2>{{
            {0x80000000,OrochiAddr::sifCmdHandler},{0x80000001,OrochiAddr::sifSetSregHandler}}}) {
        R5900Context registration{};
        registration.r[4]=_mm_set_epi64x(0,item[0]);
        registration.r[5]=_mm_set_epi64x(0,item[1]);
        registration.r[6]=_mm_set_epi64x(0,commandData);
        ps2_stubs::sceSifAddCmdHandler(memory.getRDRAM(),&registration,&runtime);
    }
}

bool installOrochiSifFunctions(PS2Runtime &runtime) {
    originalInitCmd=runtime.lookupFunction(OrochiAddr::sifInitCmd);
    originalInitRpc=runtime.lookupFunction(OrochiAddr::sifInitRpc);
    originalSetSregHandler=runtime.lookupFunction(OrochiAddr::sifSetSregHandler);
    packetLogs=0;
    seenRegisters.fill(false);lastRegisterValues.fill(0);
    const auto originalFreeIopHeap=runtime.lookupFunction(freeIopHeapPc);
    const auto originalFreeSysMemory=runtime.lookupFunction(freeSysMemoryPc);
    if(!originalInitCmd || !originalInitRpc || !originalSetSregHandler ||
       originalInitCmd==initializeCommands || originalInitRpc==initializeRpc ||
       originalSetSregHandler==observeSetSreg || !originalFreeIopHeap || !originalFreeSysMemory ||
       originalFreeIopHeap==freeIopHeap || originalFreeSysMemory==freeSysMemory) return false;
    return runtime.replaceFunction(OrochiAddr::sifInitCmd,initializeCommands) &&
        runtime.replaceFunction(OrochiAddr::sifInitRpc,initializeRpc) &&
        runtime.replaceFunction(OrochiAddr::sifSetSregHandler,observeSetSreg) &&
        runtime.replaceFunction(freeIopHeapPc,freeIopHeap) &&
        runtime.replaceFunction(freeSysMemoryPc,freeSysMemory);
}

// RPC calls must not touch the game's memory (from its image up), whatever the
// game loads there after binding: a character model was overwritten that way.
// Only the client record and the reply buffer may change.
bool testRpcLeavesGameMemory(PS2Runtime &runtime) {
    constexpr uint32_t client=0x200000,send=0x210000,reply=0x220000,stack=0x230000,image=0x100000,sendSize=0x440;
    constexpr uint32_t versionSid=0x80001300u,versionCall=0x80001363u; // DBCMAN's version query: no side effects
    auto *ram=runtime.memory().getRDRAM();
    auto call=[&](void (*function)(uint8_t *,R5900Context *,PS2Runtime *),std::initializer_list<uint32_t> arguments) {
        R5900Context context{};
        int reg=4;
        for(const uint32_t value:arguments) context.r[reg++]=_mm_set_epi64x(0,value);
        context.r[29]=_mm_set_epi64x(0,stack);
        function(ram,&context,&runtime);
    };
    runtime.loadIopModule("rom0:DBCMAN"); // a service can only be bound once its module is there
    call(ps2_syscalls::SifInitRpc,{});
    call(ps2_syscalls::SifBindRpc,{client,versionSid,0});
    const uint32_t record=runtime.memory().read32(client+36);
    if(!record) { std::cout << "[SIF regression] DBCMAN could not be bound\n"; return false; }
    std::memset(ram+0x1f00000,0x3d,0x100000); // a model: floats near 0.05
    for(uint32_t i=0;i<sendSize;++i) ram[send+i]=uint8_t(i*7u+1u);
    auto damaged=[&] {
        std::vector<uint8_t> before(ram+image,ram+PS2_RAM_SIZE);
        call(ps2_syscalls::SifCallRpc,{client,versionCall,0,send,sendSize,reply,16,0});
        std::memcpy(before.data()+client-image,ram+client,64);
        std::memcpy(before.data()+reply-image,ram+reply,16);
        return !std::equal(before.begin(),before.end(),ram+image);
    };
    const bool intact=!damaged() && record+0x80u<=image;
    // The check itself must see the defect: a record holding a float for an address.
    runtime.memory().write32(record+8,0x3d6bfed6u);
    const bool detects=damaged();
    runtime.memory().write32(record+8,0);
    return intact && detects;
}

int runSifRegressionTests() {
    auto runtime=std::make_unique<PS2Runtime>();
    if(!runtime->memory().initialize() || !installOrochiSifFunctions(*runtime)) return 2;
    auto *ram=runtime->memory().getRDRAM();
    ps2_stubs::resetSifState();
    runtime->configureGuestHeap(0x1000000,PS2_RAM_SIZE);
    R5900Context main{};main.pc=0x100100;
    main.r[28]=_mm_set_epi64x(0,OrochiAddr::gp);main.r[29]=_mm_set_epi64x(0,0x8000);
    runtime->registerFunction(main.pc,sifTestMain);
    runtime->eeScheduler().reset(ram,main);
    const uint32_t packet[6]={24,0,0x80000001,0,24,1};
    const bool absent=!ps2_stubs::dispatchSifCommand(ram,runtime.get(),0x80000001,packet,sizeof(packet));
    ensureOrochiSifCommandHandlers(*runtime);
    const bool queued=ps2_stubs::dispatchSifCommand(ram,runtime.get(),0x80000001,packet,sizeof(packet));
    testMainCalls=0;testReaderPassed=false;
    runtime->eeScheduler().run();
    const bool delivered=runtime->memory().read32(softwareRegs+24*4)==1;
    ensureOrochiSifCommandHandlers(*runtime);
    const bool preserved=runtime->memory().read32(softwareRegs+24*4)==1;
    std::cout << "[SIF regression] native transport delivers packet to original handler and game reader: "
        << (absent && queued && delivered && testReaderPassed?"PASS":"FAIL") << '\n';
    std::cout << "[SIF regression] repeated initialization preserves received state: "
        << (preserved?"PASS":"FAIL") << '\n';
    // Three movie stream buffers allocated by the stub and released through the
    // game's own free entry points; a second free of the same block must fail.
    auto freeThrough=[&](uint32_t pc,uint32_t address) {
        R5900Context call{};
        call.r[4]=_mm_set_epi64x(0,address);call.r[31]=_mm_set_epi64x(0,OrochiAddr::sifCallerReturn);
        runtime->lookupFunction(pc)(ram,&call,runtime.get());
        return call.pc==OrochiAddr::sifCallerReturn?static_cast<int32_t>(getRegU32(&call,2)):-2;
    };
    bool heapReleased=true;
    for(unsigned movie=0;movie<3;movie++) {
        const auto stream=runtime->allocateIopMemory(0x28010,64);
        heapReleased &= stream!=0 && freeThrough(freeIopHeapPc,stream)==0 &&
            freeThrough(freeIopHeapPc,stream)==-1;
    }
    const auto sysBlock=runtime->allocateIopMemory(0x400,64);
    const bool sysReleased=sysBlock!=0 && freeThrough(freeSysMemoryPc,sysBlock)==0 &&
        !runtime->freeIopMemory(sysBlock);
    std::cout << "[SIF regression] game IOP-heap frees release stub allocations (3 movie buffers): "
        << (heapReleased && sysReleased?"PASS":"FAIL") << '\n';
    const bool gameMemory=testRpcLeavesGameMemory(*runtime);
    std::cout << "[SIF regression] RPC calls leave the game's memory alone: " << (gameMemory?"PASS":"FAIL") << '\n';
    return absent && queued && delivered && testReaderPassed && preserved &&
        heapReleased && sysReleased && gameMemory?0:1;
}
