# Screen-effect profiling from a TTY

This harness compares **off, pass-through, contrast, and Santi's full vibrance shader** in a dedicated native Umbriel session. It measures the general screen-effect path, including its copy, texture imports, draw, and final output transform. It does not optimize or special-case the pass-through shader.

## Build and run

From this branch's checkout, prepare the build while the desktop is still available:

```sh
nix develop .#profile --command just profile-screen-build
```

The profile shell supplies matching Tracy capture/viewer tools and an enabled, on-demand client from the pinned nixpkgs source. The shell also supplies `tracy-csvexport-profile`, a narrowly patched exporter that waits for GPU statistics as well as CPU statistics; the packaged 0.13 exporter can otherwise emit an empty GPU table. No manual install under `~/.local` is needed. The build is optimized, with debug information and frame pointers, Tracy zones, and the harness commands enabled.

**Log out of the graphical session**, switch to a Linux VT with Ctrl+Alt+F3, and log in as your normal user. Merely changing VT leaves the desktop and its clients running. If a display manager starts another compositor at the login screen, stop that display-manager service before running. The runner checks for common competing compositors and refuses to measure from a terminal emulator. It never stops your desktop itself.

```sh
cd /path/to/this/checkout
nix develop .#profile --command just profile-screen --output eDP-1 --mode 1920x1080@144
```

To run the already-built harness without any build work:

```sh
nix develop .#profile --command python3 tools/profile-screen/run.py --output eDP-1 --mode 1920x1080@144
```

The native test requires exactly one enabled output and verifies the actual mode. Disconnect extra monitors. By default it requires `Intel` in the renderer name; use `--expect-renderer AMD` or another explicit substring for other hardware. On hybrid hardware, `--ignore-pci 0000:01:00.0` excludes the discrete GPU from this test session if necessary. Use `--render-node /dev/dri/by-path/pci-0000:00:02.0-render` to select Intel explicitly where appropriate. Confirm the recorded renderer before comparing results.

Run the four independent workload controls (each tests all four screen-shader cases):

```sh
nix develop .#profile --command python3 tools/profile-screen/run.py --workload baseline
nix develop .#profile --command python3 tools/profile-screen/run.py --workload transparency
nix develop .#profile --command python3 tools/profile-screen/run.py --workload blur
nix develop .#profile --command python3 tools/profile-screen/run.py --workload combined
```

| Workload           | Cached blur | Window opacity |
| ------------------ | ----------- | -------------- |
| baseline (default) | Off         | 1.0            |
| transparency       | Off         | 0.85           |
| blur               | On          | 1.0            |
| combined           | On          | 0.85           |

**Client-declared opaque windows suppress their surface blur nodes.** This fixture paints opaque content but uses ARGB buffers without declaring an opaque region, so the `blur` workload still executes blur at window opacity 1.0 (confirmed in its smoke trace). It isolates blur without compositor-applied window transparency; it does not represent an opaque-region-optimized application. Compare `transparency` against `baseline` for transparency's cost, and `combined` against `transparency` for blur's incremental cost at identical opacity. Blur radius 3, two passes, and caching stay fixed. Every result records the workload, blur setting, and opacity in `metadata.json`.

The existing `--blur` flag remains an alias for `--workload combined`, preserving the meaning of earlier captures. It cannot be combined with `--workload`. The `~/umbriel-harness` launcher forwards these options unchanged.

Default duration is about three minutes, plus capture finalization/export. `--repeats 5 --slides 40` gives longer measurements. Slides must be even so every phase starts from the same workspace. `--results /absolute/new/directory` chooses a destination; existing directories are rejected to prevent overwriting traces.

The process returns to the TTY when finished. Ctrl+C aborts and cleans up its compositor, fixtures, and collector. Super+Escape quits the benchmark compositor if needed. No live desktop configuration is replaced. Its runtime directory and session environment are isolated; it does not publish variables to the user session bus or launch desktop services. Generated test configuration and shader files remain with the results. Start your usual graphical session again when finished.

