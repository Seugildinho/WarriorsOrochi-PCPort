// Cada video do disco (Europa e USA) na proporcao certa, e o jogo intacto fora deles.
#include "movie_regression.h"
#include "movie_view.h"
#include <cmath>
#include <cstdio>
#include <initializer_list>

int runMovieRegressionTests() {
    using Shape=OrochiMovieView::Shape;
    struct Case { const char *name; uint32_t width; int height; uint64_t taken,now; int lines; Shape shape; int above,below; };
    bool passed=true;
    for(const Case &c:{Case{"no movie",0,0,0,100,448,Shape::Game,0,0},
                       {"opening, Europe",640,512,1000,1000,448,Shape::Full,0,0},{"logo, Europe",640,448,1000,1002,448,Shape::Full,0,0},{"opening at 50 Hz",640,512,1000,1001,512,Shape::Full,0,0},
                       {"story scene, Europe",640,408,1000,1003,448,Shape::Scene,24,24},{"story scene, Europe, 50 Hz",640,408,1000,1003,512,Shape::Scene,24,88},
                       {"story scene, USA",640,360,1000,1003,448,Shape::Scene,44,44},
                       {"picture taken just now",640,408,1001,1000,448,Shape::Scene,24,24},{"slow disc",640,408,1000,1030,448,Shape::Scene,24,24},{"after the movie",640,408,1000,1031,448,Shape::Game,0,0},
                       {"closed, last picture up",640|0x8000,408,1000,1005,448,Shape::Scene,24,24},{"closed, screen black",640|0x8000,408,1000,1006,448,Shape::Game,0,0},
                       {"half-height frame",640,408,1000,1000,224,Shape::Scene,0,0}}) {
        const uint64_t picture=c.height?(c.taken<<32u)|(uint64_t(c.width)<<16u)|uint64_t(c.height):0u;
        const OrochiMovieView view=OrochiMovieWatch{}.look(picture,c.now,c.lines);
        const bool good=view.shape==c.shape && view.above==c.above && view.below==c.below
            // The part left on screen must have the movie's own proportion.
            && (c.shape==Shape::Game || std::fabs(view.frameRatio()*c.lines/(c.lines-c.above-c.below)-(c.shape==Shape::Full?10.0/7.0:16.0/9.0))<0.001); passed&=good;
        std::printf("[Movie regression] %-28s shape %d, %d+%d lines out: %s\n",c.name,int(view.shape),view.above,view.below,good?"PASS":"FAIL");
    }
    // The start of the game as it was recorded: KOEI (movie), black, Dolby (a still), the
    // opening (movie), skipped to the title; then a story scene and back to the menu.
    int wrong=0;
    for(const bool seen:{true,false}) { // the game's closing noticed, or not
    OrochiMovieWatch watch; uint64_t picture=0;
    for(uint64_t now=900;now<6000;++now) {
        const auto movie=[&](uint64_t from,uint64_t to,int height) { if(now>=from && now<=to && (now-from)%5%3==0) picture=(now<<32u)|(640ull<<16u)|uint64_t(height); };
        movie(922,1220,512); movie(1427,1725,512); movie(1734,2324,512); movie(4502,5203,408);
        if(seen && (now==2325 || now==5204)) picture|=1ull<<31u;
        const bool setup=(now>=1224 && now<1227) || (now>=1729 && now<1732) || (now>=2327 && now<2330) || (now>=5207 && now<5210);
        const Shape shape=watch.look(picture,now,setup?447:448).shape;
        const Shape expected=now>=922 && now<=2329?Shape::Full:now>=4502 && now<=5208?Shape::Scene:Shape::Game;
        const bool black=now>=1729 && now<1734; // between two movies: nothing to see
        wrong+=!black && shape!=expected;
    }
    }
    // The same way out of a logo that nothing follows: the game's own proportion comes back.
    OrochiMovieWatch alone; bool back=true;
    for(uint64_t now=1000;now<1600;++now) { const Shape shape=alone.look((1000ull<<32u)|(640ull<<16u)|512u,now,now>=1004 && now<1007?447:448).shape; back&=(shape==Shape::Game)==(now>1240); }
    std::printf("[Movie regression] logos, opening, title, scene, menu: %d VBlanks wrong; after a lone logo: %s\n",wrong,back?"back":"STUCK");
    return passed && wrong<=2 && back?0:1;
}
