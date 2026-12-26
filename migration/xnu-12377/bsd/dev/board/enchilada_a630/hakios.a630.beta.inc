/* SPDX-License-Identifier: MIT
 * B1-B9 plus opt-in B9A high-resolution cube. Hardware validation is needed
 * for B9A; B9 and earlier stages remain separately selectable.
 */
#include "hakios.a630.beta-service.inc"
#include "hakios.a630.beta-fixture.inc"
#define A630_BETA_ARENA 0x03000000ull
#define A630_BETA_ARENA_BYTES 0x200000u
static struct a630_a097_gpu_buffer a630_beta_arena;
static bool a630_beta_attempted;

static bool
a630_beta_resources(void)
{
    if (!a630_a097_alloc_buffer(&a630_beta_arena,A630_BETA_ARENA,A630_BETA_ARENA_BYTES)) return false;
    for (uint32_t off=0;off<A630_BETA_ARENA_BYTES;off+=4096) {
        uint64_t pa=kvtophys(a630_beta_arena.va+off);
        if (!a630_beta_map_page(A630_BETA_ARENA+off,pa,false)) return false;
    }
    if (!a630_beta_tlb_sync()) return false;
    for (uint32_t off=0;off<A630_BETA_ARENA_BYTES;off+=A630_BETA_ARENA_BYTES/2) {
        if (!a630_a097_cb0_atos(A630_BETA_ARENA+off,kvtophys(a630_beta_arena.va+off),"beta arena")) return false;
    }
    return a630_a097_cb0_atos(A630_BETA_ARENA+A630_BETA_ARENA_BYTES-4096,
        kvtophys(a630_beta_arena.va+A630_BETA_ARENA_BYTES-4096),"beta arena last");
}
static bool
a630_beta_pixel_equal(uint32_t actual,uint32_t expected)
{
    for (unsigned c=0;c<4;c++) {
        int a=(actual>>(8*c))&255, b=(expected>>(8*c))&255;
        if (a-b>1 || b-a>1) return false;
    }
    return true;
}
static bool
a630_beta_scene(unsigned mode,bool show,unsigned frame)
{
    const struct a630_beta_init_word *init;
    unsigned count; uint32_t command,words;
#define BETA_SCENE(n) case n: init=a630_beta_scene##n; count=sizeof(a630_beta_scene##n)/sizeof(*init); \
    command=A630_BETA_SCENE##n##_COMMAND; words=A630_BETA_SCENE##n##_WORDS; break
    switch (mode) { BETA_SCENE(1); BETA_SCENE(2); BETA_SCENE(3); BETA_SCENE(4); BETA_SCENE(5); BETA_SCENE(6); BETA_SCENE(7); default: return false; }
#undef BETA_SCENE
    // 256x256 only in B9A scene 7. All earlier scenes stay 64x64.
    const uint32_t side=mode==7?A630_BETA_SCENE7_SIZE:64u;
    const uint32_t color_bytes=side*side*4u;
    if (color_bytes>A630_BETA_ARENA_BYTES) return false;
    // No target writes from the CPU after submitting the draw until readback.
    bzero((void *)a630_beta_arena.va,A630_BETA_ARENA_BYTES);
    memset((void *)a630_beta_arena.va,0xa5,color_bytes);
    for (unsigned i=0;i<count;i++) {
        if ((init[i].offset&3) || init[i].offset>A630_BETA_ARENA_BYTES-4) return false;
        *(uint32_t *)(a630_beta_arena.va+init[i].offset)=init[i].value;
    }
    if (mode==4) {
        if (frame>=A630_BETA_PYRAMID_FRAMES ||
            A630_BETA_PYRAMID_VERTEX_OFFSET>A630_BETA_ARENA_BYTES-96) return false;
        // Precomputed f32 bits. No floating-point instructions in XNU.
        uint32_t *v=(uint32_t *)(a630_beta_arena.va+A630_BETA_PYRAMID_VERTEX_OFFSET);
        for (unsigned i=0;i<24;i++) v[i]=a630_beta_pyramid_vertices[frame][i];
    }
    uint32_t depth_off=0,depth_bytes=0;
    const struct a630_beta_depth_check *depth_checks=NULL;
    unsigned depth_count=0;
    if (mode>=5) {
        const uint32_t *verts; uint32_t vertex_off,vertex_words;
        if (mode==5) {
            if (frame>=A630_BETA_SCENE5_FRAMES) return false;
            depth_off=A630_BETA_SCENE5_DEPTH_OFFSET; depth_bytes=A630_BETA_SCENE5_DEPTH_BYTES;
            vertex_off=A630_BETA_SCENE5_VERTEX_OFFSET; vertex_words=24;
            verts=a630_beta_scene5_vertices[frame]; depth_checks=a630_beta_scene5_checks[frame];
            depth_count=a630_beta_scene5_counts[frame];
        } else if (mode==6) {
            if (frame>=A630_BETA_SCENE6_FRAMES) return false;
            depth_off=A630_BETA_SCENE6_DEPTH_OFFSET; depth_bytes=A630_BETA_SCENE6_DEPTH_BYTES;
            vertex_off=A630_BETA_SCENE6_VERTEX_OFFSET; vertex_words=144;
            verts=a630_beta_scene6_vertices[frame]; depth_checks=a630_beta_scene6_checks[frame];
            depth_count=a630_beta_scene6_counts[frame];
        } else {
            if (frame>=A630_BETA_SCENE7_FRAMES) return false;
            depth_off=A630_BETA_SCENE7_DEPTH_OFFSET; depth_bytes=A630_BETA_SCENE7_DEPTH_BYTES;
            vertex_off=A630_BETA_SCENE7_VERTEX_OFFSET; vertex_words=144;
            verts=a630_beta_scene7_vertices[frame]; depth_checks=a630_beta_scene7_checks[frame];
            depth_count=a630_beta_scene7_counts[frame];
        }
        if (depth_off<color_bytes || (depth_off&4095) || (depth_bytes&3) || depth_bytes<color_bytes ||
            depth_bytes>A630_BETA_ARENA_BYTES || depth_off>A630_BETA_ARENA_BYTES-depth_bytes ||
            (vertex_off&3) || vertex_off>A630_BETA_ARENA_BYTES-4*vertex_words ||
            (vertex_off<depth_off+depth_bytes && depth_off<vertex_off+4*vertex_words) ||
            !depth_count || depth_count>1024)
            return false;
        // Poison depth memory; GPU must clear and update it. Tiled depth is not a linear image.
        memset((void *)(a630_beta_arena.va+depth_off),0xa5,depth_bytes);
        uint32_t *v=(uint32_t *)(a630_beta_arena.va+vertex_off);
        for (unsigned i=0;i<vertex_words;i++) v[i]=verts[i];
    }
    if (command<A630_BETA_ARENA || words==0 || 4ull*words>A630_BETA_ARENA_BYTES ||
        command-A630_BETA_ARENA>A630_BETA_ARENA_BYTES-4ull*words) return false;
    a630_a093_cache_clean(a630_beta_arena.va,A630_BETA_ARENA_BYTES);
    a630_a093_barrier();
    if (a630_a097_gpu_rd(A630_A097_CP_RB_RPTR)!=a630_a097_ring_write) return false;
    a630_a097_ring_command(0x3f,3);
    a630_a097_ring_word(command); a630_a097_ring_word(0); a630_a097_ring_word(words);
    if (!a630_a097_ring_run("beta 3D draw")) { a630_beta_faulted=true; return false; }
    a630_a094_cache_invalidate(a630_beta_arena.va,color_bytes);
    if (depth_bytes) a630_a094_cache_invalidate(a630_beta_arena.va+depth_off,depth_bytes);
    a630_a093_barrier();
    volatile uint32_t *pixels=(volatile uint32_t *)a630_beta_arena.va;
    unsigned bad=0,checked=0;
    if (mode==4) {
        for (unsigned i=0;i<6;i++) {
            const struct a630_beta_pyramid_check *t=&a630_beta_pyramid_checks[frame][i];
            uint32_t actual=pixels[t->y*64+t->x];
            if (!a630_beta_pixel_equal(actual,t->expected)) {
                a630_note("a630: B8 frame %u pixel (%u,%u)=%#x expected=%#x\n",frame+1,t->x,t->y,actual,t->expected);
                bad++;
            }
            checked++;
        }
    } else if (mode>=5) {
        for (unsigned i=0;i<depth_count;i++) {
            const struct a630_beta_depth_check *t=&depth_checks[i];
            if (t->x>=side || t->y>=side) return false;
            uint32_t actual=pixels[t->y*side+t->x];
            if (!a630_beta_pixel_equal(actual,t->expected)) {
                if (bad<8) a630_note("a630: B9 scene %u frame %u pixel (%u,%u)=%#x expected=%#x\n",mode,frame+1,t->x,t->y,actual,t->expected);
                bad++;
            }
            checked++;
        }
        // Inspect depth values without assuming the GPU's TILE6_3 pixel order.
        // At least some clear 1.0 values and some finite positive values below 1.0 must remain.
        volatile uint32_t *z=(volatile uint32_t *)(a630_beta_arena.va+depth_off);
        unsigned clear=0,written=0;
        for (unsigned i=0;i<depth_bytes/4;i++) {
            uint32_t v=z[i];
            if (v==0x3f800000u) clear++;
            else if (v>0u && v<0x3f800000u) written++;
        }
        a630_note("a630: B9 scene %u frame %u depth readback: clear=%u written=%u\n",mode,frame+1,clear,written);
        if (clear<16 || written<16) {
            a630_note("a630: B9 depth readback FAIL (clear or write missing)\n");
            return false;
        }
    } else for (unsigned y=2;y<62;y++) for (unsigned x=2;x<62;x++) {
        if (mode==1 && ((x>y?x-y:y-x)<=1)) continue;
        bool covered=mode==1?y>x:mode==2?true:(x>=16 && x<48 && y>=16 && y<48);
        uint32_t expected=covered?0xff204080u:0xff100808u;
        uint32_t actual=pixels[y*64+x];
        if (!a630_beta_pixel_equal(actual,expected)) {
            if (bad<4) a630_note("a630: beta scene %u mismatch (%u,%u)=%#x expected=%#x\n",mode,x,y,actual,expected);
            bad++;
        }
        checked++;
    }
    a630_note("a630: beta scene %u frame %u readback: %u/%u samples matched\n",mode,frame+1,checked-bad,checked);
    if (bad) return false;
    if (show) {
        // CPU presentation only: enlarge the GPU's verified 64x64 result. The
        // scalable framebuffer path is already validated by alpha 18B-F.
        uint32_t *out=(uint32_t *)a630_a099b_target.va;
        for (unsigned y=0;y<A630_A099B_TARGET_HEIGHT;y++) for (unsigned x=0;x<A630_A099B_TARGET_WIDTH;x++)
            out[y*(A630_A099B_TARGET_ROW_BYTES/4)+x]=0xff101010u;
        for (unsigned y=0;y<864;y++) for (unsigned x=0;x<864;x++)
            out[(y+600)*(A630_A099B_TARGET_ROW_BYTES/4)+x+108]=pixels[(y*side/864)*side+x*side/864];
        MiniIOMobileFramebufferShow((void *)a630_a099b_target.va,A630_A099B_TARGET_WIDTH,
            A630_A099B_TARGET_HEIGHT,A630_A099B_TARGET_ROW_BYTES);
        if (mode==4 || mode==6 || mode==7) delay_for_interval(110000, NSEC_PER_USEC);
    }
    return true;
}