## Workload and controls

- Two workspaces, each holding two static, opaque Wayland SHM test surfaces. The existing `fractional-client` fixture paints alternating blue/green columns once on configure; it does not continuously render, run terminal commands, or depend on external app content.
- Dwindle layout, scale 1, fixed 450 ms workspace slides using Santi's curve, with other window animations disabled. No desktop shell, wallpaper service, Xwayland, cursor effects, border shaders, shadows, screen recording, VRR, HDR, or tearing.
- Direct scanout is disabled in **all** cases so stationary tails cannot change the comparison. Normal workspace transitions already require composition.
- Four warm-up slides after each selection allow compilation, allocation, and both workspaces to settle. Warm-up and measurement are marked separately in Tracy. Defaults measure 20 slides per phase and three repeats; alternate repeats reverse case order to expose order/thermal effects.
- A 550 ms interval allows each 450 ms slide to finish. The remaining idle period is intentional. **Long presentation intervals across those pauses are not dropped animation frames.** Inspect the animation's frame zones within each `SLIDE` marker, not the whole-phase mean FPS.
- The runner connects Tracy before changing measured cases and waits for confirmation from the compositor. Connection failure, failed shader compilation, missing clients, wrong mode/GPU, or incomplete capture fails the run.

Use AC power, keep the same power profile, allow temperature to settle after compiling, and avoid other workloads. The script does not change CPU/GPU governors, clocks, scheduling policy, kernel perf permissions, or system services. A logged-out desktop removes one source of competition; it cannot guarantee a completely idle system. Compare repeated traces and inspect variability.

## What is recorded

`profile-results/<timestamp>/` contains:

- `screen.tracy`: full CPU and GPU event trace; phase and slide messages; existing per-output present-interval and vblank-step plots.
- `cpu-events.tsv`, `cpu-self-events.tsv`, `gpu-events.tsv`, `messages.tsv`, `plots.tsv`: exports from the matching Tracy tools.
- `zone-summary.csv`: per-phase count, mean, median, p95, and maximum for each CPU/GPU zone. Warm-up and events crossing phase boundaries are excluded.
- `phases.json`: before/after compositor CPU ticks, per-DRM-client engine counters (deduplicated across FDs), and output commit counters for every measured phase. These counters are aggregate work, not individual frame latency.
- `metadata.json`, `outputs.json`, `source.diff`, exact config/shaders, fixture logs, and compositor/capture logs: binary/shader hashes, revision, dirty patch, hardware renderer, colour state, workload, and completion status.

Open the trace after the native test has exited:

```sh
nix develop .#profile --command tracy profile-results/<timestamp>/screen.tracy
```

Regenerate exports without rerunning the compositor:

```sh
nix develop .#profile --command python3 tools/profile-screen/export.py profile-results/<timestamp>
```

CPU and GPU zone times are **inclusive**: never sum a parent with its children. CPU self-event exports help separate driver/state setup from child calls. GPU timestamps measure command-stream execution, not CPU submission or end-to-end presentation latency. The exported GPU timestamps use Tracy's time mapping; for boundary-sensitive comparisons also inspect the aligned GPU timeline in the viewer. The 144 Hz deadline is about 6.94 ms, but a GPU zone below that threshold alone does not prove a frame reached the next vblank.

## Instrumented stages

Existing zones cover `Output::handleFrame`, dirty layout, animation ticking, output-state build/commit, render-list construction, texture/rect/border/shadow/blur draws, the whole GPU render pass, and submission. Added scopes separate:

