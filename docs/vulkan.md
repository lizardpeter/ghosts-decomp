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
is in three address ranges, `1401A9000`-`1401B8000` (the Store build's additions linked with the middleware),
`1403488B0`-`140370000` and `140600000`-`1406A0000`. Below `1403488B0` is client and online code, whose virtual calls
(scalar deleting destructors at slot 0) only look like `IUnknown` ones; in the first range, the GameWorks libraries'
own objects are left out by name (see "The boundary grew" below).

| | |
| --- | ---: |
| Functions that call Direct3D or DXGI | 233 (2 of them never reached by the Vulkan build) |
| Their code | 100,216 bytes |
| Calls | 685: 312 on a device context, 79 on the device, 3 on the swap chain, 291 on other objects (mostly `Release`) |
| Rebuilt and verified (`--progress`) | 231 functions (99.1%), 96,665 bytes (96.5%), 625 calls (91.2%): all but the 2 never reached |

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
`robustBufferAccess2` (the shader test runs with it). The renderer enables it (`VK_EXT_robustness2`, with
`robustBufferAccess`) where the GPU has it, which every current Windows driver does; without it such a read is
undefined. Raw and structured buffer accesses don't depend on it: the converter bounds each one itself.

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

`patch_code_post_gfx` (the update's replacement post effects, which the table above doesn't count) adds 12 pixel and
4 vertex shaders of its own. Four needed more: the motion blur depth masks write `oDepth` and SMAA's edge detection
`oDepthLE` (conservative depth), and two use `rcp`. `oDepth` is `FragDepth` with `DepthReplacing`, clamped by the
pipeline to the viewport's depth range as Direct3D does (depth clamp always on, the clip kept apart with
`VK_EXT_depth_clip_enable`); `oDepthLE` / `oDepthGE` add `DepthLess` / `DepthGreater` and clamp a value on the wrong
side of the interpolated depth to it, as Direct3D does. `tests/vulkan/test_engine.cpp depth` checks all of it with
occlusion counts; the 16 agree with the reference on their colour outputs.

### Hull and domain shaders

Ghosts tessellates displaced and subdivided surfaces: 429 triangle hull shaders from one family (three control points
passed through, one fork phase computing the factors after frustum and back-face tests), one quad subdivision hull
shader (sixteen control points, a control-point phase, factors and edge flags from raw buffers), and 1,323 domain
shaders. How they become Vulkan's two tessellation stages (`enhanced/gfx_vk/dxbc_spirv.cpp`):

