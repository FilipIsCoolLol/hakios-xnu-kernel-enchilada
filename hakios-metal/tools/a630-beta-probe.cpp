// SPDX-License-Identifier: MIT
// Native iOS IOKit client: allocations, mapping, shaders, indexed draws,
// CPU readback and optional presentation. No OpenGL dependency.
#include "a630-beta-scene.hpp"
#include <cstdio>
#include <cstdlib>
using namespace hakios::metal;
int main(int argc, char** argv) {
    unsigned mode=1;
    if (argc>2 || (argc==2 && (argv[1][0]<'1' || argv[1][0]>'3' || argv[1][1]))) {
        std::fprintf(stderr,"usage: a630-beta-probe [1|2|3]\n"); return 2;
    }
    if (argc==2) mode=unsigned(argv[1][0]-'0');
    std::string why; auto t=openKernelGpu(&why);
    if (!t) { std::fprintf(stderr,"%s\n",why.c_str()); return 1; }
    Gpu gpu(std::move(t));
    if (gpu.chipId()!=0x06030001) { std::fprintf(stderr,"requires Enchilada A630 chip 0x06030001\n"); return 1; }
    a630beta::Scene scene;
    if (!scene.make(gpu,mode,&why)) { std::fprintf(stderr,"encode: %s\n",why.c_str()); return 1; }
    int e=scene.submit(gpu);
    if (e) { std::fprintf(stderr,"GPU submission/readback failed: %d\n",e); return 1; }
    unsigned bad=0, checked=0;
    const auto* pixels=static_cast<const uint32_t*>(scene.target->contents());
    for (unsigned y=2;y<62;y++) for (unsigned x=2;x<62;x++) {
        if (mode==1 && std::abs(int(x)-int(y))<=1) continue;
        uint32_t expected=a630beta::covered(mode,x,y)?a630beta::ink:a630beta::paper;
        bad+=!a630beta::sameColor(pixels[y*64+x],expected); ++checked;
    }
    gpu.cpuFini(scene.target->buffer()->bo());
    std::printf("A630 beta scene %u: %u/%u samples matched\n",mode,checked-bad,checked);
    if (bad) return 1;
    // Same show ABI as tools/mesa/hakios-drm; CPU copy, not direct scanout.
    struct Show { uint64_t pixels; uint32_t width,height,rowBytes,pad; };
    Show show{uint64_t(uintptr_t(pixels)),64,64,256,0};
    e=gpu.transport().call(0x7f,&show,sizeof show);
    if (e) { std::fprintf(stderr,"draw passed; presentation failed: %d\n",e); return 1; }
    return 0;
}