| Stage                                                                                             | Domain    | What to inspect                                                               |
| ------------------------------------------------------------------------------------------------- | --------- | ----------------------------------------------------------------------------- |
| Scene output build, workspace scene render, background, damage expansion, output-effects dispatch | CPU       | Traversal and damage overhead before draws                                    |
| Render target setup, framebuffer allocation/reuse/import, scratch acquire/pool lookup/retirement  | CPU       | Cold allocation vs steady reuse                                               |
| Texture from buffer, DMA-BUF import, SHM upload                                                   | CPU       | Driver/import work and texture-view reuse                                     |
| Capture acquire/clear, capture texture import, workspace effect composite                         | CPU + GPU | Offscreen workspace/effect work                                               |
| In-place effect → source copy → source import                                                     | CPU + GPU | The extra full-screen intermediate and its view                               |
| Effect composite/history → animation texture → effect draw                                        | CPU + GPU | Total effect path vs actual draw; shader history only when used               |
| Effect parameter/uniform upload                                                                   | CPU       | Uniform and program setup                                                     |
| Output transform → output transform draw                                                          | CPU + GPU | Final encoded copy or colour conversion                                       |
| Submit synchronization/flush; implicit synchronization                                            | CPU       | Fence setup, flush, or blocking waits                                         |
| Unfiltered capture                                                                                | CPU + GPU | Only if a capture consumer requests it; intentionally absent in this workload |

Copy zones include source/destination dimensions, DRM formats, and rectangle counts. GPU zones end before submission flush/fence and collect asynchronously; this instrumentation adds no `glFinish` or synchronous query readback. Scope cleanup balances new zones on early returns. A query-backlog plot exposes collection stalls; ring exhaustion or disjoint timestamps mark the capture incomplete and cause export validation to fail. Detailed queries themselves add overhead, so compare cases in the same instrumented binary and confirm any eventual optimization in an uninstrumented build.

`profile-mark [label]` is available only in Tracy builds. It returns connection status and emits an optional message (maximum 256 bytes); the harness uses it to detect a real collector and delimit phases. System-wide sampling/context-switch data depends on Tracy and kernel permissions; CPU/GPU zones do not require changing perf permissions.

## Validation without leaving the desktop

```sh
python3 tools/profile-screen/test_profile.py
nix develop .#profile --command python3 tools/profile-screen/run.py \
  --smoke-headless --mode 640x360@60 --repeats 1 --slides 2
```

Headless mode validates startup, all shader cases, Tracy connection, exports, and cleanup. By default it uses software rendering; `--render-node` selects a GPU for driver-path validation. It has no native scanout/vblank timing. Intel headless capture was validated during development. The NVIDIA headless path on the development host left timestamp queries pending and was correctly rejected; it is not a validated measurement path. Its artifacts are explicitly marked `smoke_only`; they must not be reported as hardware benchmark results.

## Experiment 1: completed blur cache

`--full-blur-cache` opts into retaining the full-resolution final upsample in addition to the existing half-resolution cache. It is off by default. Full-strength cached blur uses ordinary texture composition; partial-strength/live blur and allocation failure retain their existing paths. The cache follows background regeneration, size/format changes, renderer teardown, and idle retirement. Its memory is included in renderer cache statistics. A full-screen image costs about 7.9 MiB at 1080p with 32-bit pixels, or 15.8 MiB with FP16 RGBA.

Run matching captures from the TTY with the same workload and binary:

```sh
~/umbriel-harness --workload combined
~/umbriel-harness --workload combined --full-blur-cache
```

Repeat in reverse order to check ordering effects. The option also works with `baseline`, `transparency`, and `blur`. Metadata records `full_blur_cache`; CPU blur zones record `Full Blur Cache Used`. Check that reuse occurs before interpreting timings. This experiment may change rounding and noise placement during translated composition, so it remains opt-in pending visual and native performance validation.

The equivalent renderer environment flag is `UMBRIEL_EXPERIMENT_FULL_BLUR_CACHE=1`. Run the optimized blur checks with that flag to exercise invalidation and image comparisons. Set `CHECK_SHUTDOWN=ipc` when using the Tracy build: its early worker threads can receive termination signals outside Wayland's signal handling; IPC still checks a clean compositor exit. Normal harness runs retain signal-based shutdown by default. `render/optimized_blur_composite` compares the experimental path with the existing stored-upsample reference at the same frozen animation time.

