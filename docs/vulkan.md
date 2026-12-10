# Vulkan

The enhanced build gets a native Vulkan renderer: the renderer's own functions calling Vulkan where the original
calls Direct3D 11. There is no translation layer (no DXVK or anything like it), no Direct3D interface implemented on
top of Vulkan, and nothing converted while the game runs. The faithful build stays Direct3D 11, as the original.

The design is the one `lizardpeter/black-ops-3-decomp` and `lizardpeter/black-ops-2-decomp` use (their
docs/vulkan.md); the device and the shader converter were taken from them and adapted to Ghosts. Nothing is switched
over yet. This page says where Vulkan goes in, what exists, what has been tested and how, and what is left, in order.

## The seam

The Store build calls Direct3D through interface pointers, inline, wherever it needs to, so a Vulkan device can't sit
under the original code. The functions that make those calls are rebuilt, and the enhanced build's versions call a
`GfxDevice` (`enhanced/gfx_vk`) instead. Everything above them (scene, culling, draw lists, materials, the backend's
frame) never calls Direct3D; it only stores the pointers the device layer hands back and passes them back down, and
keeps running from the exe unchanged.

Ghosts keeps the device, the immediate context and the swap chain in one global struct, `dx` (`14A37D620`:
device +0x08, context +0x10, `windows[0].swapChain` +0x7CE0; include/gfx_d3d/r_dx.h), and a backend state's
context is `GfxCmdBufState.prim.device`, at offset 0.

### How big it is

