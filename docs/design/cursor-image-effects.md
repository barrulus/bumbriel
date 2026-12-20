# Cursor platform: image sampling, live effects and scalable themes

Status: experimental implementation branch `feat/cursor-platform`, started on 2026-12-20. The SVG provider is ported from Mathew-D's contribution, with parsing/rasterization subsequently isolated in a helper process. Shared cursor-image sampling and live effects remain proposed. See the implementation record below for validation and remaining gates.

Build a tested cursor-image foundation that supports both read-only trails and effects on the live cursor. Keep cursor ownership and input policy centralized, with image acquisition, visual transformation and hardware/software presentation as explicit responsibilities. Establish pixel, lifecycle and performance tests first; then deliver each feature independently on that foundation.

The initial investigation started with [bumbriel #22](https://github.com/barrulus/bumbriel/issues/22), mirrored in [upstream #1288](https://github.com/noctalia-dev/umbriel/issues/1288): afterimages matching the user's actual theme, size and current cursor shape. The intended platform also includes [upstream #1270](https://github.com/noctalia-dev/umbriel/issues/1270): applying shaders to the displayed cursor itself, including motion-responsive transformation. The first version of this plan deferred that too far. Both are now first-class consumers of shared image handling, with separate rendering contracts and PRs. Scalable theme loading is a third, independently deliverable capability.

## Baseline and upstream history

Research baseline: bumbriel `49c5bee3`, containing upstream `c584df83`. The GitHub API reported `c584df83` as upstream main during this investigation. The merged PRs below are already ancestors of this checkout; they are foundations and regression requirements, not patches to import again.

The search covered closed upstream PRs matching `cursor` in their title/body/comments, plus closed PRs with `pointer` in the title. Relevant descriptions and discussions were read, with implementation paths checked locally. This is a targeted history review, not an audit of every input-related PR.

| Work                                                                                                                                                                                                                               | Disposition                                                  | Consequence for this plan                                                                                                                                              |
| ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| [#321: effect engine](https://github.com/noctalia-dev/umbriel/pull/321)                                                                                                                                                            | Merged                                                       | Extend the existing effect kind and renderer boundary.                                                                                                                 |
| [#369: cursor history and trail](https://github.com/noctalia-dev/umbriel/pull/369)                                                                                                                                                 | Merged                                                       | Reuse bounded history, damage of expired samples, and demand-driven frames. Maintainer changes avoided reapplying effects on every motion and improved curve geometry. |
| [#315: recorded hardware cursor pacing](https://github.com/noctalia-dev/umbriel/pull/315)                                                                                                                                          | Merged                                                       | Preserve source-output and cursor-metadata consumer gates. Its synthetic plane fixture proves pacing, not cursor pixels.                                               |
| [#1040: LINEAR cursor readback](https://github.com/noctalia-dev/umbriel/pull/1040)                                                                                                                                                 | Merged                                                       | Test NVIDIA's texture-only LINEAR case, native renderable formats, and SHM capture constraints. Keep work tied to image changes rather than pointer movement.          |
| [#1272: native screenshots](https://github.com/noctalia-dev/umbriel/pull/1272)                                                                                                                                                     | Merged                                                       | Reuse the cursor snapshot normalization and ownership patterns. Preserve screenshots when extracting any shared helper.                                                |
| [#1229: declarative cursor resolution](https://github.com/noctalia-dev/umbriel/pull/1229)                                                                                                                                          | Merged                                                       | Observe the resolved image. Do not add a competing cursor owner. Review caught a no-focus guard that broke native drag-source cursors.                                 |
| [#725: hidden cursor warps](https://github.com/noctalia-dev/umbriel/pull/725), [#856: touch hiding](https://github.com/noctalia-dev/umbriel/pull/856), [#529: hide/show actions](https://github.com/noctalia-dev/umbriel/pull/529) | Merged                                                       | An image cache must not resurrect a compositor-hidden pointer or its effects.                                                                                          |
| [#901: hidden pointer focus](https://github.com/noctalia-dev/umbriel/pull/901)                                                                                                                                                     | Merged                                                       | Preserve pointer-lock and confinement exceptions. Image availability and input focus are different state.                                                              |
| [#1106: shared hit test](https://github.com/noctalia-dev/umbriel/pull/1106), [#1127: hit-test reuse](https://github.com/noctalia-dev/umbriel/pull/1127)                                                                            | Merged                                                       | Avoid new scene walks, image copies or effects reconfiguration per motion event.                                                                                       |
| [#764: drag-source cursor](https://github.com/noctalia-dev/umbriel/pull/764)                                                                                                                                                       | Closed unmerged, superseded by `09f01c5e`                    | Its closure was not a rejection of cursor work. Preserve the existing drag-source ownership handling.                                                                  |
| [#1212: hidden-hover regression check](https://github.com/noctalia-dev/umbriel/pull/1212)                                                                                                                                          | Closed unmerged; equivalent fix already landed as `1a9a6d78` | Count events relative to the transition under test and verify negative controls. A historical event can otherwise make a broken test pass.                             |

Two adjacent reviews are useful. [#1108](https://github.com/noctalia-dev/umbriel/pull/1108), merged, introduced retained border-effect results; it is not evidence that cursor effects currently use the same result cache. [#354](https://github.com/noctalia-dev/umbriel/pull/354), closed by its author after changes were requested, demonstrates the cost of extracting a large experimental branch: production use of internal/test-only APIs, work for users without the feature, and unverified capture cases were blockers. That review motivates narrow dependencies and real production entry points here; it was not a blanket rejection of new effect inputs.

No cursor-image scope rejection was found in the reviewed results. Neither #22 nor #1288 contains maintainer approval of this implementation. For any invasive extension, discuss the concrete contract upstream before investing in a large patch, following `SCOPE.md`.

Watch [open #1263](https://github.com/noctalia-dev/umbriel/pull/1263), which changes hardware-cursor/VRR scheduling. It is not a prerequisite and should not be silently folded into this work. Cross-output trail persistence ([#434](https://github.com/noctalia-dev/umbriel/issues/434)), SVG themes ([#832](https://github.com/noctalia-dev/umbriel/issues/832)) and cursor sizing ([#924](https://github.com/noctalia-dev/umbriel/issues/924)) also remain separate work.

## Corrections to the issue's suggested implementation

1. **Capture pacing is not an image-change API.** `Output::paceCursorPlaneTransition()` reads `hardware_cursor` and `cursor_front_buffer`. It includes position changes and is designed around capture consumers. It misses the software path, and buffer/texture identity alone cannot establish that pixels are unchanged. Do not attach the cache lifecycle to this method.
2. **The snapshot is useful, but has preconditions.** `umbrielfx_cursor_snapshot()` in `umbrielfx/types/scene/render_capture.c` requires a visible, enabled output cursor with a texture, rejects dimensions over 1024, allocates a buffer, and submits its own render pass. It already applies the source crop, inverse transform and wait timeline. Prepare snapshots outside an active output render pass; calling it from `render_output_effects()` would require proving nested-pass safety. Capture entry points need the same preparation discipline.
3. **The plane fixture contains no image.** `setSyntheticPlaneCursorForTest()` stores an opaque identity, geometry and visibility. It cannot validate a sampler, alpha, crop, orientation or freshness. Extend real buffer and client fixtures for those assertions.
4. **A cursor cache-key change is not currently required.** `render_output_effect()` leaves `fx_effect_composite.cache` null. The retained-result cache used by borders is not used here. Use an image generation for freshness and damage; only extend `fx_effect_cache_key` if retained cursor results are separately introduced.
5. **Cached pixels do not imply continued drawing.** Compositor hiding clears motion history and suppresses the cursor pass. Client image hiding alone does not. Keeping the last image can support existing client-hidden effects, but cannot make trails fade after compositor hiding without changing a separate visibility contract.
6. **Runtime fallback does not provide old-build compatibility.** An older shader preamble does not declare the new identifiers. Checking `umbriel_cursor_size == vec2(0)` will not make such a shader compile there. Supply a preprocessor capability define with the feature, or ship explicitly versioned variants.
7. **Alpha and memory estimates need precise contracts.** The effect renderer uses premultiplied composition. Do not declare the copied texture straight-alpha without a conversion. A 1024-square ARGB8888 payload is 4 MiB per retained output image; replacement can temporarily keep old and new images, and allocator/driver overhead is additional. It is not a global 4 MiB ceiling.

## Hyprcursor and dynamic cursor behavior

[Hyprcursor](https://github.com/hyprwm/hyprcursor) is a theme format and library, with SVG support and configurable scaling. It supplies better source images. [hypr-dynamic-cursors](https://github.com/VirtCode/hypr-dynamic-cursors) supplies tilt, rotation, stretch and shake enlargement, and can use higher-resolution theme images for enlargement. These capabilities can be adopted independently. Dynamic behavior must also work with ordinary Xcursor themes and client-provided raster cursors.

Inspection of the plugin's [cursor implementation](https://github.com/VirtCode/hypr-dynamic-cursors/blob/main/src/cursor.cpp) shows separate software rendering and transformed hardware-buffer paths, hotspot adjustment, expanded damage, and thresholds for updating the displayed transform. It also forces software cursors while enlarged. Therefore live transforms do not inherently rule out hardware cursors, but large sprites and particular backends can require software fallback. Adopt the behavior and testing lessons; its Hyprland internals, replacement render functions and Aquamarine swapchain code are not an implementation to transplant into Umbriel.

[Issue #832](https://github.com/noctalia-dev/umbriel/issues/832) already has SVG implementation branches from Mathew-D and mtegi. Its discussion raises SVG filter coverage and a reported librsvg worker-thread interaction with the compositor's post-fork environment setup; a later contributor reports maintainer acceptance of the dependency. Neither remark proves the current branch's threading or spawn behavior safe. Review that work and coordinate before starting another loader. Supporting those SVG theme formats does not automatically implement the Hyprcursor format.

### Concrete SVG adoption candidate

Use [Mathew-D's `svg-cursor-librsvg` branch](https://github.com/Mathew-D/umbriel/tree/svg-cursor-librsvg) as the first candidate for the scalable-source track. Source and tests were reviewed at commit [`50e4ad67`](https://github.com/Mathew-D/umbriel/commit/50e4ad67ba52c5be52eb60d41b841c258ad95d9b) on 2026-12-20. GitHub's comparison against upstream `c584df83` reported one branch commit ahead and 252 commits behind, with merge base `b111b9e3`. The contribution changes 23 files, adding 1,858 lines and removing 26. This is a source review, not a claim that the branch builds or its tests pass on our current baseline.

The branch already implements useful source-provider behavior:

- `backend = "svg"` selects a theme directory, with Xcursor remaining the default and fallback.
- `SvgCursorTheme` handles flat SVG files plus hotspot/frame metadata in `theme.toml`, or `cursors_scalable/<shape>/metadata.json` with frame-specific nominal size, hotspot and delay. It aliases `left_ptr` to `default`; theme inheritance is documented as unsupported.
- Librsvg renders into Cairo ARGB32 buffers, cached by shape, frame and raster dimensions. `wlr_cursor_set_buffer()` receives the buffer, logical hotspot and buffer scale. SVG frame animation uses an event-loop timer.
- Native client-owned cursor surfaces stay client-owned. Xwayland gets an SVG default cursor, while matching fallback Xcursor images can be promoted to named SVG images. Its XSETTINGS continue to advertise an Xcursor theme that X11 clients can load.
- Seventeen `cursor-svg-theme` tests cover pixel rendering, opacity, gradients, Gaussian blur, clipping, invalid inputs, sizing, hotspots and animation metadata. A new SVG harness check and extensions to promotion/XSETTINGS checks cover integration. The SVG harness principally observes cursor geometry/state; the loader tests read actual pixels.

Reuse this work with attribution rather than writing a second SVG loader. It is SVG theme support, not a Hyprcursor archive reader and not the live shader/physics feature from #1270. Its suitability for the complete platform has specific gates:

1. **Port to current architecture.** The branch adds `setXcursor` and animation logic to the older monolithic `cursor.cpp`; current main has `cursor_image.cpp` and newer declarative cursor resolution. Preserve those ownership fixes. Translate dependency/CI changes into this fork's current workflows; do not restore the branch's old `ci-glibc.yml` or `ci-musl.yml` files. Run its existing tests before expanding functionality.
2. **Verify librsvg threading and spawning.** `loadSvg()` and `renderSvg()` call librsvg directly in the compositor process. The contribution changes cursor environment export but not the post-fork spawn implementation, and adds no raster helper process or explicit worker-pool handling. This does not resolve the concern raised in #832. Measure thread creation with the pinned librsvg and filtered artwork, inspect the applicable library behavior, and settle a supported integration strategy before adoption. No new concurrency in the compositor should be assumed safe merely because the call is synchronous.
3. **Make requested resolution and budgets explicit.** `imageFrame()` currently supersamples at 4× and caps the longest raster dimension at 256. That is useful for normal cursors, but cannot promise crisp enlarged pointers on high-scale outputs. Preserve logical size/hotspot while requesting a bounded raster resolution for output scale and enlargement. The raw `xwaylandImage()` path does not use the same 256-pixel cap; give both paths a consistent allocation budget. Add an aggregate cache bound before continuously varying magnification can generate many raster sizes.
4. **Expose source changes without copying on motion.** Named shape changes and `onSvgAnimTimer()` provide concrete generation-update points for this provider. Emit source-image changes there; do not rerender SVG on pointer motion or every effect frame. Keep the named-Xcursor and client-surface observation problem covered as well.
5. **Retain immutable image metadata.** `imageFrame()` returns a pointer to a cached `Image` and rewrites its logical hotspot/scale on each call. Different logical sizes can share a capped raster cache key. Consumers retaining an image for display, capture or another output must retain a buffer reference and a metadata value snapshot, not assume the returned structure stays unchanged.
6. **Close the integration coverage gaps.** Verify hide/show and source ownership changes during animation, reload, mixed-scale outputs, display/capture pixels, hardware eligibility, renderer recovery and malformed/large themes. Exercise the documented librsvg multi-shape even-odd clipping limitation with a real affected theme; the single-path even-odd test alone does not establish that case. Existing tests are a starting point, not evidence for the later shader/enlargement pipeline.

Sequence this as a focused SVG-provider port and validation effort alongside the shared-image work. Keep resolution/budget changes needed by enlargement reviewable separately, and preserve the original contribution's authorship. A separate Hyprcursor-format dependency should only follow an explicit need for those themes; it is not required to achieve scalable SVG cursors or dynamic cursor motion.

## Proposed architecture

```mermaid
flowchart LR
    A[Xcursor, scalable theme or client surface] --> B[Existing cursor ownership resolution]
    B --> C[Source image and metadata]
    C --> D[Read-only cache for trails]
    D --> E[Existing output-space cursor effect]
    C --> F[Optional live sprite shader and transform]
    C --> G[Unmodified presentation when disabled]
    F --> H[wlroots cursor presentation]
    G --> H
    H --> I[Hardware plane or software fallback]
    J[Physical pointer motion and effect clock] --> E
    J --> F
```

### Ownership and freshness

Put image resources in per-output cursor-image state in `umbrielfx`, with demand from the trail consumer and, later, the sprite consumer. Keep a successful snapshot and imported texture, logical size/hotspot, source generation, output scale/transform and renderer identity. The input layer continues to decide which cursor is active. A small public `umbrielfx/include/` interface may convey a source change or prepared input; compositor code must not include renderer internals or call test-only entry points. Implement each consumer when it is delivered, rather than adding unused framework APIs in the first patch.

For the first, read-only feature, image preparation is demanded only by an active, compiled cursor program that reads the new input. Include metadata-only readers in that demand calculation; helper-only readers must also be detected after shader compilation. Without an image consumer, perform no snapshot, allocation, readback or new continuous frame scheduling. Once live sprite effects exist, their demand is independent of whether a trail shader reads the image. Keep any indispensable source notifications constant-time and measure their disabled-path cost.

Source changes mark the image dirty and schedule the affected output if its effect is drawable. Coalesce updates before the next composition; position-only motion must never copy pixels. Cover named/theme cursors, theme animation, cursor-shape requests, client cursor commits including in-place updates, hotspot/crop/scale changes, Xwayland promotion, and compositor overrides. Skip updates from a client surface currently hidden beneath a compositor-owned cursor; refresh the resolved image when ownership returns.

**First implementation gate:** the public `wlr_output_cursor` fields inspected in wlroots 0.20.3 expose no universal image generation/event. Prove a complete observation path using existing client-commit hooks and wlroots-managed theme updates. Texture identity and wait-point comparisons are supplementary evidence, not a complete solution for reused textures. Do not ship stale animated cursors, copy every moving frame as a shortcut, or duplicate wlroots' theme animation machinery. If the spike cannot establish complete notification, resolve a narrow wlroots-facing interface before promising the feature.

Snapshot into a candidate, import successfully, then replace the current cache atomically. Preserve the last good image across a client clearing its cursor or a transient copy failure; never pair old pixels with new metadata. Failed copies do not mark the new generation clean. Allow a bounded retry on later eligible frames/source changes without creating a self-sustaining busy loop. Initial failure means unavailable image and a transparent fallback.

Keep caches bounded per output and release when the last image consumer detaches, on lock, output destruction or renderer replacement. Program changes follow existing history reset behavior. Output crossing keeps the existing trail path reset; refresh the destination from its own scaled cursor before sampling. A scale/transform or renderer change invalidates incompatible cached data. Do not carry a stale source-output raster into another output's coordinates.

For the expanded platform, distinguish **source generation** from **presentation generation**. A tilt or shader animation changes the displayed sprite without changing the source image. The read-only API should explicitly expose the resolved source image in its first version; it must never silently begin feeding transformed output back into the next transform. Once live replacement exists, inspecting the displayed `wlr_output_cursor->texture` alone is no longer a safe source-acquisition design. Establish the source/presentation boundary in the initial spike so the cache feature does not become a dead end. A future input for the styled sprite, if wanted for trails, needs explicit semantics and separate invalidation.

### Shader contract to settle in the spike

Proposed names retain the issue's vocabulary:

| Input                           | Contract                                                                                                                                    |
| ------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------- |
| `UMBRIEL_HAS_CURSOR_IMAGE`      | Preamble capability macro for compile-time fallback on older builds.                                                                        |
| `umbriel_cursor_image`          | Read-only normalized image; explicitly document stored encoding, premultiplication and top-left orientation.                                |
| `umbriel_cursor_size`           | Logical width and height; zero while no valid cached image exists.                                                                          |
| `umbriel_cursor_hotspot`        | Logical offset from image origin; from the same snapshot as size and pixels.                                                                |
| `umbriel_sample_cursor(uv, at)` | Sample an image whose hotspot is placed at `at`; both arguments use the existing effect-box UV space. Return transparent outside the image. |

Use premultiplied RGBA for the helper's result, matching composition with `umbriel_sample`. Derive image coordinates from `(uv - at) * umbriel_size + umbriel_cursor_hotspot`, divided by image size, with a zero-size guard. Account explicitly for preset effect scaling so one effect logical pixel has the same meaning for the pointer, hotspot and image. Raw sampler reads and helper reads must have documented color semantics.

**Second implementation gate:** prove the source encoding and normalization with asymmetric, partially transparent cursor pixels. Prefer one normalized SDR image and conversion in the helper to the current pass's working space, reusing existing transfer-function logic. Linear/HDR display passes and SDR capture passes can have different working spaces; do not cache an output-tonemapped image and apply its transform again. Settle this with renderer comparisons before freezing the public API. A second converted image per role is only an alternative if required by evidence, with its memory and invalidation cost made explicit.

Bind a valid transparent fallback texture when unavailable, and reserve a sampler unit without colliding with input, previous-result, incoming and audio textures. Test simultaneous cursor-image, history and audio use. Declaring an unused input must not enable the cache.

### Damage, visibility and capture

An image change affects every stamp using that image. Damage the complete current path bounds plus radius, and any previous bounds exposed by changed metadata. Preserve clipping at output edges and the current radius contract; the reference effect must reserve enough padding for the cursor and hotspot. Do not turn the whole output into permanent damage to hide an incorrect rectangle.

Image changes must redraw a stationary pointer's static effect. Pure motion continues to use existing path scheduling. After history expires, an effect that reads neither time nor new image content must stop requesting frames. Copy preparation is shared by display/capture consumers for the same source generation; their existing feedback histories remain independent.

Client-cleared image: retain the last valid image while the existing effect remains eligible. Compositor-hidden pointer: suppress the effect and clear history as today. Session lock: detach effects and release cached images; no pre-lock image or history is replayed on unlock. Keep pointer focus, constraints, drag ownership and idle policy unchanged by sampling.

Preserve `in_capture`: effects appear only in opted-in captures. A capture's real-cursor inclusion flag and its effects policy remain separate, so a capture omitting the real pointer may still intentionally contain configured trails. Sampling adds no software-cursor lock. Existing cursor effects already inhibit direct scanout on their output; this feature should add no further presentation-policy change.

## Live cursor effects: the #1270 consumer

Provide a distinct sprite rendering contract alongside the existing output-space `cursor` effect. A tentative `cursor_sprite` kind would sample a cursor-local image and return premultiplied cursor pixels; the existing `cursor` kind continues to sample the desktop and draw trails. The public name/configuration needs upstream discussion before implementation. Preserve old shaders' meaning. A replacement sprite cannot be implemented correctly by painting another arrow beneath the unmodified pointer.

The sprite pass starts with a transparent, bounded target. A static shader can recolor the silhouette or add a bounded outline. Rotation, tilt and stretch operate around the source hotspot; transformed bounds and output hotspot are calculated together, with transparent padding as needed. Clicking remains at the exact original pointer coordinate. Geometry metadata comes from the host's transform/bounds contract, not guesses about a fragment shader's artwork. A custom shader's deformation must remain within its declared bounds and preserve the documented anchor.

Prefer rendering the processed image into a cursor-sized buffer through `umbrielfx`, then presenting that buffer through wlroots' cursor machinery. In wlroots 0.20.3, `wlr_cursor_set_buffer()` accepts a buffer, logical hotspot and scale; `wlr_output_cursor_set_buffer()` operates per output. These are candidate mechanisms, not proof that replacing the current surface/theme binding preserves animation or callbacks. The spike must keep the original source binding, frame callbacks, buffer synchronization and client-hidden state correct, including during native drag ownership. Avoid creating a competing cursor policy or modifying wlroots private state.

This path could retain hardware presentation for bounded shaders and transforms, with software fallback when size, format or backend constraints require it. No promise of universal hardware support: validate plane limits, scale, HDR/LINEAR behavior and image-update cost. An isolated software-only prototype is useful for visual comparison, but its fallback/performance policy must be explicit before it becomes the default. A sprite-only effect should not inherit the existing desktop trail's unconditional scanout inhibition where the processed image remains on the hardware plane.

Treat visibility differently for the two consumers. Trails may retain an old image when a client clears its cursor, as specified above. The live sprite must disappear immediately for a client-null cursor and for compositor hiding. An old cached image must never become a replacement pointer merely because it remains available for afterimages. On lock, restore the ordinary lock cursor policy and discard effect state. On shader/allocation/submission failure, retain valid ownership and fall back to the original current cursor; restoring a stale image from a previous owner is not acceptable.

Capture must show exactly one cursor when pointer inclusion is requested, whether presentation uses hardware or software. Prefer the processed buffer to participate in existing cursor capture and metadata rather than baking the sprite into scene pixels. Define `in_capture = false` as bypassing decorative sprite processing for capture while still honoring the request to include the original pointer. Implementing that may require separate capture-source selection; verify it before freezing the API. Read-only trails keep their current independent capture policy. Test source and styled hotspot/size consistency, screen zoom, output crossing, and capture with no cursor requested.

### Motion behavior and scalable sources

Use bounded physical-motion samples in logical coordinates with timestamps. Pointer warps, focus changes and output relayout must not trigger shake or inject huge velocities. Integrate and decay behavior using elapsed time, with deterministic clock tests and no permanent timer when all motion has settled. Existing 32 ms trail samples can support artwork; do not assume their sampling cadence is suitable for every physics or shake detector. Share acquisition where useful, with a measured sampling contract.

Deliver a command-triggered enlarge-and-settle behavior first to validate live presentation, then shake detection ([#1095](https://github.com/noctalia-dev/umbriel/issues/1095)) as a separate feature. Tilt, rotation and stretch can follow independently. Stateful shake detection belongs in small, testable host logic; shaders consume motion/transform state and provide appearance. Arbitrary fragment shaders alone cannot supply reliable persistent gesture state or change the cursor hotspot metadata.

For crisp enlargement, allow a known theme shape to supply a higher-resolution raster at the requested output scale and bounded magnification. Load/rasterize outside the frame's hot path and cache within a budget. Hyprcursor or the SVG work from #832 can supply this later. Preserve a client-owned custom cursor's pixels; do not replace an unknown client cursor with a guessed theme arrow. Raster enlargement remains a supported fallback. Theme loading, image processing and motion behavior have separate tests and can merge separately.

### Additional acceptance gates for the live platform

- Identity sprite processing must preserve pixels, hotspot, ownership, client frame callbacks and capture behavior; disabling/reloading it restores the current source immediately.
- Rotation/stretch/enlargement must keep the hotspot fixed at the click location at every tested scale/transform. Test oversize targets and hardware-to-software transitions without duplicate or missing cursors.
- Test physical movement versus compositor warps, irregular event intervals, stationary decay, scale crossings and shape changes during animation. Motion stops must return to a pixel-exact identity transform and idle scheduling.
- Exercise simultaneous trails and live effects: source-image copies remain tied to source changes, while sprite renders track transform/time changes. Record both counters separately.
- Compare hardware and software captures, pointer inclusion on/off and `in_capture` on/off; include client-null cursor, lock, constraint, drag-source and renderer-recovery transitions.
- For SVG/Hyprcursor, test animated frames, shape aliases/fallback, missing or malformed themes, filter rendering, fractional scale, reload, resource budgets and library threading/spawn compatibility.

## Delivery sequence

| Stage / PR                               | Complete reviewable outcome                                                                                                                                                        | Dependencies and exit condition                                                                                                                                                          |
| ---------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 0: shared-foundation spikes              | Prove complete source freshness, the source/presentation boundary, and alpha/color normalization. Compare bounded transformed-buffer presentation with explicit software fallback. | Run locally, then confirm the mechanism on clean upstream. Settle the two shader contracts and capture semantics before public API freeze.                                               |
| 1: cursor snapshot regression coverage   | Real-pixel tests of the existing snapshot helper; extend current client fixtures as needed. Any discovered snapshot defect gets its own fix and regression.                        | Independently useful upstream. Negative controls fail for stale pixels, wrong crop/transform or channels. No unused production API.                                                      |
| 2: opt-in cached cursor input            | Source image tracking/cache, trail shader input/helper, lifecycle, damage, docs and a minimal deterministic example.                                                               | Depends on PR 1. This establishes the image foundation for #1288, while preserving a usable source boundary for #1270.                                                                   |
| 3: live sprite shader                    | Bounded cursor-local shader processing with an identity/tint example, current-source fallback, correct visibility and complete capture/lifecycle tests.                            | Depends on the source foundation; independently selectable from trails. Prove native hardware eligibility and explicit software fallback. This establishes the #1270 rendering platform. |
| 4: explicit pointer enlargement          | Command-triggered enlargement and settling of the actual cursor, with hotspot/bounds and presentation transitions tested.                                                          | Depends on PR 3. Raster sources work initially; scalable themes are optional.                                                                                                            |
| 5: shake to find                         | Physical-motion shake detection drives the tested enlargement behavior.                                                                                                            | Depends on PR 4. Deterministic tests reject warps and verify timeout, decay and idle scheduling.                                                                                         |
| 6a / 6b / 6c: tilt, rotate, stretch      | Each motion behavior ships in its own PR with its defaults, motion tests and visual evidence.                                                                                      | Sibling features on the live sprite platform; do not require all three to merge together.                                                                                                |
| T: scalable theme source                 | Port and validate Mathew-D's reviewed `svg-cursor-librsvg` candidate first; state its supported formats and dependency policy. Hyprcursor-format support is a separate decision.   | Independently deliverable; connects to the same source image contract. Resolve filtering, threading, budget and client-cursor fallback questions.                                        |
| E1 / E2 / E3: echo and community effects | One echo preset, then separate conversions of `sandevistan` and `pointer-smear`.                                                                                                   | Each depends only on PR 2. They can land before live effects. Test unavailable-image and old-build compatibility. Inspect community sources at implementation time.                      |
| A: optional author tooling               | Cursor PNG export for offline previews, if authors need it.                                                                                                                        | Separate need and PR; explicitly choose source or styled image and reuse screenshot delivery policy.                                                                                     |

### Configurable motion history

Treat history duration as a separate preset/configuration feature. Current short history retains up to eight samples for 300 ms; `umbriel_pointer_path[64]` selects up to 64 samples over two seconds, at roughly 32 ms spacing. Preserve these defaults and shader interfaces. Add a bounded per-preset retention duration, with matching fade semantics and tests for expiry, damage and the last scheduled frame. Keep sample count and spacing bounded; extending duration must not silently create unbounded storage or promise unchanged temporal detail.

This positional history remains part of the platform. The SVG provider supplies pixels, the source-image cache supplies the resolved image, and motion history supplies positions/ages. Image trails combine them; live motion effects can reuse the motion information. Retaining different cursor images for historical samples is a separate capability, not implied by keeping two seconds of positions. A shader can already fade earlier, but shortening engine retention can also stop frame scheduling earlier. No history configuration changes are included in the SVG worker implementation.

The dependency structure is a shared image foundation with independent trail, live-sprite and theme work. Live cursor effects are part of the goal, not an indefinite follow-up. An image per historical sample and cross-output trail persistence remain separate additions. The minimal convincing platform demonstration is one genuine image-based trail and one live sprite shader, both working on themed and client-owned cursors with the same underlying source contract.

Use a fork integration branch for combined visual testing, but produce each upstream candidate from a clean upstream base or its explicitly declared predecessor. Each commit series must build, test and describe one outcome without depending on the fork's material, palette, audio or workspace experiments. Rebase later candidates after their prerequisite merges. Do not extract all later styles in one large patch. PRs 2 and 3 each carry their correctness, capture and lifecycle tests; those are not deferred to the later behavior or artwork PRs.

## Test platform and acceptance criteria

Reuse `umbrielfx/tests/effects.c`, `render_fixture.h`, `tests/readback.c`, the current Wayland/Xwayland cursor clients, and existing compositor checks. Add a new check only where extending an existing scenario becomes slow or confusing. Harness clients acknowledge actual commits/frame callbacks; use the test clock for effect ages and transition-relative event counts, following `CONTRIBUTING.md`.

| Layer                 | Cases and observable assertions                                                                                                                                                                                                                                                   |
| --------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Pure tests            | Generation/demand decisions and geometry only where they become separate production functions. No mock duplicate of the renderer.                                                                                                                                                 |
| Renderer pixels       | Asymmetric colored image, transparent and half-alpha edge, nonzero hotspot, crop, all eight transforms, scales 1/1.25/1.5/2, and preset scaling. Compare incremental redraw to full redraw.                                                                                       |
| Real image updates    | Buffer A to B, reused texture/buffer content, hotspot-only change, named shape, animated theme, animated client surface and Xwayland promoted/custom cursor. Pixel changes must appear while the pointer is stationary.                                                           |
| Lifetime              | Hide/show, client null cursor, initial unavailability, reload to non-reader, failed shader/repaired shader, source destruction, output hotplug, scale change, renderer recovery, lock/unlock and bounded failed-copy retry. Assert allocation release and no stale image revival. |
| Scheduling and damage | Zero copies for non-readers and pure motion; at most one successful snapshot per changed output generation consumed by a frame; static image reader redraws on image change; expired tails and hidden effects stop requesting frames; old stamps are fully erased.                |
| Capture               | `in_capture` on/off, real-pointer inclusion on/off, metadata-only pacing, display/capture feedback separation, SDR capture of HDR display, screenshot crop and mixed-scale output crossing.                                                                                       |
| GPU/native            | Hardware cursor remains eligible and actually uses a plane where supported; LINEAR readback and native-renderable paths; explicit synchronization, fractional scale, HDR, multiple outputs, VRR and software fallback. A synthetic headless plane test cannot establish this.     |

For each new regression, break its intended behavior temporarily on a disposable checkout and confirm the expected failure. Especially disable image generation updates, use the wrong hotspot, drop path damage, bypass the opt-in gate and leak the cached resource. Restore the change before collecting passing results.

For performance, compare baseline and candidate release builds on the same driver/output setup: effects off, a non-image cursor shader, a static image reader, a moving trail, an animated cursor at rest, capture on/off and two outputs. Record allocations/copies, compositor CPU, GPU time, frame requests and retained memory. Require zero new image resources/copies for non-readers and no copies on position-only motion. Quantify remaining notification overhead against repeated baseline variation; avoid claiming a universal percentage from a single run. Keep profiling probes outside the submitted production path.

The current fork's CI runs on pushes to main and manual dispatch, not automatically on PRs. Its smoke harness filters do not include cursor checks. Stage 1 should make the focused cursor suite a reproducible local gate and include an appropriate selection in the existing CI workflows; do not assume opening a draft PR exercises it. Keep GPU capability skips visible and require real hardware evidence before describing hardware/HDR support as tested.

## Baseline validation

The existing `build-debug` passed seven selected tests during research, but cached wlroots 0.20.2 while the current Nix shell provided 0.20.3. A fresh `build-cursor-baseline` was configured with wlroots 0.20.3, debug, C++23, tests/harness enabled and warnings as errors. The fresh build completed successfully on 2026-12-20.

- **7/7 selected Meson tests passed, zero skips:** `cursor-plane-pace`, `xcursor-matcher`, `effects-uniforms`, `effects-output-effects`, `capture-pacing`, `readback-linear-target`, and `readback-linear-shm-capture`.
- **13/13 selected compositor checks passed:** the filters in the command below cover cursor trail/screen effects, hidden constraints/hover, typing with held buttons/warps, modifier restoration, title-bar dragging, Xwayland promotion, overview cursor resolution, capture pacing, renderer recovery and screenshot regions. The harness completed in 9.09 seconds with two workers.
- At this research baseline, the plan was checked with the repository's Markdown formatter and no production code or test source had changed. Implementation started afterward, as recorded below.

Local build output is in `/tmp/bumbriel-cursor-research/build.log`; structured test results are in `build-cursor-baseline/meson-logs/testlog.json`. These files are local evidence, not durable repository artifacts. The summary and reproduction commands here are the retained record. The existing build directory was also rebuilt during investigation; use the fresh directory for the stated dependency baseline.

Reproduce the focused baseline from the repository root:

```sh
nix develop --command meson setup build-cursor-baseline \
  --buildtype=debug -Dcpp_std=c++23 -Dtests=enabled -Dharness=enabled -Dwerror=true
nix develop --command meson compile -C build-cursor-baseline -j 6 \
  umbriel harness-clients cursor-plane-pace-test xcursor-matcher-test \
  umbrielfx-effects-test umbrielfx-readback-test umbrielfx-capture-pacing-test
nix develop --command meson test -C build-cursor-baseline \
  cursor-plane-pace xcursor-matcher effects-uniforms effects-output-effects \
  capture-pacing readback-linear-target readback-linear-shm-capture --print-errorlogs
nix develop --command bash tests/harness/check.sh build-cursor-baseline/umbriel \
  effect/screen_cursor effect/cursor_trail render/capture_pacing \
  input/hidden_cursor input/hide_when_typing input/mod_cursor_restore \
  input/title_bar_drag_cursor input/xwayland_cursor_promotion \
  overview/card_close_button render/renderer_recovery render/screenshot_region -j 2
```

These are baseline checks of existing behavior. They do not establish correctness of the proposed image cache, live sprite processing, motion behaviors or theme loaders, their cost, or live DRM-plane behavior. No feature PR should be called ready until its new assertions, clean-upstream run, and relevant native evidence are recorded alongside this baseline.

## Implementation starting point: SVG provider

Branch `feat/cursor-platform` starts from fork commit `49c5bee3`. Commit `02e0c3cb` ports Mathew-D's `50e4ad67ba52c5be52eb60d41b841c258ad95d9b` with the original authorship and cherry-pick attribution. Cursor image selection and SVG animation now live in `cursor_image.cpp`, preserving the newer declarative ownership paths. Dependency changes use the fork's Meson/Nix setup and existing CI workflows. Xcursor remains the default.

This port established an experimental baseline, not an upstream-ready SVG PR. Its immediate threading blocker was addressed in the separate worker-isolation change below, preserving the original author's commit.

The original blocker is reproducible with pinned librsvg **2.63.4**: a standalone process has **1 thread before parsing, 1 after parsing, 25 after rendering Gaussian blur, and 25 after releasing the handle and Cairo objects** on this machine. The exact worker count depends on the environment. This proves persistent library-created threads, not a reproduced spawn deadlock; it invalidates assuming direct filtered SVG rendering preserves the single-threaded process required by the documented spawn implementation.

Before proposing the SVG feature upstream:

- Preserve the worker isolation, spawning, recovery and shutdown regressions described below.
- Complete aggregate resource budgets: metadata sizes, animation/frame counts, retained SVG bytes, cache memory and worker memory. Measure cold-theme/animation latency. Per-SVG bytes, raster dimensions (including Xwayland) and request deadlines are now bounded, but those do not establish a whole-theme budget.
- Add pixel integration coverage for animated ownership changes, hide/show, reload and mixed output scales; validate native hardware/software cursor presentation and capture. The imported loader tests read pixels, while its compositor check chiefly observes geometry and state.
- Run the extracted feature on clean upstream and record the remaining native evidence before opening its feature PR. The shared-image and live-effects stages in this plan remain separate work.

Validation of the port used a fresh `build-cursor-platform` with wlroots **0.20.3**, librsvg **2.63.4**, C++23, debug assertions, harness support and warnings as errors:

- Build of the compositor, harness clients and unit-test targets passed.
- All **10 selected Meson targets** passed, with no skips: the seven baseline targets above plus `cursor-svg-theme` (17 cases), `config-load` and `config-schema`.
- The full Meson suite then passed: **205 targets, zero failures and zero skips**, using `just test cursor-platform`.
- All **15 selected compositor checks** passed in 10.02 seconds: the baseline filters above plus `input/svg_cursor` and `protocol/xwayland_xsettings`. The existing Xwayland promotion check now also exercises the SVG provider.
- Negative control: the new `input/svg_cursor` check failed against the pre-feature `build-cursor-baseline/umbriel` because the expected SVG image geometry never appeared (5.60 seconds). This establishes detection of the absent provider; it is not a negative control for every imported unit assertion.
- Source/document formatting, workflow checks (13 script tests) and the source dependency baseline passed.

Reproduce the implementation checks with the baseline commands above, replacing `build-cursor-baseline` with `build-cursor-platform`, building `umbriel harness-clients unit-tests`, and adding the three Meson targets and two harness filters listed here. Run the full Meson suite with `nix develop --command env NIX_HARDENING_ENABLE= just test cursor-platform` after configuration. Local structured results live in `build-cursor-platform/meson-logs/testlog.json`.

The threading observation can be reproduced independently of Umbriel, inside `nix develop`:

```sh
cat > /tmp/umbriel-svg-threads.c <<'EOF'
#include <cairo.h>
#include <dirent.h>
#include <librsvg/rsvg.h>
#include <stdio.h>
#include <string.h>

static void threads(const char *label) {
  DIR *dir = opendir("/proc/self/task");
  if (!dir) return;
  int count = 0;
  struct dirent *entry;
  while ((entry = readdir(dir))) if (entry->d_name[0] != '.') ++count;
  closedir(dir);
  printf("%s: %d threads\n", label, count);
}

int main(void) {
  const char *svg = "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24'>"
    "<defs><filter id='b'><feGaussianBlur stdDeviation='2'/></filter></defs>"
    "<rect x='6' y='6' width='12' height='12' fill='red' filter='url(#b)'/></svg>";
  threads("before");
  GError *error = NULL;
  RsvgHandle *handle = rsvg_handle_new_from_data((const guint8 *)svg, strlen(svg), &error);
  if (!handle) return 1;
  threads("parsed");
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 96, 96);
  cairo_t *cr = cairo_create(surface);
  RsvgRectangle viewport = {0, 0, 96, 96};
  if (!rsvg_handle_render_document(handle, cr, &viewport, &error)) return 2;
  threads("rendered");
  cairo_destroy(cr);
  cairo_surface_destroy(surface);
  g_object_unref(handle);
  threads("released");
  return 0;
}
EOF
cc /tmp/umbriel-svg-threads.c -o /tmp/umbriel-svg-threads \
  $(pkg-config --cflags --libs librsvg-2.0 cairo)
/tmp/umbriel-svg-threads
```

## SVG worker isolation

The next implementation isolates all librsvg parsing and rasterization in a lazy helper per SVG theme, launched by self-exec with `--cursor-svg-worker`. The compositor retains immutable SVG bytes and its own Cairo/wlroots buffers; the helper returns intrinsic dimensions or premultiplied ARGB32 pixels. It reparses on cache misses and owns no compositor, Wayland or GPU objects. Existing cached renders avoid both IPC and SVG work on pointer motion.

Startup closes inherited non-standard descriptors before exec and resets child signal state. The child passes a pidfd for itself over the socket, so the parent's global child reaper cannot introduce a PID-reuse race when cancelling a request. Linux pidfd support is required; failures take the Xcursor path. The helper exits on socket EOF, is killed on parent death, and is terminated when the theme is destroyed. The pidfd approach follows the lifetime guarantees documented by [pidfd_open](https://man7.org/linux/man-pages/man2/pidfd_open.2.html) and [pidfd_send_signal](https://man7.org/linux/man-pages/man2/pidfd_send_signal.2.html).

Both ends bound each SVG request to **1 MiB** and each raster to **1024 × 1024** pixels. Startup has a two-second deadline, each exchange has a two-second deadline, and synchronous teardown waits at most 100 ms before leaving any pending reap to the existing handler. The normal cursor path keeps its existing 256-pixel supersampling cap; oversized raw Xwayland rasters are rejected. These are protocol/allocation bounds, not whole-theme or process-memory budgets.

A failed exchange disables that helper instance, preventing repeated timeouts on new cursor requests. Already cached buffers remain valid. An animation whose next frame cannot be rendered switches to the Xcursor fallback. Any subsequent successful config reload can replace a failed helper, including an unchanged configuration; the normal configuration-diff shortcut otherwise prevents that recovery. A malformed individual SVG can fail without disabling an otherwise healthy helper.

Validation on the pinned environment:

- **205/205 Meson targets passed, zero skips.** The SVG target now has 21 cases, adding thread/descriptor isolation, timeout/no-retry behavior, crash/cache/replacement behavior, and request/source limits to the original pixel/geometry cases.
- **15/15 focused compositor checks passed** in 13.32 seconds. The expanded existing SVG check captures a filtered cursor after killing the helper, checks the retained red pixels, spawns a command, observes animation fallback, and reloads unchanged settings to recover. Its private startup instances explicitly disable the file watcher so an automatic reload cannot hide the recovery transition.
- Targeted clang-tidy passed for the worker, theme loader, cursor lifecycle/image paths, config-reload integration and SVG tests.
- Negative control: temporarily restoring direct filtered rendering in the compositor made the isolation test fail with **25 threads instead of 1**. The temporary regression was removed. The integration check also failed at unchanged-config recovery before the reload hook was added.

No new harness or production test-only API was introduced. The worker entry point is the same production path used by both the compositor and its loader tests. Mathew-D's attributed import remains a separate commit.

The next change addresses metadata/frame/aggregate cache limits and measures helper memory and latency, as recorded below. Exchanges remain synchronous: a bad cache miss can delay the event loop until the deadline, so isolation alone is not evidence of acceptable latency for large real themes. The native hardware-plane path has not been manually validated by these headless checks.

## SVG resource budgets and latency

The resource-budget change remains separate from Mathew-D's import and the worker-isolation commit. Theme loading rejects the whole provider on a budget violation, clears partially loaded definitions, and permits recovery after repairing the files and reloading unchanged settings. Individual malformed images retain their existing per-image fallback behavior.

| Resource      | Limit and behavior                                                                                            |
| ------------- | ------------------------------------------------------------------------------------------------------------- |
| Metadata      | 256 KiB per file, 4 MiB cumulative input, JSON nesting depth 64                                               |
| Definitions   | 512 names, 256 frames per cursor, 4096 cumulative frame references including aliases and replaced definitions |
| Traversal     | 4096 scanned directory entries and 4096 uncached source-file attempts                                         |
| SVG sources   | Existing 1 MiB individual limit; 16 MiB aggregate string capacity, also charged for failed parses             |
| Theme loading | One two-second deadline shared by startup and all parse exchanges, checked between filesystem operations      |
| Raster cache  | Least-recently-used eviction at 256 entries or 16 MiB of pixel storage                                        |
| Helper        | Two Rayon workers; 1 GiB address-space soft/hard limit, preserving any stricter inherited limit               |

Canonical source paths share immutable bytes across symlink aliases and repeated frames, with separate intrinsic-geometry modes for flat and scalable layouts. Rasters share storage by source identity and pixel dimensions. The image API returns values retaining buffer ownership, so eviction or theme destruction cannot invalidate a retained image; hotspot, scale and animation metadata stay specific to each request. Failed renders do not evict usable cached images.

The raster budget covers cache-owned pixel storage, not total compositor RSS: buffers retained by consumers and transient rendering allocations can outlive or exceed cache ownership. The helper limit covers virtual address space, not just resident memory. AddressSanitizer builds omit that limit because their shadow mapping requires much more address space; source, metadata, cache, thread and deadline limits remain active. Blocking filesystem operations are not interrupted by the load deadline. Each render still uses a synchronous exchange with a two-second maximum deadline and up to 100 ms of teardown waiting.

### Installed-theme measurements

The installed Adwair theme supplies 91 names, 686 frame references, a largest animation of 120 frames, and 275 unique physical SVG files. Its unique SVG contents total 342793 bytes and metadata reads total 67746 bytes. A local probe constructs five fresh providers, requests every frame at logical size 24, then requests `default` 1000 times per run. Measurements use the pinned debug environment on this machine, with warm filesystem caches; they are not disk-cold or native presentation measurements.

| Measurement                                 | Worker-isolation baseline | Resource budgets and source sharing |
| ------------------------------------------- | ------------------------- | ----------------------------------- |
| Fresh-provider load, range across five runs | 221–327 ms                | 35–45 ms                            |
| All-frame request p95, range across runs    | 1.66–1.76 ms              | 1.45–1.61 ms                        |
| Slowest individual frame request            | 4.81 ms                   | 3.59 ms                             |
| Mean repeated-default request time          | 0.29–0.49 µs              | 0.27–0.48 µs                        |
| Helper threads after rendering              | 25                        | 3                                   |
| Helper virtual address space                | About 1.53 GiB            | About 175 MiB                       |
| Helper resident memory                      | About 22 MiB              | About 21 MiB                        |

All 686 frame requests succeeded in every run, before and after the change. The frame-request distribution includes alias cache hits and, in the new implementation, eviction; it does not isolate cold rasterization. Lower virtual address space reflects fewer worker stacks/allocator arenas and must not be presented as an equivalent reduction in resident memory. The temporary measurement driver and build script are `/tmp/cursor-budget-probe.cpp` and `/tmp/build-cursor-budget-probe.py`.

### Resource-budget validation

- **205/205 Meson targets passed, zero skips**, including all 29 SVG cases. New assertions cover byte/entry eviction, least-recently-used ordering, alias sharing, image lifetime after theme destruction, immutable per-request metadata, individual/aggregate metadata limits, source/name/frame/directory limits, helper thread/address-space bounds, and a shorter caller deadline.
- **15/15 focused compositor checks passed** in 12.14 seconds. The existing SVG check now also rejects an oversized theme, repairs its files, and verifies recovery after an unchanged config reload. Existing capture, animation, client ownership, Xwayland and fallback checks remain passing.
- Targeted clang-tidy passed for the changed loader, worker, image consumers and SVG tests.
- **29/29 SVG cases passed under AddressSanitizer**, with the repository's leak-detection setting disabled. This caught and fixed three test comparisons that retained references into temporary image values. The helper address-space cap is intentionally omitted in this build, as described above.
- Negative controls separately disabled cache eviction, raised the source budget, ignored caller deadlines, and removed the JSON nesting bound. The corresponding tests failed in each case; all temporary mutations were reverted and the restored suite passed.

The next change addresses asynchronous loading/rendering with stale-result rejection, bounded pending work, and fallback while a result is pending, as recorded below. Broader animated ownership/hide/scale coverage, native cursor-plane validation, and an extracted clean-upstream run remain required before an upstream-ready feature PR. Shader motion history remains independent of SVG image loading and is unchanged here.

## Asynchronous SVG loading and rendering

The compositor now uses `SvgCursorAsync`. One self-exec helper per theme runs the existing synchronous theme engine and librsvg together: directory traversal, file reads, metadata parsing, intrinsic-size queries, and rasterization all stay outside the compositor. The original engine remains available to standalone loader tests. The helper does not spawn another raster process or access the compositor's Wayland/GPU objects.

Startup exchanges the existing pidfd handshake without waiting. Nonblocking socket operations are driven by Wayland fd readiness; each dispatch transfers at most 64 KiB. Initial loading and each active image request have a two-second event-loop deadline. Cancellation removes fd/timer sources and signals the helper through its pidfd without waiting for exit. The global child reaper handles collection.

There is one active request and at most one queued latest request for each consumer: the visible named cursor and Xwayland's default image. Repeated requests coalesce; the two consumers alternate when both have queued work. Missing images are negatively cached under the same entry cap. An obsolete in-flight request may populate the cache, but only completion of the current demand notifies its consumer. Theme replacement destroys the old provider and its event sources, so old replies cannot reach the replacement. Cursor visibility and named/client ownership are checked again before applying a completed image. Cancellation does not invalidate retained pixels.

The compositor and helper each have a 256-entry/16-MiB cache. Stable raster identifiers within a helper's lifetime let aliases share compositor buffers too. The compositor conservatively charges each cached image key its pixel size even when aliases share storage. Transport staging is capped at one 4-MiB raster; Cairo allocation/copying and applying the completed buffer still occur in the compositor. These bounds do not include consumer-retained buffers or allocator overhead. The helper keeps its two Rayon workers and regular-build 1-GiB address-space cap.

Xcursor remains visible while an initial image or animation frame is pending. The animation timer resumes from the completed frame and its own delay; it does not busy-poll for readiness. This can briefly display the fallback for a cold animation frame. Animation prefetching and presentation smoothness require separate evaluation; asynchronous loading does not itself establish smooth native presentation.

### Asynchronous measurements and validation

The same installed Adwair theme was exercised over five fresh providers using a local event-loop probe. Every run rendered all 686 frame references. In the pinned debug build with warm filesystem caches:

- Provider construction, including `fork`, took 0.51–5.71 ms. It performs no theme-file reads or worker waits.
- Time until the first SVG image became available was 58–105 ms. This includes helper startup, loading and the first raster; Xcursor can remain available throughout. It is not a reduction in end-to-end rendering latency.
- First-call image requests had p95 times of 3.87–4.02 µs across runs; the largest observed call was 62.19 µs. Pending requests return without waiting for rasterization.
- With the helper stopped using `SIGSTOP`, a one-millisecond event-loop timer fired after 1.02–1.13 ms.
- The helper had three threads and about 32 MiB RSS after rendering. This includes the theme engine and its bounded raster cache, unlike the earlier raster-only helper's approximately 21 MiB RSS.

The temporary driver and build script are `/tmp/cursor-async-probe.cpp` and `/tmp/build-cursor-async-probe.py`. These are local debug measurements, not disk-cold, release-build, display-latency, or native cursor-plane measurements.

- **205/205 Meson targets passed, zero skips.** The SVG target has 34 cases covering asynchronous pixels/aliases, negative caching, request coalescing, a responsive event loop with a stopped helper, timeout, cancellation, replacement, and compositor-cache eviction alongside the existing renderer/loader cases.
- **34/34 SVG cases passed under AddressSanitizer**, with the repository's leak-detection setting disabled.
- **3/3 live SVG/Xwayland checks passed under AddressSanitizer** in 10.51 seconds, using the CI environment's pinned Mesa vendor and forced software renderer. The host-selected EGL path failed renderer initialization, so this is software-renderer evidence.
- **15/15 focused compositor checks passed.** The existing SVG check stops a helper with an animation request pending, verifies IPC spawning and cursor hiding remain responsive, resumes the helper while hidden, then kills it and shows the cached late frame. Existing Xwayland promotion, native client ownership, capture and fallback checks remain passing. The expanded SVG check passed alone in 4.26 seconds; the full selected run overlapped unit-test work and took 22.79 seconds.
- Targeted clang-tidy passed. Negative controls removed the current-demand completion guard, inserted a blocking read wait, and disabled compositor-cache eviction. Each caused the corresponding new assertions to fail; the mutations were reverted and the restored suite passed.

Live sanitizer validation also exposed two supporting fixes, kept in separate commits. ASan builds now omit jemalloc in auto mode and reject explicitly enabling it: the pinned GLib sized-free path could otherwise reach jemalloc for an ASan allocation and crash before `main`. The harness command probe now consumes all help output; its former early-exiting `grep -q` caused an observed `141 0` pipeline status and falsely reported missing harness commands. Normal allocator selection is unchanged outside AddressSanitizer builds.

This remains a separate commit above Mathew-D's attributed import. Remaining acceptance work includes broader animated ownership/scale coverage, presentation smoothness, native hardware-plane evidence and extracting an independently tested upstream candidate. Shader motion history is unchanged.