After this comparison, investigate avoidable blur coverage/overdraw, then the extra output conversion pass with screen effects. Keep each experiment independently measurable; do not combine unvalidated changes in one timing result.

Validation for the first experiment: six harness Python tests, fourteen focused Intel GPU tests (including full-cache eviction), and seven compositor checks passed. The new optimized-blur image comparison also passes with the experiment disabled. Native performance measurements are still required before deciding whether to retain this tradeoff.

## Experiment 2: simpler cached blur interiors

`--blur-interior` requires `--full-blur-cache` and adds an independently switchable draw optimization. Visibility and opaque-region culling already constrain scene blur draws. This experiment instead avoids rounded-corner shader work over the interior: draw a conservative inset rectangle with the ordinary texture shader, then draw the remaining edge region with the existing corner shader. The pixel regions are disjoint and retain identical texture coordinates. Opaque cached interiors can also avoid blending through the texture renderer's existing opacity handling. Alpha textures retain blending. Cutouts, oversized radii, and shapes without a safe interior fall back to the original draw. No additional texture cache is allocated.

Compare full-resolution caching alone with caching plus the interior split, in both orders:

```sh
~/umbriel-harness --workload combined --full-blur-cache
~/umbriel-harness --workload combined --full-blur-cache --blur-interior
~/umbriel-harness --workload combined --full-blur-cache --blur-interior
~/umbriel-harness --workload combined --full-blur-cache
```

Metadata records `blur_interior`; Tracy records `Blur Interior Split Used` and separate `blur cached interior` / `blur cached edges` zones. This introduces an extra draw for each eligible blur, so measure the CPU and GPU tradeoff before enabling it by default. The renderer flag is `UMBRIEL_EXPERIMENT_BLUR_INTERIOR=1`; image checks should also enable the full-blur cache. The optimized blur comparison covers fractional output scale and large radii as well as fades, masks, colour controls, overview and translated workspace captures.

## Experiment 3: direct SDR screen output

`--direct-screen-output` lets a full-frame screen effect read the existing encoded SDR composition texture and write straight into the distinct output buffer. This removes both the in-place source copy and the final encoded output copy. It does not fuse arbitrary colour conversion into user shaders. HDR/colour transforms, 10-bit/alpha output formats, partial damage, feedback history, active cursor effects, saved unfiltered captures, and blur-padding restoration retain the original path. Software cursors and debug overlays continue drawing after the screen effect into the final target.

The pre-effect composition is invalidated after a direct frame, forcing a full rebuild on the next actual pixel change. Callback-only commits with no pixel damage remain idle and preserve this cache state. This protects damage/capture correctness but is a tradeoff to evaluate on workloads with small updates. No new texture is allocated. The flag is independent of the two blur experiments; the four-run comparison below holds both earlier improvements enabled:

```sh
~/umbriel-harness --workload combined --full-blur-cache --blur-interior
~/umbriel-harness --workload combined --full-blur-cache --blur-interior --direct-screen-output
~/umbriel-harness --workload combined --full-blur-cache --blur-interior --direct-screen-output
~/umbriel-harness --workload combined --full-blur-cache --blur-interior
```

Metadata records `direct_screen_output`. Eligible frames have a `screen effect direct output` GPU zone instead of `in-place source copy` and `output transform draw`; fallback remains valid and must be checked when interpreting results. The environment flag is `UMBRIEL_EXPERIMENT_DIRECT_SCREEN_OUTPUT=1`. Harness-only `screen-output-direct on|off` toggles it, damages all outputs and waits for a drawn frame, allowing exact frozen-time image comparisons in `effect/screen_direct_output`.

## Tracy-disabled validation suite

From the logged-out TTY, the local launcher can build and run all comparisons:

```sh
~/umbriel-harness --validation-suite
```