`tools/renderer/d3d11_calls.py` finds every Direct3D and DXGI call in the Store build and the function it is in
(`analysis/iw6mp64_MSStore_ship/renderer/`, generated; the tool's header says how objects are typed). The renderer
is in two address ranges, `140340000`-`140370000` and `140600000`-`140690000`.

| | |
| --- | ---: |
| Functions that call Direct3D or DXGI | 207 |
| Their code | 87,108 bytes |
| Calls | 568: 255 on a device context, 79 on the device, 3 on the swap chain, 231 on other objects (mostly `Release`) |
| Rebuilt and verified so far (`--progress`) | 121 functions (58.5%), 36,604 bytes (42.0%), 288 calls (50.7%) |

Much more of the boundary is already rebuilt than in BO3 (11.6% there), because the frame, present and state work
(docs/frame.md, docs/renderer.md) went through these functions first.

## The design

`enhanced/gfx_vk` is plain Vulkan 1.3, called through its own function table (`vk_api.h`); the loader
(`vulkan-1.dll`, which the GPU driver installs) is opened by name at start-up. The Khronos headers are in
`include/_external/vulkan` (1.3.275). What Direct3D 11 did implicitly and what the device does instead:

| Direct3D 11 | The Vulkan device |
| --- | --- |
| State set piece by piece, combined at each draw | A **pipeline** per combination of what is in force (shaders, vertex layout, blend, depth-stencil, rasterizer, target formats), built the first time; viewport, scissor, stencil reference, topology and strides are dynamic. |
| Slots per stage: `b#`, `s#`, `t#`, `u#` | One **descriptor set per stage** (set = `GfxVkStage`): constants at bindings 0-15, samplers 16-31, textures 32-159 (Ghosts binds up to 128 per stage, `t0`-`t127`), read-write 160-167. |
| Constant buffers bound per stage | `UploadConstants(stageMask, slot, data, size)` binds one upload to the stages whose bits are set. |
| `Map(WRITE_DISCARD)` renames the buffer | A **per-frame upload ring**, mapped once; bound by offset. |
| Render targets bound and left bound | **Dynamic rendering**: a pass begins at the first draw after the targets change. |
| The driver keeps freed resources alive | **Retire lists**: destroyed when the frame slot comes round again, after its fence. |
| Clip space y up, clockwise front | Kept: the viewport is flipped (negative height). |

A slot past what the layout holds is an error the device reports (`GfxVk_SetError`), never a write past a table.

Direct3D returns 0 for a constant read past a buffer's end; the device has to give the same, which needs
`robustBufferAccess2` (the shader test runs with it).

### Shaders

The game ships only compiled shader model 5 bytecode (DXBC, `SHEX` chunks) in its technique sets; there is no
source and no compiler in the exe. Each shader is converted to SPIR-V once, ahead of time, by
`enhanced/gfx_vk/dxbc_spirv.cpp` (BO2's converter, extended), keeping Direct3D's semantics; later shaders can be
decompiled to readable source one at a time, replacing their converted versions.

`tools/shaders/extract.py` takes them out of the fastfiles into `.work/shaders` (game data: never committed), one
file per distinct shader; `tools/shaders/census.py` writes what they use to
`analysis/iw6mp64_MSStore_ship/shaders/census.tsv`. From the four zones that hold technique sets
(`techsets_mp_conflict`, `techsets_mp_alien_town`, `techsets_common_alien_mp`, `code_post_gfx_mp`):

| Stage | Distinct shaders |
| --- | ---: |
| Vertex (`vs_5_0`) | 2,517 |
| Pixel (`ps_5_0`) | 5,033 |
| Hull (`hs_5_0`) | 430 |
| Domain (`ds_5_0`) | 1,323 |

No compute shaders in these zones. What shader model 5 added over BO2's converter, all for vertex and pixel
shaders: the `SHEX` chunk, extended opcode tokens, `ftou`, `lod`, coarse and fine derivatives, `f32tof16`
(Direct3D rounds toward zero, done on the bits) / `f16tof32`, `bfi` / `ubfe` (Direct3D's definitions, built from
shifts and masks: SPIR-V's bit-field instructions leave the cases past bit 31 undefined), `SV_InstanceID`
(`InstanceIndex - BaseInstance`), `oMask`, and 2D array textures.

## What exists, and how it was checked

**The boundary map** (`tools/renderer/d3d11_calls.py`, above).

**The Vulkan device** (`enhanced/gfx_vk`): loader, instance and device, memory, frames, upload ring, retire lists,
swap chain, shaders and set layouts, state objects, pipeline cache, and `GfxDevice`.
- `tests/vulkan/run.py` runs it on Mesa's software driver (lavapipe) under the Khronos validation layer: a compute
  dispatch, three draws with different constants and states sampling a texture bound in slot 100, the frame read
  back pixel for pixel; and a swap chain acquired, presented and resized on a headless surface. It also compiles
  every gfx_vk source for Windows with the reconstruction's flags.
- Five deliberate mistakes were tried (stage mask ignored, 64 texture slots, the read-write binding at 96, no viewport
  flip, a state change ignored); all five fail the run.

**The shader converter.**
- All 7,550 vertex and pixel shaders convert, and every result passes `spirv-val --target-env vulkan1.3`.
- `tests/vulkan/test_shaders.py` runs each converted shader on lavapipe (`tests/vulkan/shader_runner.cpp`) and
  compares every output component with a reference interpreter written from Direct3D's specification,
  independently of the converter (`tools/shaders/sm4.py`, BO2's, extended to shader model 5). Four runs per shader
  with random constants, inputs and textures: signed; two positive ranges; whole-number constants, which loop
  counts kept in constants need. Pixel shader inputs change across the 2x2 quad by exact per-pixel steps, so
  derivatives are not all 0. All 14 constant buffer registers, each bound with exactly its declared rows, reading 0
  past them as Direct3D does (`robustBufferAccess2`).
- Skipped, per run: a component whose reference value is a NaN or a moving infinity, is ill-conditioned (moves with
  the last bits of a logarithm), or depends on a choice Direct3D leaves to the implementation (the reference runs
  again making the other choice: a NaN's half-precision bits, the row a coarse derivative uses, the unclamped level
  of detail). A run whose loop doesn't end on its inputs isn't given to the device. Integer bits computed from
  inexact float arithmetic must fall within what the perturbed reference runs span.
- **Result: all 7,550 agree on the device,** none undecided; 625,332 components compared, 1,244 skipped.
- `tests/vulkan/synthetic.py` writes five small shaders for what random inputs don't reach in the game's shaders
  (coarse and fine derivatives, `oMask`, `lod`, `bfi` / `ubfe` past bit 31 and with width 0, half-precision edge
  values). They are generated, not game data, so CI runs them with the device test.
- Twelve deliberate mistakes in the new conversions, on 57 game shaders that use them plus the synthetic ones:
  eleven caught (`bfi` without its mask, instance id without `BaseInstance`, `oMask` ignored, `lod`'s x and y
  swapped, coarse x and y swapped, `f32tof16` rounding to nearest, its sign dropped, no clamp at 65504,
  `f16tof32` from the high half, `ftou` as `ftoi`, `ubfe` without the width-0 case). The twelfth, a shift left
  unclamped at 32, is undefined in SPIR-V and happens to give the right answer on lavapipe.
- One fault found on the way: Direct3D converts to half precision **rounding toward zero**; the converter had used
  `PackHalf2x16`, whose rounding Vulkan leaves to the implementation (lavapipe truncates, so it agreed there; a GPU
  rounding to nearest would not). The conversion is now done on the bits.

**Not done or not checked:**
- **No game function calls the Vulkan device yet,** and none can until the whole boundary has one.
- The device has only run on the software driver, never on a GPU or on Windows.
- Hull and domain shaders (430 and 1,323) don't convert yet: the hull shader's control-point, fork and join phases
  become one tessellation control shader. The game uses `ubfe` and `f16tof32` only there; the synthetic shaders run
  them already.

## The work, in order

1. **Hull and domain shaders** in the converter, and the reference interpreter for them.
2. **Rebuild the rest of the boundary in `src/`,** verified function by function: 86 functions to go.
3. **The enhanced versions of the device-layer functions,** each calling `GfxDevice`.
4. **Switch-over,** behind a setting until it matches: the main menu first, then a map.