| Direct3D | Vulkan |
| --- | --- |
| Hull shader: control-point, fork and join phases | One tessellation control shader. Each phase is a function with its own registers. Every invocation runs the control-point phase for its own output control point (or copies its input control point when there is no such phase); after a barrier, invocation 0 runs each fork and join phase instance in turn. |
| Patch constants (the fork phases' `o#`) | Private registers while the phases run, then copied to `Patch` outputs at location 31 − n. Control-point registers are at location n, and conversion fails if the two would share a location, because not every validator gives `Patch` variables a location space of their own (spirv-val does, glslang's linker doesn't). |
| `SV_TessFactor`, `SV_InsideTessFactor` | `TessLevelOuter` / `TessLevelInner`, in the same edge order (u = 0, v = 0, then w = 0 or u = 1, v = 1; [Microsoft](https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/sv-tessfactor)), clamped to `dcl_hs_max_tessfactor`. |
| Domain, partitioning, output primitive | Execution modes: the domain on both stages, spacing and winding on the control shader, as Direct3D declares them on the hull shader. Integer partitioning is `SpacingEqual`; pow2 partitioning (no Vulkan equivalent) is refused, and the game doesn't use it. |
| `vDomain`, `vPrim`, `vOutputControlPointID`, `vForkInstanceID` | `TessCoord`, `PrimitiveId`, `InvocationId`, the instance the entry point is running. |
| `ld_raw` on a raw buffer (`ByteAddressBuffer`) | A read-only storage buffer of uint; a word past its end reads 0, as in Direct3D. |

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
- **Result: all 7,550 agree on the device,** none undecided; 625,780 components compared (the synthetic shaders
  included), 1,244 skipped.
- `tests/vulkan/synthetic.py` writes five small pixel shaders for what random inputs don't reach in the game's shaders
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

**Compute shaders** (`tests/vulkan/compute_shaders.py`, run by `tests/vulkan/test_engine.cpp compute` through the
renderer as the engine drives it: D3D11 buffers with raw and structured views, UAVs, a constant buffer, Dispatch,
the UAVs read back). Five shaders written from the token format, each result computed in the script from Direct3D's
definitions: raw buffers (vThreadID, a constant buffer, a read past the end giving 0 and a write past it ignored),
structured buffers (vThreadGroupID, vThreadIDInGroup, the one-component vThreadIDInGroupFlattened), shared memory
raw and structured across a `sync`, atomics on u and g registers with the imm_ forms' returns compared sorted, and
`udiv` (by 0 too), `umul`, `umad`, `countbits`, `bfrev`, `firstbit_lo / hi / shi`, `ibfe`, `bufinfo`. All pass on
lavapipe under the validation layer. Fourteen deliberate mistakes tried, thirteen caught: thread id built-ins swapped,
the structured stride ignored, the barrier dropped, imm_ atomics returning the operand, `firstbit_hi` counted from the
wrong end, `udiv` by 0, `ibfe` shifting logically, one-component operands read past x, an exchange done as an add,
`imin` done unsigned, structured views' element size, a staging buffer mapped before its copy finished, `bufinfo`
of a structured buffer in bytes. The thirteenth, a store past a buffer's end unguarded, is discarded by the device's
robust buffer access anyway. On the way: a structured or typed buffer view's elements were taken as 4 bytes (its
range and first element now use the stride or the format's size); a staging buffer's Map(READ) didn't wait for the
copy into it; a one-component source operand read its x only for the first destination component.

**Hull and domain shaders.**
- All 1,753 convert, and every result passes `spirv-val`.
- The same test runs them on lavapipe. A hull shader is the control shader between a harness vertex shader
  (`tests/vulkan/tess_vertex.vert`, two patches of the case's control points) and a harness evaluation shader
  that writes what it receives (levels, patch constants, output control points) to a buffer. A domain shader is the
  evaluation shader behind a harness control shader that gives it one patch and fixed, uneven levels, in point mode;
  a first draw captures the domain points, so the reference runs at the points the device evaluated
  (`tests/vulkan/tessellation.py`).
- The reference interpreter runs the phases as Direct3D defines them: the control-point phase once per output
  control point, each fork and join instance in turn, the levels clamped to the declared maximum, and the patch
  culled when an edge factor is not above 0.
- Random control points are culled by every Ghosts hull shader before it computes anything. On two of the four runs
  the control points get values like the game's: clip-space positions inside the frustum in registers named for
  them, and small whole numbers in integer registers (a nonzero flag zeroes an edge). When both patches are still
  culled, the inputs are drawn again (up to eight times, alternating with constants as small whole-number bits, which
  the subdivision shader reads as an offset), the reference choosing; both sides then run on the inputs chosen. A
  shader with every patch culled in every run would stay undecided.
- Each domain shader run also checks the device's tessellator against Direct3D's factor order: on the uneven
  levels, the edge with u = 0 must have outer level 0 + 1 points, and so on.
- **Result: all 1,753 agree on the device,** none undecided; 1,911,335 components compared, 280,225 skipped.
- Two synthetic hull shaders (triangle and quad) put what the game's shaders don't reach into the outputs: each
  factor from a different control point (so a swapped edge shows), factors past the declared maximum, raw buffer
  reads with a swizzle and at an address from the primitive id, a control-point phase reading its input at the
  output control point id.
- Nine deliberate mistakes in the tessellation conversion: eight caught (triangle edges 0 and 1 swapped, quad inside
  factors swapped, pass-through copying control point 0, the control-point phase writing control point 0, u and v
  of the domain point swapped, `ld_raw` ignoring the swizzle, the primitive id read as 0, the clamp at 64 instead of
  the declared maximum). The ninth, no barrier between the control-point and fork phases, gives the right answer
  on lavapipe, which runs a patch's invocations together; no Ghosts fork phase reads output control points.

**Not done or not checked:**
- The device has only run on the software driver, never on a GPU or on Windows.
- Converted hull and domain shaders now also run through the renderer the way the engine drives it (the
  engine-level test's tessellation mode, below), which checks the triangle winding: `output_triangle_cw` as
  `VertexOrderCw`, with Vulkan's default upper-left domain origin and the renderer's flipped viewport, keeps a
  clockwise triangle front-facing under Direct3D's default culling, as Direct3D's own samples rely on. Only synthetic
  shaders run that way; the game's hull and domain shaders have only run in the test runner.

## The Vulkan build

`tools/build_recon.py --build iw6mp64_MSStore_ship --enhanced --vulkan` links `enhanced/gfx_vk/` into its own DLL
(`build/iw6mp64_MSStore_ship/enhanced-vulkan/`), with `IW6_VULKAN` defined. Its functions replace the faithful ones
and, since its objects link first, the Direct3D enhancements in `enhanced/gfx_d3d/` (flip model, frame latency) too.
Until it draws the whole game it is a second build: the enhanced build people run (`--enhanced` alone) is Direct3D 11
and doesn't change, because a renderer can't be half one API and half the other. At switch-over it becomes the
enhanced build and the Direct3D-only enhancements are retired (black-ops-2-decomp did the same).

The engine keeps the renderer's objects where it kept the Direct3D ones (`enhanced/gfx_vk/vk_renderer.h`):
`dx.d3d11device` holds `&gfxVkEngineDevice`, `dx.immediateContext` `&gfxVkImmediateContext` (a worker's deferred
context is a `GfxVkEngineContext` of its own, `vk_engine.h`), `dx.windows[0].swapChain` `&gfxVkEngineSwapChain`, and
every buffer, texture, view, state object, shader, input layout, query and finished command list is a renderer
object (`vk_objects.h`). Each of these begins with a table where a Direct3D object keeps its interface table. The
engine's code is rewritten so that nothing calls through it, so a call that lands there is engine code that still
talks to Direct3D: slots 1 and 2 (`AddRef`, `Release`) keep the object's reference count, which has Direct3D's
meaning, and any other slot is a fatal error naming the slot and the caller's address (`R_VkStrayCall`). A missed
function shows up as that error, not as a crash somewhere else.

Each Vulkan version keeps the engine-side state the faithful function keeps, line for line, and replaces only the
Direct3D work with the renderer's (`vk_engine.h`: the context calls, object creation, descriptions). Most were
written by turning each `ComCall` of the faithful source into its renderer call, with a script kept outside the
repo, then checked and finished by hand where the call has no one-to-one counterpart:

- **The swap chain.** The engine draws into a back buffer of the renderer's own, an R8G8B8A8_UNORM texture at the
  swap chain's size whose views may also be sRGB (`R_InitFrameBufferRenderTarget` makes both views); `Present`
  copies it onto the swap chain image with a blit, which also converts to the swap chain's format. Fullscreen
  (`r_displayMode` "fullscreen") is exclusive where the driver has `VK_EXT_full_screen_exclusive`: `R_CreateGameWindow`
  makes a borderless window over the monitor `r_monitor` names, `enhanced/gfx_vk/r_fullscreen.cpp` sets the monitor's mode and
  asks for the display, and the thread that presents makes the swap chain again and takes it before its next frame
  (docs/enhancement-display-timing.md). Without the extension the window stays borderless and the present scales the
  picture from the chosen resolution to it. `RB_SwapBuffers` always presents itself and never hands the present to
  `MainWndProc`. The game still learns that its window gained or lost the focus from `WM_USER`, which `RB_SwapBuffers`
  posts after an activation: the window has a procedure of its own (`enhanced/gfx_vk/win_wndproc.cpp`) that handles that
  message, giving the display back or taking it again, and gives every other one to the rebuilt `MainWndProc`. A device reset asks for the swap chain again at the window's size, and a sync interval that differs from
  the swap chain's v-sync (`r_vsync`) for one with the other present mode; either is made at the start of the next
  frame. A window that is resized, minimized or otherwise out of date is not an error: the swap chain is made again
  before the next acquire (once more if the acquire itself finds it out of date), and a frame without an image (a
  minimized window) is drawn and submitted but not presented. The engine's back buffer keeps the engine's size;
  the blit scales it to the window's.
- **Adapters and displays** still come from DXGI, which is how Windows lists them: `R_ChooseAdapter` keeps its DXGI
  enumeration and only loses the Direct3D feature-level probe, `R_EnumDisplayModes` is the faithful one, and the
  adapter memory queries (140630CA0, 140630D20) describe the adapter `R_ChooseAdapter` picked. No Direct3D object is
  made. `GfxVk_Init` picks the Vulkan device itself.
- **NVIDIA's libraries.** The GameWorks libraries (APEX particles, MultiRes, PSM, HairWorks, HBAO+, TXAA) all draw
  with Direct3D themselves, so the Vulkan `sub_1401AAEF0` registers their load dvars and loads none; every user checks
  the handle, so their start-ups (`sub_1401AAB70`, `sub_1401AAD20`, faithful) are never reached. NVAPI's four
  Direct3D entry points (`enhanced/gfx_vk/nvapi.cpp`) report "not supported", which every caller already handles.
  `sub_140631850` (AMD CrossFire through AGS) is only called by the faithful `R_CreateDevice`.
- **Found outside the boundary's address ranges:** `MainWndProc`'s swap chain calls (above) and 140696900 (releases
  the frame capture's staging copy; `enhanced/gfx_vk/rb_backend.cpp`). `tools/renderer/d3d11_calls.py` only types
  calls on `dx`'s own fields, so an indexed `dx.windows[i].swapChain` escapes it; the stray-call table is the net
  for anything else.

A shader's pipelines are destroyed with it (the cache is keyed by shader ids, which aren't reused, so they would
otherwise pile up map after map until the table is full).

Known gaps, each to close before switch-over:
- **Compute shaders** (GPU skinning, `cs_skinning.hlsl`, while `r_useComputeSkinning` is on, its default; Catmull-Clark
  subdivision, `subdiv.hlsl`, `r_subdiv`, on by default; 38 in `code_post_gfx_mp`, 31 more in `patch_code_post_gfx`,
  loaded by name at start-up by 14063B250) now convert: `cs_5_0` with raw and structured buffers on t and u registers,
  thread group shared memory, the thread ids, `sync`, the atomics, `bufinfo` and the integer instructions compute code
  uses (below). `tools/shaders/extract.py` takes them out of the zones with the technique sets: 38 distinct programs
  (the patch zone's 31 are copies of the base zone's). 35 compile and pass `spirv-val`; the subdivision shaders
  write indexable temps at computed indices (a write outside the array is dropped, as Direct3D does: checked by
  `tests/vulkan/synthetic.py`'s `indexed_writes`). The other 3, `cs_bsp_tessfactors.hlsl`, use a typed UAV
  (`RWBuffer<uint>`) and are refused by name; the PC executable never names them (its strings list the other 35)
  and creates only raw and structured UAVs, so they are console code. The 35 agree with the reference
  (`tests/vulkan/test_compute_shaders.py` on the extracted shaders: `sm4.py` now runs compute shaders, a lane
  per thread; `tests/vulkan/compute_runner.cpp` dispatches them on the device without robust buffer access, so a
  missing bounds check would show). Eight runs each, two thread groups, constants and buffers of whole numbers,
  floats or both; about two million UAV words compared. Not compared: a word two threads write with different
  values, and what a thread writes after reading a word another thread writes (the subdivision passes read and
  write one buffer; on random indices threads collide). Deliberate mistakes caught: an out-of-range indexable temp
  write kept, an out-of-range buffer read giving 7, a store's words shifted. Game data, so not in CI.
  Denormals: Direct3D flushes float32 denormals to a signed zero on the input and output of every float operation,
  moves excepted. Where the GPU has `shaderDenormFlushToZeroFloat32` (Vulkan 1.2 float controls) the renderer
  converts every shader with `DenormFlushToZero` for 32-bit floats (`SHADER_FLAG_FLUSH_DENORMS`); registers are
  integers, so a move still keeps one. One difference stays: SPIR-V also flushes a denormal read from a float
  input (a vertex attribute or an interpolant) that the shader only moves. Without the feature the GPU's own
  handling applies. lavapipe hasn't it and keeps denormals, as the reference does, so the tests run the shaders
  without the mode; `tests/vulkan/test_shaders.py` validates every shader converted both ways.
- **The boundary grew.** The map first covered only the renderer's main address ranges; reading what lies outside
  them found more device-layer code reached in ordinary frames: the compute command helpers (1401AC0F0-1401ACDD0),
  the texture memory accounting every image creation and release goes through (1401AFEA0), hull shader constant
  buffer 5 in R_InitCmdBufState (1401ABDC0), the subdivision draws (1401B32B0, 1401B6170-1401B7020) and more back end
  draw helpers (140690180-140692CA0, the frame capture's 140696900). `tools/renderer/d3d11_calls.py` now includes
  1401A9000-1401B8000 and runs the back end to 1406A0000, leaves out the functions there whose calls are the
  GameWorks libraries' own objects (`NOT_DIRECT3D`, each read), and counts apart the Direct3D code the Vulkan build
  never reaches (`UNREACHABLE`: the GameWorks start-ups and HairWorks / PSM drawing, the CrossFire check). The
  compute helpers, 1401ABDC0, 1401AFEA0 and the subdivision draws (gfx_d3d/r_subdiv.cpp's drawing part: the
  tessellation constants, the patch and face bindings for static, rigid and skinned surfaces, pixel shader constant
  buffer 10), and the back end's list draws (R_TessBModel 140690180, R_TessTrianglesList 140691A00,
  R_TessParticleCloudList 1406911B0, R_TessSparkSurfList 1406913F0, R_TessXModelSkinnedDrawSurfList 140692450 and
  its subdivided form 140692CA0) and 140696900 are rebuilt, verified and have Vulkan versions: nothing reachable is
  left to rebuild. Only the two `UNREACHABLE` functions stay Direct3D; reaching one would stop the game with the
  stray-call error naming it.
- No MSAA; no
  geometry shaders (the game has none); instance step rates above 1 are ignored (the game's input layouts use
  none); the GameWorks effects are off. It has run in the game on a software driver ("Running it in the game",
  below), not yet on Windows or a real GPU.

`tests/vulkan/test_engine.cpp` (run by `tests/vulkan/run.py` on lavapipe under the validation layer) drives the
renderer the way the engine's functions do, through `vk_engine.h` only: Direct3D 11 descriptions, shader model 5
bytecode (`tests/vulkan/engine_shaders.py`), Map with WRITE_DISCARD on a dynamic constant buffer from the immediate
context and from a worker's deferred one whose finished list is executed after it, a scissored draw, an event query,
a staging copy mapped for reading and checked pixel by pixel over several frames, OMGetRenderTargets; Direct3D's
AddRef and Release through an object's table and the report of any other call or of a foreign pointer; every object,
byte of memory and pipeline gone once released. A second mode puts the engine's back buffer on a swap chain (a
headless surface) with both its views, turns v-sync on through the sync interval and asks for a new size as a reset
does. Four deliberate mistakes in `vk_engine.cpp` (scissor rectangle's left and top swapped, constant buffers bound
to the wrong stage, a finished list not executed, the worker's ops moved the wrong way) all fail it. A third mode
tessellates: a three-control-point patch list through vertex, hull, domain and pixel shaders made from shader model 5
bytecode, the hull shader's factors and the domain shader's offset each from its own stage's constant buffer 0,
Direct3D's default culling (back faces, clockwise front). A plain draw of the clockwise triangle is the control;
`output_triangle_cw` at factors 1, 4 and 7 must draw it (moved by the offset, every inside pixel's colour its
barycentric coordinate within 3/255), `output_triangle_ccw` and a factor of 0 must draw nothing. Five deliberate
mistakes (the converter's cw and ccw swapped, the hull or the domain stage's constant buffers bound to another stage,
the front face reversed, the viewport not flipped) all fail it.

`tests/vulkan/engine.py` runs the Vulkan build's engine-side functions in the differential tests' emulator, with the
renderer's entry points faked and logged (the emulator has no Vulkan), and checks what they leave in the engine's
state; the renderer itself runs on a real driver in `tests/vulkan/run.py`. `R_CreateDevice`: 4 tests, and the 7
deliberate mistakes tried (v-sync on, MSAA left on, r_multiGPU on, the second AMD vendor id missed, deviceLost,
the swap chain slot or the created flag not set) all fail them.

**Occlusion queries** count samples. Each frame slot has a pool of 4,096 occlusion queries (`GfxVkFrame::occlusion`),
reset when the slot's command buffer begins; a query takes the next one when its Begin is replayed and is noted
against it, so that when the slot comes round again the counts still unread are copied into their queries before
the reset (the engine's flares read theirs up to four queries later). Begin and End are recorded outside rendering,
so a query spans its draws whatever targets they use; a query still counting when the commands are submitted (a
wait in mid-frame, or present) ends there, since Vulkan keeps a query in one command buffer. A predicate answers
whether any sample passed. Until this, every occlusion query answered 1 sample, which the flare code
(`RB_OcclusionQuery...`, `rb_query.cpp`) reads as 1/256 visible: flares were all but invisible. The engine test's
occlusion mode checks exact counts (2,048 for a half-target draw, 0 behind the depth buffer), the predicates, a
count read after its pool was reset, a query split by a mid-frame wait, a query begun again and one released unread;
five of six deliberate mistakes fail it (the sixth, not clearing the cached count at Begin, changes nothing: End
clears it too). GetData on a query never ended (or begun and not ended) answers `DXGI_ERROR_INVALID_CALL`, as Direct3D 11 does
(Wine's d3d11 conformance tests check it on Windows); it had answered S_FALSE, on which RB_SwapBuffers' and
14067D210's fence loops (`while (GetData(fence) == S_FALSE)`) would have spun for ever on the first frame, before any
of the 32 fences was issued.

**Dynamic buffers keep Direct3D's binding semantics.** A Map(WRITE_DISCARD) gives a dynamic buffer new memory (a
ring allocation for a constant buffer, another copy for a vertex or index buffer); in Direct3D the draws after it
see the new contents through the binding already made. The engine relies on it: it binds
`dx.precompiledConstantBuffer` once and maps it for every model piece. The renderer recorded a binding's memory when
it was made, so every piece after the first would have drawn with stale (or, the first time in a frame, no)
constants. Each command list now keeps the buffers bound to it (constants per stage and slot, vertex streams, index
buffer); a buffer's Unmap after a discard records those bindings again (`GfxVkCmd_BufferRenamed`). Direct3D renames
a buffer for the context that discards it, and the engine's workers map the shared constant buffers on their own
deferred contexts (65 per frame) at once, so a dynamic constant buffer's renamed memory belongs to the context that
mapped it (`GfxVkCmd_MapConstants`): that context's bindings use it, other contexts' don't see it until they bind
the buffer after its Unmap (they then get its last contents). A dynamic
constant buffer keeps its last contents (its shadow) for the frames it is bound in without a new map: present
records its bindings again into the new frame's ring, and binding it in a later frame copies the shadow there.
The engine test's rename mode draws after two maps of a bound constant buffer, frames after a single map (with
other buffers written over the upload memory meanwhile), after binding it again, and after a discard of a bound
dynamic vertex buffer, and with a worker's map of the same buffer open while the immediate context maps, unmaps and
binds it; six deliberate mistakes (no rebinding at Unmap, none at present, no shadow copy at bind,
no shadow kept at Unmap, a vertex buffer's discard not noted, a context's own renamed memory ignored) all fail it.

## Running it in the game

`tools/renderer/package_vulkan.py` makes a package that runs the Vulkan renderer: the enhanced game's package
(`tools/offline/package.py`: 124 entry jumps) plus a jump at the entry of every function `enhanced/gfx_vk/` replaces
(237). Without them the exe goes on drawing with Direct3D 11, whatever the DLL holds.

It has run under Wine 9 on lavapipe (Mesa's software Vulkan driver, no GPU), 1280x720: start-up, the main menu, the
Prison Break load screen, the map, the team and loadout menus over the blurred game, spawning, walking, a weapon
in hand, and the HUD and minimap, about 3 frames a second. Chasm and Whiteout too, started by the command line alone:
firing, reloading, walking and mouse look (600 counts turned the view 5.94 degrees, as they should). Not yet: a real
GPU or Windows, the other maps, other players, a match's end or a window resize. What running it found, none of which
the tests had:
- **A Win32 import the exe doesn't have** (`GetModuleHandleA`) linked to a trap and crashed at the surface. A
  `--vulkan` build now fails when the renderer uses a symbol that would.
- **The frame's retired list and upload ring changed hands without their locks.** The render thread walked the list
  while the loading thread appended to it; loading a map crashed. (`test_engine.cpp loading`.)
- **Upload staging buffers waited for a frame to be freed,** and a level loads for minutes without one.
- **Six Direct3D calls left in the subdivided static models' Vulkan versions,** which `d3d11_calls.py` can't see (it
  reads the original). `tools/renderer/stray_calls.py` reads the linked DLL and fails on any function the game can
  reach that calls an interface; CI runs it.
- **No unwind tables** in the DLL, so Windows couldn't unwind through it when the engine leaves an error.
- **Shaders the first extraction missed.** Of 9,247 distinct programs in the start-up, common and Prison Break
  technique set zones, 60 were refused. `gather4` (FXAA, the depth of field mask), `resinfo` and uint textures (HUD
  outlines, thermal vision: the stencil, which Direct3D's view returns in green) and `SV_VertexID` (skinned motion
  vectors) were added. The 46 still refused are MSAA versions (the renderer leaves MSAA off), and the three
  console-only `cs_bsp_tessfactors` programs. A random 900 of the rest and all 245
  hull shaders agree with the reference (the whole set takes hours).
- **Shaders of the other maps.** The technique set zones of 34 more maps (all but Prison Break, Extinction's
  included) hold 50,837 further distinct programs. Six, the hull and domain shaders of displaced surfaces with four
  layers on `mp_chasm`, were refused: they use patch constant registers 16 and 17, which had no location.
  With locations counted down from 31 all of them convert to valid SPIR-V, and of a sample of 1,500 (250 hull, 250
  domain, 250 vertex, 750 pixel, two runs each) none disagrees with the reference; four are undecided, using input
  registers past v15, which the test doesn't provide.

### Compared with Direct3D

The same package without the Vulkan functions (`tools/build_enhanced.py`) runs under Wine too: wined3d draws the game's
own Direct3D 11 with Mesa's software OpenGL. It is a reference for testing only, and slower: a new view takes minutes
the first time, while its shaders compile. (It can't run the subdivision compute shaders, "Indexable temporary
registers not supported", and one tessellated program doesn't link, so subdivided surfaces have no reference.) Both
builds were stopped at the same places with the camera and the scene time held (a test-only patch of the running
process), and compared pixel by pixel: the load screen, the team menu over the blurred game, the spawn
view with the HUD, and four free views in Prison Break. What moves by itself (wind, clouds, flags, particles) was told
apart by capturing 14 frames and asking whether the reference pixel lies outside their range.

Everything that stands still agrees, mostly to the last bit: brightness, colour, shadows, fog, blur, foliage edges,
text and minimap. The one real difference was texture resolution. A view's reference to its buffer showed in the
buffer's `Release`, on whose 0 the engine counts the memory as freed (`R_ReleaseBuffer`), so 600 MB of freed model
buffers stayed counted, the video memory looked full, and the streaming never raised a texture (4,535 of 4,795
below their largest level, against Direct3D's 4,289; now the same 4,289). Reading the renderer beside it found
clears that ignored an sRGB view's conversion, render targets shifted down over an unbound slot, and targets the
pixel shader doesn't write left undefined. `test_engine.cpp targets` covers these.

### Under the validation layer

The Khronos layer loads for the Wine process with `VK_INSTANCE_LAYERS=VK_LAYER_KHRONOS_validation` (the Linux layer:
Wine's Vulkan calls the Linux loader). It found what lavapipe forgives and a GPU may not: two device features the
converted shaders need left off (demote to helper invocation, shader draw parameters), sRGB views of storage images,
a depth copy made as a colour image, and an unbound cube, 3D or integer texture slot given a 2D float image (now a
null descriptor). With those fixed, start-up, the menu and the whole map load give no error. Drawing the map under
the layer is **not checked**: the game with the layer needs more than the 8 GB test machine has and is killed as the
map appears. `tests/vulkan/run.py` runs with synchronization validation too, which found the swap chain image's
first and last layout transitions unordered against the acquire and the present.

### Outside the renderer

The first runs had help from a test kit: it set the two flags that say the stats arrived, and changed `direct_host`'s
`mapIsPreloaded` argument. P0060-P0062 replaced both with fixes, and `+direct_host` on the command line now starts
the match by itself, weapons included ([direct-connect.md](direct-connect.md), "A local match from the command line").

## Optimisation

The Vulkan build is compiled with `-O2 -fno-strict-aliasing -fwrapv` (`--optimize` does the same for the other enhanced
builds); everything else stays at `-O0`. In black-ops-2-decomp the unoptimised renderer ran at about 70 FPS on a laptop
where the original ran at 180. Two things to know:

- **Replaced functions stay replaceable.** A function in `enhanced/` replaces the one in `src/` at link time. A plain
  `-O2` inlines the `src/` one into callers in its own file, which then never reach the replacement (24 calls: raw
  mouse look, key bindings, the GDK entry point). `compile_replaceable` in `tools/build_recon.py` prevents it, and
  `tools/check_replaceable.py` (CI) compares the calls written in the source with those left in the objects.
- **Tests that write private variables need the `-O0` build.** Of the 152 enhanced tests, 19 fail on an `--optimize`
  build, all for that reason: the compiler stores a flag that starts true and is only ever cleared inverted, and splits
  or drops others from the link map. The other 133 pass, as do the Vulkan build's own emulated tests.

## The work, in order

1. **Rebuild the rest of the boundary in `src/`,** verified function by function: done (all 206, `--progress`).
2. **The enhanced versions of the device-layer functions,** each calling the renderer, in `enhanced/gfx_vk/` in files
   named after the original source files, under the original names (black-ops-2-decomp's layout): done for the
   whole boundary (above for how), the Vulkan build links, it runs from start-up into a map, and its picture there is
   Direct3D's. Next: more maps, and a real GPU.
3. **Switch-over,** behind a setting until it matches: the main menu first, then a map.