This uses `build-validation`, an optimized build with Tracy completely disabled. It runs twelve sessions: baseline, all three optimizations enabled, enabled again, then baseline again for each of three backgrounds. Each session tests off, pass-through, contrast, and vibrance with combined blur/transparency, one repeat and twenty slides per shader. Allow about 12–15 minutes plus build time. The baseline disables all three experiments. No production defaults change.

The backgrounds are `static` (the original fixture), `changing` (full background colour changes), and `small-updates` (a 200×200 child changes over a fixed background). Updates are capped at 30 Hz by default; actual acknowledged counts are recorded per phase. These controlled updates exercise blur-cache invalidation without a video decoder or wallpaper service. They are synthetic workloads, not a substitute for application testing.

Results go into a new `profile-results/validation-<timestamp>/` directory. `suite.json` records each completed session; failures stop the suite and retain earlier results. Existing directories are never overwritten. Each session includes `native-summary.json`, raw presentation samples in `phases.json`, monotonic slide markers in `markers.json`, hardware/binary metadata and logs. There is no Tracy capture in this mode. The compositor verifies at runtime that Tracy is disabled.

Presentation statistics include only intervals wholly inside 50–400 ms after each slide, excluding deliberate idle gaps. Vblank sequence steps identify longer presentation intervals. CPU and DRM engine counters measure aggregate work per output commit; **they are not individual frame GPU latency**. The bounded presentation recorder is harness-only and inactive outside measured phases. Metadata marks headless smoke runs, which do not provide native performance evidence.

For an individual comparison, use `--uninstrumented --workload combined --background small-updates`, adding optimization flags as needed. `--background changing` and `--background-hz 30` also work with the Tracy build for detailed diagnosis. The full suite accepts `--slides`, `--repeats`, `--background-hz`, and a fresh `--results` destination.

## Background pacing diagnosis

Run `~/umbriel-harness --tracy-suite` from the logged-out TTY. This captures six sessions with all three optimizations enabled: static, changing, small-updates, then the reverse order. Each captures all four shader cases, including shader off, at the same default 30 Hz background update rate. Allow roughly 6–10 minutes including Tracy export. Results are saved separately under `profile-results/background-tracy-<timestamp>/`, with a completion manifest and the usual CPU/GPU traces, presentation plots and counters. Existing captures remain untouched.

Tracy no longer forces an extra frame after every output commit. This preserves natural scheduling while profiling; older traces used that scheduling behavior and should not be used as precise pacing controls for this suite. GPU query-drain requests remain outside measured phases. The `optimized blur rebuild decision` CPU marker records cache validity, consumers, dirty-marker state and rebuild bounds; existing GPU blur zones show the actual rebuild cost. Compare these events against the output presentation plots to distinguish cache work from scheduling delays. Tracy itself adds overhead, so use the completed Tracy-disabled suite as the native performance reference.

## Experiment 4: retain transient scratch across intermittent updates

`--retain-scratch` (renderer environment `UMBRIEL_EXPERIMENT_RETAIN_SCRATCH=1`) extends scratch-pool retirement from two to eight unused rendered frames. At 144 Hz, a 30 Hz blur rebuild can arrive after the original two-frame grace period, forcing new allocations. Retention keeps matching scratch buffers available between those updates. The original experiment changed neither blur pixels, kernel coverage nor persistent cache eviction. The bounded production policy is described below. Memory remains resident longer, and multiple buffer sizes can coexist during the grace period; this is a tradeoff to measure, not a fixed extra-memory promise.

Run `~/umbriel-harness --scratch-suite` from the logged-out TTY. Eight Tracy-disabled sessions test changing and small-update backgrounds in control/retained/retained/control order. All three earlier optimizations stay enabled, isolating scratch retention. Allow about 8–10 minutes plus build time. Separate results are saved under `profile-results/scratch-<timestamp>/`.

The `framebuffer new allocation` CPU zone distinguishes actual allocation work from cheap matching-buffer reuse when profiling. GPU budget tests verify reuse after four intervening frames, no pool growth for the repeated workload, and eviction after eight idle frames. Native measurements must establish whether this improves presentation pacing before enabling it by default.

