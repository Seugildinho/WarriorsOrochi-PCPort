// Simula o jogo (16,667 ms por quadro, com variacao) e um monitor em varias taxas:
// quantas atualizacoes repetem ou perdem um quadro, com e sem o DisplayPacer?
#include "pacing_regression.h"
#include "display_pacer.h"
#include "screen_rate.h"
#include <cstdio>
#include <random>

namespace {
struct Result { int repeated=0,lost=0; double phase=0.0,largestTrim=0.0; };

Result play(double hertz,double gamePeriod,bool paced,double start) {
    DisplayPacer pacer; Result result;
    std::mt19937 random(11u); std::normal_distribution<double> jitter(0.0,0.0006);
    const double refresh=1.0/hertz; double due=start,trim=0.0; long long shown=-1; int counted=0;
    const int perFrame=std::max(1,int(gamePeriod/refresh+0.5));
    for(int frame=0;frame<18000;++frame) {
        due+=gamePeriod+trim;
        if(frame%4000==3999) due+=0.35; // a pause: a new effect, a loading
        const double present=due+std::fabs(jitter(random)),last=std::floor(present/refresh);
        trim=paced?pacer.frame(present,last*refresh,refresh,gamePeriod):0.0;
        result.largestTrim=std::max(result.largestTrim,std::fabs(trim));
        const auto at=static_cast<long long>(std::floor(present/refresh))+1; // the refresh that shows it
        if(frame%4000>=600 && frame%4000!=3999) { // settled after the start and each pause
            if(at==shown) ++result.lost;
            else if(at-shown>perFrame) result.repeated+=int(at-shown-perFrame);
            result.phase+=pacer.phase; ++counted;
        }
        shown=at;
    }
    result.phase/=counted;
    return result;
}

// The refresh times as a thread sees them: 0.05-0.4 ms late, sometimes 5 ms, sometimes missed.
bool clockFollows(double hertz) {
    std::mt19937 random(5u); std::uniform_real_distribution<double> chance(0.0,1.0);
    RefreshClock clock; double worst=0.0; const double period=1.0/hertz;
    for(int refresh=0;refresh<18000;++refresh) {
        if(chance(random)<0.01) continue;
        double late=0.00005+0.00035*std::pow(chance(random),3.0);
        if(chance(random)<0.01) late+=0.005*chance(random);
        clock.woke(1000.0+refresh*period+late);
        if(refresh>600) { double off=std::fmod(clock.last()-1000.0,period); if(off>period/2) off-=period; worst=std::max(worst,std::fabs(off)); }
    }
    const bool good=clock.settled && worst<0.0006 && std::fabs(clock.period/period-1.0)<0.0001;
    std::printf("[Pacing regression] refresh clock at %.2f Hz: read %.3f Hz, at most %.2f ms off: %s\n",hertz,1.0/clock.period,worst*1000.0,good?"PASS":"FAIL");
    return good;
}
}

int runPacingRegressionTests() {
    bool passed=true;
    for(const double hertz:{50.0,59.94,60.0,100.0,143.98}) passed&=clockFollows(hertz);
    struct Case { double hertz,period; bool locks; const char *name; };
    for(const Case &c:{Case{60.0,0.016667,true,"60 Hz"},{59.94,0.016667,true,"59.94 Hz"},{59.95,0.016667,true,"59.95 Hz"},{60.05,0.016667,true,"60.05 Hz"},
                       {119.88,0.016667,true,"119.88 Hz"},{50.0,0.020,true,"50 Hz, PAL"},{100.0,0.020,true,"100 Hz, PAL"},
                       {144.0,0.016667,false,"144 Hz"},{75.0,0.016667,false,"75 Hz"},{100.0,0.016667,false,"100 Hz"}}) {
        int worstFree=0; Result worst;
        for(const double start:{0.0001,0.004,0.009,0.0165}) {
            const Result free=play(c.hertz,c.period,false,start),paced=play(c.hertz,c.period,true,start);
            worstFree=std::max(worstFree,free.repeated+free.lost);
            if(paced.repeated+paced.lost>=worst.repeated+worst.lost) worst=paced;
        }
        const bool good=c.locks?worst.repeated+worst.lost==0 && worst.largestTrim<=DisplayPacer::kMaxTrim:worst.largestTrim==0.0;
        passed&=good;
        std::printf("[Pacing regression] %-12s own clock: %5d uneven refreshes in 5 min; in step: %d, phase %.2f, trim up to %.0f us: %s\n",
            c.name,worstFree,worst.repeated+worst.lost,worst.phase,worst.largestTrim*1e6,good?"PASS":"FAIL");
    }
    // Which rate the screen should take, out of the ones it offers.
    struct Rate { int current; std::vector<int> offered; int game,expected; };
    for(const Rate &r:{Rate{100,{48,50,59,60,75,100},60,60},{60,{50,59,60},60,0},{59,{50,59,60},60,0},{144,{60,120,144},60,120},{120,{60,120},60,0},
                       {240,{60,120,144,240},60,0},{75,{75},60,0},{100,{50,60,100},50,0},{60,{50,59,60},50,50},{144,{60,144},50,0},{165,{59,165},60,59}}) {
        const int rate=orochiScreenRateFor(r.current,r.offered,r.game); passed&=rate==r.expected;
        std::printf("[Pacing regression] game at %d on a %d Hz screen: change to %d (expected %d): %s\n",r.game,r.current,rate,r.expected,rate==r.expected?"PASS":"FAIL");
    }
    return passed?0:1;
}
