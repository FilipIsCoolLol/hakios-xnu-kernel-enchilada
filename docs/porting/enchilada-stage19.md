# Enchilada A630 Stage 19: first real 3D triangle

## Scope and current boundary

Stage 18F is a confirmed GPU-driven **2D blitter** showcase.  Its triangles
are scanline fills, not rasterized 3D primitives.  It must remain selectable
and unchanged with `adreno=18F`.

Stage 19 begins the real 3D path.  `adreno=19A` currently performs only a
gated preflight.  It confirms the Stage 17 command processor/SMMU state, the
GMU chip ID, an idle ring, the private 1080x2280 linear render target, and the
CPU presentation geometry.  It does not submit a 3D packet, write a target
pixel, or alter panel/DPU state.

The conservative boundary is deliberate: `CP_DRAW_AUTO` or
`CP_DRAW_INDX_OFFSET` alone is not a triangle.  On A6xx, a valid draw needs a
matching IR3 vertex shader, fragment shader, shader-load packets, state-group
registers, vertex fetch/decode configuration, viewport/scissor, render-target
state, and cache/fence completion.  Guessing any of those on physical hardware
can hang the CP.

## Confirmed Enchilada prerequisites

- Hardware: OnePlus 6 (Enchilada), SDM845, Adreno 630.
- The booted GPU profile uses GMU chip ID `0x06030100`; the device tree’s
  related raw ID is `0x06030001`.
- Stage 17 has physically completed the CP memory-write proof.
- Stage 18F has physically rendered, CPU-read back, and presented its private
  `1080x2280` BGRA linear target at IOVA `0x02000000`.
- The target is CPU-copied to XNU’s existing framebuffer by
  `MiniIOMobileFramebufferShow`; it is not direct DPU/DSI scanout.
- Stage 19A reuses only those established prerequisites.  It adds no PM4
  command submission.

## Upstream evidence recorded for the next stage

The temporary research checkout is Mesa commit
`d6231a08ba3ac2816b0a1edebc98a163d3247dce`.  Its Freedreno reference log
`src/freedreno/tests/reference/fd-clouds.log` identifies `gpu_id: 630` and
contains a genuine A630 draw.  The capture demonstrates:

- `CP_SET_DRAW_STATE` feeding coherent groups rather than isolated register
  writes;
- a `12`-byte `FMT6_32_32_32_FLOAT` vertex fetch;
- shader program bases loaded with `CP_LOAD_STATE6_GEOM` and
  `CP_LOAD_STATE6_FRAG`;
- vertex/fragment shader state, VPC, GRAS, RB, and PC configuration;
- a final `CP_DRAW_INDX_OFFSET` submission.

The capture’s virtual addresses, target dimensions, shader payloads, and
binning/tile allocations are **not portable** and must not be copied into the
phone.  It is a register/ordering reference only.

## Required Stage 19B work before the first triangle

1. Obtain a minimal, auditable A630 IR3 vertex+fragment shader pair that emits
   clip-space position and a constant opaque color.  Keep source, generated
   words, compiler version, and checksum in-tree.
2. Allocate and map separate Enchilada-owned buffers for vertices, VS, FS, and
   state groups.  Give each an unused IOVA and verify it with CB0 ATOS before
   CP submission.
3. Build the sysmem-only state groups from Mesa’s A630 sequence.  Do not reuse
   the capture’s addresses or assume its binned/GMEM setup.
4. Submit one three-vertex draw into the existing private target, then use the
   established color/cache events, ring-idle polling, SMMU-fault check, and
   CPU pixel readback.
5. Present only after readback proves both an expected triangle pixel and an
   expected background pixel.  Hold briefly for a camera observation.

## Invocation

Use `adreno=19A` for the current no-draw prerequisite check.  It intentionally
does not accept a numeric stage above 17: numeric compatibility stays capped
at Stage 17, while named stages remain explicit.