## Production retention and partial cache updates

Scratch retention now defaults to eight idle rendered frames. The extended idle tail (buffers unused for more than two frames) is capped at 32 MiB per output, evicting the oldest entries first. Active leases and the current working set are never evicted by this cap. Persistent cache retirement is unchanged. `UMBRIEL_EXPERIMENT_RETAIN_SCRATCH=0` retains the historical policy for comparison; the harness always sets this explicitly so old controls stay reproducible.

Partial cache updates are enabled by default and can be disabled with `UMBRIEL_PARTIAL_BLUR_UPDATES=0`. Only precise, untransformed, unscaled pixel updates without ancestor effects qualify. The output must have scale 1 and a normal transform; captures and incompatible/missing caches retain the full rebuild. Geometry, colour settings, unknown damage and renderer recovery invalidate the complete cache. Multiple pixel updates accumulate, and full invalidation always wins. Scene damage remains conservative: this change reduces blur-cache work, not scene redraw coverage.

A changed region is expanded for the blur kernel. Scratch calculations include additional sampling margins; only the valid result and required half-resolution halo are written to persistent caches. The remainder is preserved. `render/partial_blur_cache` compares the entire resulting image with a forced full rebuild and checks that the partial path was exercised. It covers repeated changes, odd positions, multiple radii, movement and fractional-scale fallback. The harness-only `blur-cache-refresh` command forces the reference rebuild and reports the partial-update count.

For native validation run `~/umbriel-harness --partial-blur-suite` from the logged-out TTY. Eight sessions compare full and partial rebuilding in both orders for changing and small-update backgrounds. All earlier optimizations, including bounded scratch retention, remain enabled. Allow 8–10 minutes plus build time. Results are saved separately under `profile-results/partial-blur-<timestamp>/`. The individual `--partial-blur` flag also works in Tracy mode; metadata records it. Older suites explicitly disable partial updates to preserve their comparison controls.

## Reviewed native results (2026-12-02)

Measurements used the local Intel ARL iGPU, 1920×1080 at 144 Hz, scale 1, SDR and combined blur/transparency. Each comparison used one binary and reversed run order. GPU engine work below is aggregate work per output commit, not individual frame latency. These synthetic results do not establish gaming performance on Santi's different hardware.

| Comparison                                             | Vibrance GPU work per commit | Sampled two-refresh intervals       |
| ------------------------------------------------------ | ---------------------------- | ----------------------------------- |
| First three experiments, static background             | 5.09 → 3.32 ms (35% lower)   | None in either optimized repetition |
| Scratch retention, small updates                       | 4.27 → 4.16 ms               | 25.7% → 2.5%                        |
| Partial blur updates, small updates, retention enabled | 4.19 → 3.79 ms (9.4% lower)  | 8.0% → 0%                           |

These are separate comparisons; do not add percentages or treat their timings as one simultaneous experiment. Scratch retention reduced CPU time per commit for small-update vibrance from 1.15 to 0.64 ms. With partial updates, all four shader cases across both small-update repetitions recorded zero two-refresh intervals in 7,902 sampled animation-interior intervals. Fully changing backgrounds still require broad rebuilds and retain pacing variability.

Evidence directories are `validation-20261202-205630`, `scratch-20261202-213805`, and `partial-blur-20261202-220746` under the ignored `profile-results/` directory. The partial suite's `03-changing-partial`, phase `1/vibrance`, is excluded: the user reported a touchpad swipe and its recorded final workspace was `eDP-1:1` instead of `eDP-1:2`. It is not evidence for a full-background regression or improvement. Later small-update sessions started fresh and had expected endpoint states. Raw input was not captured, so matching endpoints alone cannot prove absence of input.

Future captures reject unexpected workspace endpoints after preserving the phase data. This guard catches the observed interference; it does not replace avoiding input during measurement. The contamination does not require repeating the clean small-update comparison.
