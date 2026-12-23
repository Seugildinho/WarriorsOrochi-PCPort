// O som chega inteiro a placa? (1) o limitador nunca deixa passar do teto, nao
// corta a onda e nao mexe no som normal; (2) a fila acompanha um jogo 0,2% mais
// rapido ou mais lento que a placa sem pular nem repetir trechos; (3) a mistura
// das 48 vozes sai igual a gravada da versao que ia amostra por amostra.
#include "audio_regression.h"
#include "../vendor/PS2Recomp/ps2xIOP/src/emulator/core/iop_spu2.h"
#include "../vendor/PS2Recomp/ps2xRuntime/src/lib/ps2_spu2_queue.h"
#include <cmath>
#include <cstdio>
#include <memory>
#include <random>
#include <vector>

namespace {
constexpr double kTurn=6.283185307179586;
using ps2x::iop::detail::Spu2Limiter;

bool limiterPasses() {
    std::mt19937 random(7u);
    // Below the ceiling: bit for bit, kWindow-1 frames later.
    Spu2Limiter quiet;
    std::vector<int32_t> input;
    bool exact=true;
    for(size_t i=0;i<200000;++i) {
        const int32_t left=int32_t(random()%64001u)-32000,right=int32_t(random()%64001u)-32000;
        input.push_back(left); input.push_back(right);
        int16_t l,r; quiet.process(left,right,l,r);
        if(i>=Spu2Limiter::kWindow-1) {
            const size_t from=(i-(Spu2Limiter::kWindow-1))*2;
            exact&=l==input[from] && r==input[from+1];
        }
    }
    exact&=quiet.limited==0;
    // A loud chord coming and going, up to three times full scale, and single
    // spikes: never above the ceiling, no flat tops, no sudden steps.
    Spu2Limiter loud;
    bool ceiling=true; int flat=0,longestFlat=0; int16_t before=0;
    for(size_t i=0;i<480000;++i) {
        const double t=double(i)/48000.0,envelope=60000.0*std::pow(std::max(0.0,std::sin(kTurn*1.3*t)),4.0)+9000.0;
        double wave=envelope*(0.6*std::sin(kTurn*180.0*t)+0.4*std::sin(kTurn*447.0*t));
        if(i%70001u==5000u) wave+=90000.0;
        int16_t l,r; loud.process(int32_t(wave),int32_t(wave*0.7),l,r);
        ceiling&=std::abs(int(l))<=Spu2Limiter::kCeiling && std::abs(int(r))<=Spu2Limiter::kCeiling;
        flat=l==before && std::abs(int(l))>30000?flat+1:0; longestFlat=std::max(longestFlat,flat);
        before=l;
    }
    // Full silence after a blow: back to exact within the release time.
    Spu2Limiter after; int16_t l,r;
    for(int i=0;i<200;++i) after.process(100000,-100000,l,r);
    for(int i=0;i<9600;++i) after.process(1234,-4321,l,r);
    const bool released=l==1234 && r==-4321;
    std::printf("[Audio regression] limiter: normal sound exact %s, loud sound under the ceiling %s, longest flat top %d, back to exact %s\n",
        exact?"yes":"NO",ceiling?"yes":"NO",longestFlat,released?"yes":"NO");
    return exact && ceiling && longestFlat<=3 && released;
}

// Three minutes of a tone made `drift` faster than it is played, in the game's bursts.
bool queueFollows(double drift) {
    Spu2Queue queue;
    double made=0.0,wanted=0.0;
    std::vector<int16_t> burst,out(480u*2u),played;
    for(uint64_t block=0;block<18000u;++block) { // 10 ms each
        if(block%5u<3u || block%5u==4u) wanted+=480.0*(1.0+drift)*(5.0/4.0);
        burst.clear();
        for(;made<wanted;made+=1.0) {
            const auto value=int16_t(12000.0*std::sin(kTurn*440.0*made/48000.0));
            burst.push_back(value); burst.push_back(value);
        }
        queue.push(burst.data(),burst.size()/2u);
        queue.pull(out.data(),480u);
        if(block>=12000u) for(size_t i=0;i<480u;++i) played.push_back(out[i*2u]);
    }
    // A 440 Hz tone changes by at most 691 per frame: a click would stand out.
    int worst=0; size_t rising=0;
    for(size_t i=1;i<played.size();++i) {
        worst=std::max(worst,std::abs(int(played[i])-int(played[i-1])));
        rising+=played[i-1]<0 && played[i]>=0;
    }
    const double pitch=double(rising)*48000.0/double(played.size());
    const bool good=queue.dry==0 && queue.repeated==0 && queue.skipped==0 && worst<=705 && std::fabs(pitch-440.0*(1.0+drift))<0.5;
    std::printf("[Audio regression] queue at %+.2f%%: dry %u, repeated %u, skipped %u, largest step %d, pitch %.2f Hz: %s\n",
        drift*100.0,queue.dry,queue.repeated,queue.skipped,worst,pitch,good?"PASS":"FAIL");
    return good;
}

// A game at 80% speed is beyond the pace control: stretches must still be repeated, without running dry.
bool queueStretches() {
    Spu2Queue queue; double made=0.0,wanted=0.0; std::vector<int16_t> burst,out(480u*2u);
    for(unsigned block=0;block<3000u;++block) {
        wanted+=480.0*(block<20u?1.0:0.8); burst.clear();
        for(;made<wanted;made+=1.0) { const auto value=int16_t(12000.0*std::sin(kTurn*440.0*made/48000.0)); burst.push_back(value); burst.push_back(value); }
        queue.push(burst.data(),burst.size()/2u); queue.pull(out.data(),480u);
    }
    std::printf("[Audio regression] queue with the game at 80%%: dry %u, repeated %u: %s\n",queue.dry,queue.repeated,queue.dry==0 && queue.repeated>0?"PASS":"FAIL");
    return queue.dry==0 && queue.repeated>0;
}

// Random driver: voices started, stopped and changed at any moment, looped and
// finished samples, core input, IRQs. The sum of everything it plays and reads.
uint64_t mixerSum() {
    using Spu2=ps2x::iop::detail::IopSpu2;
    std::mt19937 random(20261223u);
    const auto below=[&](uint32_t n) { return uint32_t(random()%n); };
    auto spu=std::make_unique<Spu2>();
    uint64_t clock=1; spu->setClock(&clock);
    std::vector<uint8_t> ram(1u<<21);
    for(auto &byte:ram) byte=uint8_t(random());
    for(size_t block=0;block<ram.size();block+=16) {
        ram[block]=uint8_t((below(5)<<4)|(4+below(9)));
        const uint32_t end=below(12),half=below(2),start=below(20);
        ram[block+1]=uint8_t(end==0?(half?3:1):start==0?4:0);
    }
    spu->write16(0x1A8u,0); spu->write16(0x1AAu,0);
    for(uint32_t at=0;at<ram.size();at+=65536u) spu->dma(0,ram.data(),uint32_t(ram.size()),at,65536u,true);
    for(uint32_t core=0;core<2;++core) {
        const uint32_t base=core*0x400u,volumes=0x760u+core*0x28u;
        for(const uint32_t gate:{0x188u,0x18Au,0x190u,0x192u}) spu->write16(base+gate,0xFFFF);
        spu->write16(base+0x198u,0xFFF);
        for(const uint32_t master:{0u,2u}) { spu->write16(volumes+master,0x3FFF); spu->write16(volumes+8u+master,0x7FFF); }
    }
    uint64_t sum=1469598103934665603ull;
    const auto add=[&](uint16_t value) { sum=(sum^value)*1099511628211ull; };
    std::vector<int16_t> out;
    for(int step=0;step<60000;++step) {
        const uint32_t core=below(2),base=core*0x400u,voice=below(24),bit=1u<<(voice&15u),high=voice>15u?2u:0u,value=below(65536);
        switch(below(14)) {
        case 0: spu->write16(base+voice*16u,uint16_t(value&0x3FFFu)); break;
        case 1: spu->write16(base+voice*16u+2u,uint16_t(value&0x3FFFu)); break;
        case 2: spu->write16(base+voice*16u+4u,uint16_t(value%0x3000u)); break;
        case 3: spu->write16(base+voice*16u+6u,uint16_t(value)); break;
        case 4: spu->write16(base+voice*16u+8u,uint16_t(value)); break;
        case 5: spu->write16(base+0x1C0u+voice*12u,uint16_t(value&0xFu)); spu->write16(base+0x1C2u+voice*12u,uint16_t(below(8192)*8u)); break;
        case 6: case 7: spu->write16(base+0x1A0u+high,uint16_t(bit)); break;
        case 8: spu->write16(base+0x1A4u+high,uint16_t(bit)); break;
        case 9: add(spu->read16(value&0x7FEu)); break;
        case 10: if(value<3000u) spu->write16(base+((value&1u)?0x188u:0x190u)+(value&2u),uint16_t(below(65536))); break;
        case 11: if(value<6000u) {
            spu->write16(base+0x1B0u,uint16_t((value&3u)?core+1u:0u));
            spu->dma(int(core),ram.data(),uint32_t(ram.size()),below(1000)*1024u,1024u,true);
        } break;
        case 12: if(value<2000u) {
            spu->write16(base+0x19Au,0xC040); spu->write16(base+0x19Cu,uint16_t(value&0xFu)); spu->write16(base+0x19Eu,uint16_t(below(65536)));
        } add(spu->takeIrq()); break;
        default: clock+=value<2000u?below(768u*600u):below(9000); break;
        }
        if(step%16==0) { out.clear(); spu->advance(out); for(const int16_t sample:out) add(uint16_t(sample)); }
    }
    return sum;
}

bool mixerMatches() {
    constexpr uint64_t recorded=0x3149819a6d768e55ull;
    const uint64_t sum=mixerSum();
    std::printf("[Audio regression] 48 voices mixed in blocks: sum %016llx, recorded one sample at a time %016llx: %s\n",
        static_cast<unsigned long long>(sum),static_cast<unsigned long long>(recorded),sum==recorded?"PASS":"FAIL");
    return sum==recorded;
}
}

int runAudioRegressionTests() {
    const bool mixer=mixerMatches();
    const bool limiter=limiterPasses();
    bool queue=true;
    for(const double drift:{0.0,0.001,0.002,-0.001,-0.002}) queue&=queueFollows(drift);
    queue&=queueStretches();
    return mixer && limiter && queue?0:1;
}