static bool
a630_beta_run(unsigned stage)
{
    if (a630_beta_attempted || stage<1 || stage>10) return false;
    a630_beta_attempted=true;
    if (stage==10)
        a630_note("a630: Beta 1, opt-in B9A 256x256 cube diagnostic; iOS rendering is a separate check\n");
    else
        a630_note("a630: Beta 1, cumulative stage B%u (hardware validation pending)\n",stage);
    if (!a630_a097_complete || a630_a093_gmu_chipid()!=A630_A100_EXPECTED_GMU_CHIPID) return false;
    a630_note("a630: B1 PASS: Enchilada CP/SMMU/GMU prerequisites\n");
    if (stage==1) return true;
    if (!a630_a099b_stage18b()) return false;
    a630_note("a630: B2 PASS: 2D control and presentation\n");
    if (stage==2) return true;
    if (!a630_beta_resources()) return false;
    a630_note("a630: B3 PASS: private 2 MiB arena and first/middle/last ATOS\n");
    if (stage==3) return true;
    if (!a630_beta_scene(1,stage<9,0)) return false;
    a630_note("a630: B4 PASS: real vertex/fragment shader triangle and pixel readback\n");
    if (stage==4) return true;
    if (!a630_beta_scene(2,stage<9,0) || !a630_beta_scene(3,stage<9,0)) return false;
    a630_note("a630: B5 PASS: indexed quad and scissor checks\n");
    if (stage==5) return true;
    for (unsigned i=0;i<32;i++) if (!a630_beta_scene(1+i%3,i==31 && stage<9,0)) return false;
    a630_note("a630: B6 PASS: 32 submissions, resource reuse and pixel checks\n");
    if (stage==6) return true;
    if (stage>=8) {
        // B8 stays kernel-only; publishing HakiosGPU is a separate B7 test.
        for (unsigned frame=0;frame<A630_BETA_PYRAMID_FRAMES;frame++)
            if (!a630_beta_scene(4,stage==8,frame)) return false;
        a630_note("a630: B8 PASS: rotating two-face 3D pyramid, 8 frames, perspective divide and readback\n");
        if (stage==8) return true;
        a630_note("a630: B9 depth allocation: test=%u bytes at +%#x cube=%u bytes at +%#x\n",
            A630_BETA_SCENE5_DEPTH_BYTES,A630_BETA_SCENE5_DEPTH_OFFSET,
            A630_BETA_SCENE6_DEPTH_BYTES,A630_BETA_SCENE6_DEPTH_OFFSET);
        for (unsigned frame=0;frame<A630_BETA_SCENE5_FRAMES;frame++)
            if (!a630_beta_scene(5,false,frame)) return false;
        a630_note("a630: B9 DEPTH PASS: LESS, depth writes, near-first/far-first/equal, cache synchronization\n");
        for (unsigned frame=0;frame<A630_BETA_SCENE6_FRAMES;frame++)
            if (!a630_beta_scene(6,stage==9,frame)) return false;
        a630_note("a630: B9 PASS: depth-tested rotating cube, 16 frames, six faces and readback\n");
        if (stage==9) return true;
        a630_note("a630: B9A target %ux%u: full-resolution BGRA8 and Depth32Float attachments\n",
            A630_BETA_SCENE7_SIZE,A630_BETA_SCENE7_SIZE);
        for (unsigned frame=0;frame<A630_BETA_SCENE7_FRAMES;frame++)
            if (!a630_beta_scene(7,true,frame)) return false;
        a630_note("a630: B9A PASS: 256x256 depth-tested rotating cube, 16 frames and readback\n");
        return true;
    }
    a630_beta_service=true;
    HakiosGPUStart();
    a630_note("a630: B7: HakiosGPU publication requested; iOS probe must verify opening, mapping, drawing and IOSurface import\n");
    return true;
}
