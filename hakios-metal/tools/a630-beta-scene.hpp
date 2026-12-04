// SPDX-License-Identifier: MIT
// Small A630 sysmem probes shared by the kernel fixture generator and iOS probe.
// No A635-compiled vertex shader: VFD loads float4 directly into r0 and the VS
// terminates. Mesa's GPU630 fd-clouds trace uses this passthrough arrangement.
#pragma once
#include "hakios-metal/command.hpp"
#include "hakios-metal/texture.hpp"
#include <cstring>
#include <array>
#include <cmath>
#include <algorithm>
#include <vector>
#include <stdexcept>

namespace hakios::metal::a630beta {
constexpr uint32_t width = 64, height = 64;
constexpr uint32_t highResWidth = 256, highResHeight = 256; // B9A only
constexpr uint64_t arena = 0x03000000, arenaBytes = 0x200000;
constexpr uint32_t ink = 0xff204080, paper = 0xff100808;
constexpr uint32_t pyramidInk2 = 0xffd07030u; // orange second face
inline constexpr uint32_t vsWords[32] = {0, 0x03000000}; // end, padded to 128 B
// mov.f32f32 r0.{x,y,z,w}, {32/255,64/255,128/255,1}; end.
// Cat1 immediate MOV and END are baseline a6xx ISA, no gen4 instructions.
inline constexpr uint32_t fsWords[32] = {
    0x3e008081, 0x204cc000, 0x3e808081, 0x204cc001,
    0x3f008081, 0x204cc002, 0x3f800000, 0x204cc003, 0, 0x03000000
};
inline Stage stage(uint8_t kind, const uint32_t* words) {
    Stage s{};
    s.kind = kind;
    s.k.words = words; s.k.numWords = 32; s.k.instrlen = 1;
    s.k.maxReg = 0; s.k.maxHalfReg = -1; s.k.mergedRegs = true;
    s.k.localIdRegid = s.k.workGroupIdRegid = kNoRegid;
    s.k.numwgConstRegid = kNoConstRegid; s.k.driverParamsOffsetVec4 = -1;
    s.k.name = kind == kStageVertex ? "a630_passthrough" : "a630_constant";
    s.vertexIdRegid = s.instanceIdRegid = s.positionRegid = s.pointSizeRegid = kNoRegid;
    s.fragCoordRegid = s.faceRegid = s.sampleIdRegid = s.sampleMaskInRegid = kNoRegid;
    s.depthRegid = s.sampleMaskRegid = s.stencilRefRegid = kNoRegid;
    for (auto& i : s.ijRegid) i = kNoRegid;
    for (auto& i : s.colorRegid) i = kNoRegid;
    return s;
}
inline Program program() {
    Program p{stage(kStageVertex, vsWords), stage(kStageFragment, fsWords), {}, "a630-beta"};
    p.vs.k.constlen = 8;
    // VERT_ATTRIB_GENERIC0 = 15; VARYING_SLOT_POS = 0.
    p.vs.inputs[0] = StageInput{15, 0, 15, 0, 0, 0, 0, 0};
    p.vs.numInputs = p.vs.numAttributes = p.vs.numOutputs = 1;
    p.vs.outputs[0] = StageOutput{0, 0, 0, 0};
    p.vs.positionRegid = 0; p.vs.writesPos = 1;
    p.fs.outputs[0] = StageOutput{4, 0, 0, 0};
    p.fs.numOutputs = p.fs.numColorOutputs = 1; p.fs.colorRegid[0] = 0;
    p.vertexDescriptor.attributes[0] = VertexAttribute{VertexFormat::kFloat4, 0, 0};
    p.vertexDescriptor.layouts[0] = VertexLayout{16, VertexStep::kPerVertex, 1};
    return p;
}

// Offline-only geometry generator. The generated kernel fixture holds raw f32
// bits: XNU never uses floating-point instructions or a 3D math library.
struct PyramidFrame {
    uint32_t vertices[24]{}; // two visible faces, 3 x float4 per face
    struct Check { uint32_t x, y, expected; } checks[6]{};
};
inline uint32_t f32bits(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}
inline PyramidFrame pyramidFrame(unsigned frame) {
    constexpr float pi = 3.14159265358979323846f;
    const float theta = (frame + 0.5f) * (2 * pi / 8);
    const float c = std::cos(theta), sn = std::sin(theta);
    struct Point { float x,y,z; };
    const Point apex{0,0.82f,0};
    const Point base[4] = {
        {-0.70f,-0.65f,+0.70f}, {+0.70f,-0.65f,+0.70f},
        {+0.70f,-0.65f,-0.70f}, {-0.70f,-0.65f,-0.70f}
    };
    // Primitive hardware performs x/w and y/w (perspective divide).
    auto project = [&](Point p) -> std::array<float,4> {
        float x = c*p.x + sn*p.z, z = -sn*p.x + c*p.z;
        return {x*2.15f, p.y*1.95f-z*0.25f, 0.0f, 3.0f-z*0.50f};
    };
    // Face 0 front, 1 right, 2 back, 3 left. Two are visible per frame.
    const float visible[4] = {c,-sn,-c,sn};
    int even = -1, odd = -1;
    for (int i=0;i<4;i++) if (visible[i]>0) {
        if (i%2) odd=i; else even=i;
    }
    PyramidFrame out{};
    if (even<0 || odd<0) return out;
    std::array<float,4> pos[6];
    for (unsigned face=0;face<2;face++) {
        unsigned i=unsigned(face==0?even:odd);
        pos[face*3] = project(apex);
        pos[face*3+1] = project(base[i]);
        pos[face*3+2] = project(base[(i+1)%4]);
    }
    for (unsigned v=0;v<6;v++) for (unsigned d=0;d<4;d++)
        out.vertices[4*v+d] = f32bits(pos[v][d]);
    // Pick interior pixels, far from top-left fill-rule edge ambiguity.
    for (unsigned face=0;face<2;face++) {
        float sx[3],sy[3];
        for (unsigned k=0;k<3;k++) {
            auto& p=pos[face*3+k];
            sx[k]=(p[0]/p[3]*0.5f+0.5f)*64;
            sy[k]=(0.5f-p[1]/p[3]*0.5f)*64;
        }
        const float det=(sy[1]-sy[2])*(sx[0]-sx[2])+(sx[2]-sx[1])*(sy[0]-sy[2]);
        float best=-1;
        for (unsigned y=3;y<61;y++) for (unsigned x=3;x<61;x++) {
            float px=x+0.5f, py=y+0.5f;
            float a=((sy[1]-sy[2])*(px-sx[2])+(sx[2]-sx[1])*(py-sy[2]))/det;
            float b=((sy[2]-sy[0])*(px-sx[2])+(sx[0]-sx[2])*(py-sy[2]))/det;
            float score=std::min({a,b,1-a-b});
            if (score>best) {
                best=score;
                out.checks[face]={x,y,face==0?ink:pyramidInk2};
            }
        }
    }
    out.checks[2]={2,2,paper}; out.checks[3]={61,2,paper};
    out.checks[4]={2,61,paper}; out.checks[5]={61,61,paper};
    return out;
}

// B9 offline geometry and independent CPU coverage/depth reference.
// XNU only sees precomputed float bits and expected BGRA pixel samples.
constexpr unsigned depthFrames=3, cubeFrames=16, depthMaxChecks=1024;
constexpr uint32_t cubeColors[6]={ink,pyramidInk2,0xff38b868u,0xffd0b040u,0xffa060d0u,0xff48c0d0u};
struct DepthFrame {
    uint32_t vertices[144]{};
    struct Check { uint32_t x,y,expected; };
    std::vector<Check> checks;
    unsigned occlusionSamples=0;
};
inline DepthFrame depthFrame(unsigned mode,unsigned frame) {
    using Clip=std::array<float,4>;
    std::array<Clip,36> pos{};
    const unsigned draws=mode==5?2u:6u, perFace=mode==5?3u:6u;
    const unsigned renderSize=mode==7?highResWidth:width;
    if ((mode!=5 && mode!=6 && mode!=7) || frame >= (mode==5?depthFrames:cubeFrames))
        throw std::runtime_error("invalid depth/cube frame");
    if (mode==5) {
        // Identical triangles, different depth. Near-first, far-first, equal.
        const float z[3][2]={{0.25f,0.75f},{0.75f,0.25f},{0.25f,0.25f}};
        for (unsigned f=0;f<2;f++) {
            pos[3*f]={-0.76f,-0.72f,z[frame][f],1};
            pos[3*f+1]={0.76f,-0.72f,z[frame][f],1};
            pos[3*f+2]={0,0.78f,z[frame][f],1};
        }
    } else {
        constexpr float pi=3.14159265358979323846f;
        const float a=(float(frame)+0.35f)*2*pi/float(cubeFrames), t=0.37f;
        const float c=std::cos(a), s=std::sin(a), ct=std::cos(t), st=std::sin(t);
        constexpr float q=0.68f;
        const float xyz[8][3]={{-q,-q,q},{q,-q,q},{q,q,q},{-q,q,q},
                              {-q,-q,-q},{q,-q,-q},{q,q,-q},{-q,q,-q}};
        // Fixed face order: no CPU visibility sorting or culling.
        constexpr unsigned faces[6][4]={{0,1,2,3},{4,7,6,5},{0,3,7,4},
                                         {1,5,6,2},{3,2,6,7},{0,4,5,1}};
        constexpr unsigned tri[6]={0,1,2,0,2,3};
        Clip projected[8];
        for (unsigned i=0;i<8;i++) {
            const float x=c*xyz[i][0]+s*xyz[i][2];
            const float z0=-s*xyz[i][0]+c*xyz[i][2];
            const float y=ct*xyz[i][1]-st*z0, z=st*xyz[i][1]+ct*z0;
            const float w=3.6f-z;
            projected[i]={2.05f*x,2.05f*y,0.50f*w-0.28f*z,w};
        }
        for (unsigned f=0;f<6;f++) for (unsigned v=0;v<6;v++)
            pos[6*f+v]=projected[faces[f][tri[v]]];
    }
    DepthFrame out;
    for (unsigned i=0;i<draws*perFace;i++) for (unsigned j=0;j<4;j++)
        out.vertices[4*i+j]=f32bits(pos[i][j]);
    struct Tri { float x[3],y[3],z[3],alt[3],det; unsigned face; };
    std::vector<Tri> ts;
    for (unsigned f=0;f<draws;f++) for (unsigned j=0;j<perFace;j+=3) {
        Tri v{}; v.face=f;
        for (unsigned k=0;k<3;k++) {
            const auto& p=pos[f*perFace+j+k];
            v.x[k]=(0.5f+0.5f*p[0]/p[3])*float(renderSize);
            v.y[k]=(0.5f-0.5f*p[1]/p[3])*float(renderSize);
            v.z[k]=p[2]/p[3];
            if (!(p[3]>0 && v.z[k]>0 && v.z[k]<1)) throw std::runtime_error("invalid clip position");
        }
        v.det=(v.y[1]-v.y[2])*(v.x[0]-v.x[2])+(v.x[2]-v.x[1])*(v.y[0]-v.y[2]);
        if (std::abs(v.det)<0.001f) continue;
        for (unsigned k=0;k<3;k++) {
            const unsigned b=(k+1)%3,d=(k+2)%3;
            v.alt[k]=std::abs(v.det)/std::hypot(v.x[b]-v.x[d],v.y[b]-v.y[d]);
        }
        ts.push_back(v);
    }
    unsigned background=0, colored=0;
    const unsigned step=mode==7?8u:2u;
    const unsigned begin=mode==7?4u:1u;
    for (unsigned y=begin;y<renderSize;y+=step) for (unsigned x=begin;x<renderSize;x+=step) {
        const float px=x+0.5f, py=y+0.5f;
        float closest=1.0f, next=1.0f;
        int winner=-1,last=-1; bool uncertain=false;
        for (const auto& v:ts) {
            const float a=((v.y[1]-v.y[2])*(px-v.x[2])+(v.x[2]-v.x[1])*(py-v.y[2]))/v.det;
            const float b=((v.y[2]-v.y[0])*(px-v.x[2])+(v.x[0]-v.x[2])*(py-v.y[2]))/v.det;
            const float c=1-a-b;
            const float edge=std::min({a*v.alt[0],b*v.alt[1],c*v.alt[2]});
            // Avoid edges, including internal diagonals and nearly edge-on faces.
            if (std::abs(edge)<(mode==7?3.0f:1.25f)) { uncertain=true; break; }
            if (edge<0) continue;
            const float z=a*v.z[0]+b*v.z[1]+c*v.z[2];
            last=int(v.face);
            if (z<closest-0.00001f) { next=closest; closest=z; winner=int(v.face); }
            else next=std::min(next,z);
        }
        if (uncertain || (mode!=5 && winner>=0 && next-closest<0.008f)) continue;
        if (winner<0) background++; else colored++;
        if (winner>=0 && winner!=last) out.occlusionSamples++;
        out.checks.push_back({x,y,winner<0?paper:cubeColors[unsigned(winner)]});
    }
    if (out.checks.size()>depthMaxChecks || background<32 || colored<32 ||
        ((mode==5 && frame!=1) && out.occlusionSamples<32))
        throw std::runtime_error("insufficient stable depth reference samples");
    return out;
}

struct Scene {
    std::shared_ptr<Texture> target, depth;
    std::array<std::shared_ptr<Buffer>,5> depthFs{}, depthTables{};
    std::shared_ptr<Buffer> vs, fs, fsAlt, vertices, indices, table, tableAlt, commands;
    pm4::Stream stream;
    // 1 triangle, 2 indexed quad, 3 scissored indexed quad. Each starts from
    // CPU-poisoned target bytes, so a clear or stale image cannot pass readback.
    bool make(Gpu& gpu, unsigned mode, std::string* why) {
        if (mode>=5 && mode<=7) return makeDepth(gpu,mode,why);
        if (mode < 1 || mode > 4) { *why = "mode must be 1..4"; return false; }
        TextureDesc td;
        td.format = PixelFormat::kBGRA8Unorm; td.width = width; td.height = height;
        td.usage = kTextureUsageRenderTarget | kTextureUsageRead;
        target = Texture::make(gpu, td, why);
        vs = newBuffer(gpu, sizeof(vsWords), why); fs = newBuffer(gpu, sizeof(fsWords), why);
        vertices = newBuffer(gpu, mode==4 ? 128 : 64, why); indices = newBuffer(gpu, 16, why);
        table = newBuffer(gpu, render::kTableBytes, why);
        commands = newBuffer(gpu, 32768, why);
        if (mode==4) {
            fsAlt = newBuffer(gpu, sizeof(fsWords), why);
            tableAlt = newBuffer(gpu, render::kTableBytes, why);
        }
        if (!target || !vs || !fs || !vertices || !indices || !table || !commands ||
            (mode==4 && (!fsAlt || !tableAlt))) return false;
        for (const Bo* bo : buffers()) std::memset(bo->cpu(), 0, bo->size());
        std::memset(target->contents(), 0xa5, target->bytesPerRow() * height);
        std::memcpy(vs->contents(), vsWords, sizeof(vsWords));
        std::memcpy(fs->contents(), fsWords, sizeof(fsWords));
        if (mode==4) {
            uint32_t alt[32]; std::memcpy(alt, fsWords, sizeof(alt));
            alt[0] = f32bits(208.0f/255); // R
            alt[2] = f32bits(112.0f/255); // G
            alt[4] = f32bits(48.0f/255);  // B
            std::memcpy(fsAlt->contents(), alt, sizeof(alt));
        }
        const float xyzw[16] = {-1,-1,0,1, 1,-1,0,1, -1,1,0,1, 1,1,0,1};
        const uint16_t ix[6] = {0,1,2, 1,3,2};
        if (mode==4) {
            const PyramidFrame p=pyramidFrame(0);
            std::memcpy(vertices->contents(), p.vertices, sizeof(p.vertices));
        } else std::memcpy(vertices->contents(), xyzw, sizeof(xyzw));
        std::memcpy(indices->contents(), ix, sizeof(ix));
        RenderPass pass;
        pass.color0 = target.get(); pass.load = LoadAction::kClear;
        pass.clearColor[0] = 16.0/255; pass.clearColor[1] = 8.0/255;
        pass.clearColor[2] = 8.0/255; pass.clearColor[3] = 1;
        Draw draw;
        draw.vertexCount = mode == 1 || mode == 4 ? 3 : 6;
        draw.viewport = Viewport{0,0,width,height,0,1};
        if (mode == 2 || mode == 3) draw.indexBuffer = indices.get();
        if (mode == 3) draw.scissor = Scissor{16,16,32,32};
        Bindings vb; vb.buffers = {Binding{vertices.get(), 0}};
        render::Options options; options.a630 = true;
        if (!render::encode(stream, program(), pass, draw, vb, {}, vs->gpuAddress(), fs->gpuAddress(),
                            table->gpuAddress(), static_cast<uint8_t*>(table->contents()), why, options)) return false;
        if (mode==4) {
            // Second visible face. Same raw VS, different raw FS constant colour.
            // Separate table and a LOAD pass preserve the first face's pixels.
            RenderPass second=pass; second.load=LoadAction::kLoad;
            Bindings vb2; vb2.buffers = {Binding{vertices.get(),48}};
            if (!render::encode(stream, program(), second, draw, vb2, {}, vs->gpuAddress(), fsAlt->gpuAddress(),
                                tableAlt->gpuAddress(), static_cast<uint8_t*>(tableAlt->contents()), why, options)) return false;
        }
        if (stream.size() * 4 > commands->bo().size()) { *why = "command buffer overflow"; return false; }
        std::memcpy(commands->contents(), stream.words().data(), stream.size()*4);
        return true;
    }
    bool makeDepth(Gpu& gpu,unsigned mode,std::string* why) {
        const unsigned draws=mode==5?2u:6u, perFace=mode==5?3u:6u;
        const unsigned renderSize=mode==7?highResWidth:width;
        TextureDesc td;
        td.format=PixelFormat::kBGRA8Unorm; td.width=renderSize; td.height=renderSize;
        td.usage=kTextureUsageRenderTarget | kTextureUsageRead;
        target=Texture::make(gpu,td,why);
        if (!target) return false;
        td.format=PixelFormat::kDepth32Float;
        td.usage=kTextureUsageRenderTarget;
        depth=Texture::make(gpu,td,why);
        vs=newBuffer(gpu,sizeof(vsWords),why); fs=newBuffer(gpu,sizeof(fsWords),why);
        vertices=newBuffer(gpu,mode==5?128:576,why); indices=newBuffer(gpu,16,why);
        table=newBuffer(gpu,render::kTableBytes,why); commands=newBuffer(gpu,32768,why);
        if (!depth || !vs || !fs || !vertices || !indices || !table || !commands) return false;
        for (unsigned i=1;i<draws;i++) {
            depthFs[i-1]=newBuffer(gpu,sizeof(fsWords),why);
            depthTables[i-1]=newBuffer(gpu,render::kTableBytes,why);
            if (!depthFs[i-1] || !depthTables[i-1]) return false;
        }
        for (const Bo* bo:buffers()) std::memset(bo->cpu(),0,bo->size());
        std::memset(target->contents(),0xa5,target->bytesPerRow()*renderSize);
        std::memcpy(vs->contents(),vsWords,sizeof(vsWords));
        const auto initial=depthFrame(mode,0);
        std::memcpy(vertices->contents(),initial.vertices,draws*perFace*16);
        RenderPass pass;
        pass.color0=target.get(); pass.load=LoadAction::kClear;
        pass.clearColor[0]=16.0/255; pass.clearColor[1]=8.0/255;
        pass.clearColor[2]=8.0/255; pass.clearColor[3]=1;
        pass.depth=depth.get(); pass.depthLoad=LoadAction::kClear;
        pass.depthStore=StoreAction::kStore; pass.clearDepth=1.0;
        Draw draw;
        draw.vertexCount=perFace; draw.viewport=Viewport{0,0,static_cast<double>(renderSize),static_cast<double>(renderSize),0,1};
        draw.cullMode=0; draw.depth.compare=1; draw.depth.write=true; // LESS, write Z
        render::Options options; options.a630=true;
        options.blendZsa=true; options.tailDepthFlush=true;
        options.tailCcuFlush=true; options.tailCacheFlush=true;
        for (unsigned f=0;f<draws;f++) {
            const auto& frag=f==0?fs:depthFs[f-1];
            const auto& tbl=f==0?table:depthTables[f-1];
            uint32_t code[32]; std::memcpy(code,fsWords,sizeof(code));
            const uint32_t color=cubeColors[f];
            code[0]=f32bits(float((color>>16)&255)/255);
            code[2]=f32bits(float((color>>8)&255)/255);
            code[4]=f32bits(float(color&255)/255);
            std::memcpy(frag->contents(),code,sizeof(code));
            Bindings vb; vb.buffers={Binding{vertices.get(),f*perFace*16}};
            if (!render::encode(stream,program(),pass,draw,vb,{},vs->gpuAddress(),frag->gpuAddress(),
                                tbl->gpuAddress(),static_cast<uint8_t*>(tbl->contents()),why,options)) return false;
            // Each encoded pass flushes color, depth and UCHE, and waits.
            // Separate tables prevent an earlier draw's timestamp satisfying a later wait.
            pass.load=LoadAction::kLoad; pass.depthLoad=LoadAction::kLoad;
        }
        if (stream.size()*4>commands->bo().size()) { *why="depth command buffer overflow"; return false; }
        std::memcpy(commands->contents(),stream.words().data(),stream.size()*4);
        return true;
    }
    std::vector<const Bo*> buffers() const {
        std::vector<const Bo*> b{&target->buffer()->bo(), &vs->bo(), &fs->bo(), &vertices->bo(),
                                 &indices->bo(), &table->bo(), &commands->bo()};
        if (depth) b.push_back(&depth->buffer()->bo());
        for (const auto& v:depthFs) if (v) b.push_back(&v->bo());
        for (const auto& v:depthTables) if (v) b.push_back(&v->bo());
        if (fsAlt) b.push_back(&fsAlt->bo());
        if (tableAlt) b.push_back(&tableAlt->bo());
        return b;
    }
    int submit(Gpu& gpu) {
        std::vector<BoUse> uses;
        for (auto b : buffers()) uses.push_back(BoUse{b, true});
        uint32_t fence = 0;
        int e = gpu.submit(0, commands->bo(), 0, uint32_t(stream.size()), uses, &fence);
        if (e == 0) e = gpu.wait(0, fence, 3000000000ll);
        if (e == 0) e = gpu.cpuPrep(target->buffer()->bo(), 1 /* MSM_PREP_READ */, 3000000000ll);
        return e;
    }
};
// Avoid edges (top-left fill rule). Full image checks are in the kernel too.
inline bool covered(unsigned mode, unsigned x, unsigned y) {
    if (mode == 1) return y > x;
    if (mode == 2) return true;
    return x >= 16 && x < 48 && y >= 16 && y < 48;
}
inline bool sameColor(uint32_t actual, uint32_t expected) {
    for (unsigned c=0; c<4; ++c) {
        int a = (actual >> (8*c)) & 255, b = (expected >> (8*c)) & 255;
        if (a-b > 1 || b-a > 1) return false;
    }
    return true;
}
}
