# FuwaFuwaDance: progress notes

Handoff notes for continuing FuwaFuwaDance (named MikuDanceStudio-Linux
until 2026-12-07; renamed at the user's request: a name in MMD's style,
without "Miku" or "MMD"; checked free on the web, AUR and GitHub), the user's
own Linux-only project (repo https://github.com/ZeonPlay/FuwaFuwaDance, local
checkout `~/Projects/fuwafuwadance`). It started as the Linux port inside a
clone of the upstream Win32/DirectX 9 reconstruction
(https://github.com/jstzwj/MikuDanceStudio). That clone stays at
`~/Projects/MikuDanceStudio-linux` **as reference only**: comments saying
"upstream MikuDanceStudio src/..." point into its `src/`, and its
`res/assets/toon*.png` are MikuMikuDance's own toons (not distributable; use
`FFD_TOON_DIR=~/Projects/MikuDanceStudio-linux/res/assets` to compare).
Notes below written before the move say `linux/...` and `../src/...` for the
same places.

Last updated: 2026-12-07 (renamed to FuwaFuwaDance, v0.1.0 released).

## Start here (next session)

- Work in `~/Projects/fuwafuwadance` (remote `origin` =
  https://github.com/ZeonPlay/FuwaFuwaDance, branch `main`).
- v0.1.0 is released: https://github.com/ZeonPlay/FuwaFuwaDance/releases/tag/v0.1.0
  (AppImage, .deb, .rpm, Arch .pkg.tar.zst, tar.gz, SHA256SUMS.txt; all built
  by CI, the AppImage also run and compared on the user's laptop).
- Open items, in order:
  1. Delete the old fork ZeonPlay/MikuDanceStudio-Linux (unused). Needs the
     user to delete it in Settings, or `gh auth refresh -h github.com -s
     delete_repo` first (gh has no delete_repo scope yet).
  2. AUR: blocked. On 2026-12-07 AUR registration was temporarily closed
     (wave of automated sign-ups; announced on aur-general / Arch news, no
     manual queue). Ask the user whether it has reopened; do not retry the
     page. Meanwhile Arch users use the release .pkg.tar.zst or `makepkg -si`
     in `packaging/arch`. Once they have an account and their SSH
     key (`~/.ssh/aur`) is added: clone `ssh://aur@aur.archlinux.org/
     fuwafuwadance.git`, copy `packaging/arch/PKGBUILD` and `.SRCINFO`
     (sha256 already pinned for v0.1.0), commit as ZeonPlay, push.
  3. Done 2026-12-07: FuwaFuwaDance is installed in `~/.local` (launcher
     entry, icon, .pmx/.pmd/.vmd/.pmm associations, KDE cache refreshed);
     the old `mikudancestudio` files were removed. Update it with
     `ninja -C build install` (build/ is configured for $HOME/.local).
  4. **NEXT: our own toons, then refine them** (user, 2026-12-07: "kita pake
     toon kita sendiri, lalu disempurnakan"). See "Toon task" below.
  5. Then the feature ideas under "Not done yet".

### Toon task (start here)

Background: models may reference MMD's shared toon01..10 instead of their
own. We never ship MMD's files; `Renderer::SharedToon` (src/renderer.cpp,
`if (!loaded)` block) falls back to built-in ramps from the `kShade` table
(lit = white, a 4-row soft step from row 14 to the shade color). The user
saw a comparison and wants FuwaFuwaDance's own toons used everywhere, made
better.

1. Use our own toons on the user's laptop too. Today their
   `~/.local/share/mikudancestudio/toon` (MMD toons copied there by the old
   install) wins over the built-in ramps, via the legacy search path added
   in the rename. Ask before touching their files, then move that folder
   to `~/.local/share/fuwafuwadance/mmd-toon-reference/` (not searched; it
   stays useful as `--ref` / `FFD_TOON_DIR` for comparing) and remove the
   two legacy `mikudancestudio/toon` lines from `SharedToon`. Keep the
   `FFD_TOON_DIR` / `~/.local/share/fuwafuwadance/toon` user override.
2. Refine the ramps. Preview: `tools/toon_preview.py out.png --ref
   ~/.local/share/fuwafuwadance/mmd-toon-reference` (reads kShade and the
   step straight from renderer.cpp; strip + shaded sphere per slot; Read
   the PNG to look at it). Measured character of the reference copies
   (32x32, row 0 = lit; use as targets for tone and step, design our own
   values, do not copy pixels):

   | slot | reference character | built-in now |
   |---|---|---|
   | 00 | white, no shade | same |
   | 01 | neutral grey, shade lum ~0.80, hard step at row 16 | close; step soft |
   | 02 | faint pink, lum ~0.91, hard at 16 | too red/orange |
   | 03 | dark neutral grey, lum ~0.60, hard at 16 | pale violet, far too light |
   | 04 | near white, warm, lum ~0.95, hard at 16 | too orange |
   | 05 | faint peach, lum ~0.93, soft step low (rows ~20-24) | too violet |
   | 06 | gold: lit yellow, shade dark yellow lum ~0.63, light highlight band around rows 8-11 | grey |
   | 07-10 | pure white in these copies | tinted shade |

   - The reference copies are the fallbacks embedded in MikuMikuDance.exe
     (upstream res/assets), not MMD's `Data/toon07..10.bmp`; real 07-10 may
     not be white. Ask the user whether they have an MMD `Data` folder to
     check against before deciding 07-10 (else make them very light).
   - Toon06 needs a lit color other than white and a highlight band: extend
     the table to per-slot {lit, shade, step row, step width, optional band}
     instead of shade-only.
   - Prefer a hard (1-2 row) step at row 16 like MMD unless a slot is soft.
3. Show the user the preview (built-in vs reference) and get an OK before
   committing. Then render a model that really uses shared toons: find one
   by running snapshots with `FFD_TOON_DIR` pointing at solid red
   toon00..10 and seeing which models change (see "Testing without
   clicking"; in the 2026-12-07 test only models 3 and 4 of the scratch
   list changed, and only through toon00).
4. Commit (author ZeonPlay, no AI attribution), push, reinstall locally
   (`ninja -C build install`). Ask whether to release it as v0.1.1 (bump
   version, metainfo `<release>`, PKGBUILD pkgver; tag; then
   `updpkgsums` + `.SRCINFO` after the tag).
- New release: bump `project(... VERSION)`, metainfo `<release>`, PKGBUILD
  `pkgver` (+ `updpkgsums`, `.SRCINFO` after tagging), commit, `git tag -a
  vX.Y.Z`, push the tag; the workflow publishes the release.

## Ground rules

- Native only (no Wine). SDL3 + OpenGL 3.3 (libepoxy) + Dear ImGui + glm +
  Bullet 2.75; ffmpeg CLI for audio decoding.
- Repo rule (`CLAUDE.md`): **never** add `Co-Authored-By: Claude` or any AI
  attribution to commit messages. Author ZeonPlay. Commit and push only when
  the user asks.
- Own repository, not a fork, branch `main`. Never push to upstream jstzwj.
- The user writes Indonesian and wants answers in Indonesian. Keep the focus
  on the project.

## Build, run, install

```sh
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$HOME/.local"
ninja -C build            # build
ninja -C build install    # -> ~/.local/bin/fuwafuwadance, .desktop, icon, mime
update-mime-database ~/.local/share/mime; update-desktop-database ~/.local/share/applications
```

- `build-bundled` = `-DFFD_BUNDLED_SDL=ON -DCMAKE_INSTALL_PREFIX=/usr` (SDL3
  3.4.22 from source, static; what the release packages use).
- An ASan/UBSan build: configure `build-asan` with
  `-DCMAKE_CXX_FLAGS="-fsanitize=address,undefined"` (the old one lived in
  the reference clone's `linux/build-asan`). Run it with
  `ASAN_OPTIONS=detect_leaks=0`.
- `~/.local/bin` is **not** on the desktop session's PATH, so CMake writes the
  installed `.desktop` file with an absolute `Exec=` path. Keep it that way.
- After every change the user tests, reinstall (`ninja -C build install`)
  and tell them to restart the app.

## Source map (`linux/src`)

| File | What |
|---|---|
| `main.cpp` | SDL/GL/ImGui setup, main loop, CLI, offscreen snapshots, test-script input |
| `app.hpp/.cpp` | `App` state; seek/play/tick, file loading, dialogs, save queue, undo/redo, camera orbit/pan/zoom, `RenderScene` |
| `ui.hpp/.cpp` | All ImGui panels: menu, shortcuts, Scene, Bones tree, Bone inspector, Curve, Morphs, Timeline, viewport overlay and gizmo, help |
| `renderer.hpp/.cpp` | OpenGL renderer (MMD look, edges, ground shadow, self-shadow map, grid) |
| `animation.hpp/.cpp` | `ModelInstance`: key evaluation, IK, append, morphs, skinning, overrides (unregistered pose), key editing API |
| `physics.hpp/.cpp` | Bullet rigid bodies and joints like MMD 9.32 |
| `vmd.hpp/.cpp` | VMD load / save (`SaveVMD`), bezier sampling |
| `pmm.hpp/.cpp` | `.pmm` (format 0002) loader and writer (`SavePMM`), accessories included |
| `xfile.hpp/.cpp` | DirectX `.x` loader (text + binary, 32/64-bit floats; not tzip/bzip), D3DXLoadMeshFromX semantics |
| `accessory.hpp/.cpp` | `Accessory` (placement, keys), `.vac`, texture types, `AccessoryWorld`, `ApplyAccessoryKeys` |
| `export.hpp/.cpp` | `VideoExporter`: MSAA FBO -> glReadPixels -> ffmpeg stdin (fork/exec) |
| `gl.hpp` | RAII owners for GL objects (`gl::Texture`, `gl::Buffer`, `gl::VertexArray`, `gl::Framebuffer`, `gl::Renderbuffer`, `gl::Program`, `gl::Shader`) |
| `raii.hpp` | `UniqueHandle<Traits>`, `UniqueFd`, `UniqueIconv`, `UniqueFile`, `FreeWith<fn>` deleter for C frees |
| `diag.hpp/.cpp` | Session log (`diag::Session`, owned by `main()` in interactive runs): stderr tee, crash handler (SIGSEGV/SIGBUS/SIGFPE/SIGILL/SIGABRT + `std::terminate`), hang watchdog, `diag::Activity` / `Phase` / `Heartbeat`, `diag::Write` |
| `perf.hpp/.cpp` | Frame profiling for the F3 overlay: `perf::Scope(Section)`, `FrameCounters()` (draw calls, triangles, upload bytes), `EndFrame`, `Last()` (0.5 s averages) |
| `process.hpp/.cpp` | `ChildProcess` (terminates + reaps on destruction), `Spawn` (fork/execvp, argv built before fork), `Pipe`, `OpenForWrite` |
| `pmx.cpp`, `pmd.cpp`, `model.hpp` | Model loaders |
| `audio.*`, `image.*`, `text.*`, `fs.*` | ffmpeg audio, stb_image, CP932 via iconv, path resolution |
| `third_party/imgui` | Dear ImGui v1.93.1-docking (MIT) |
| `third_party/stb` | stb_image 2.34 |

Key design points:

- MMD space is left-handed: `glm::perspectiveLH_NO`, `glFrontFace(GL_CW)`.
  Camera view = `T(0,0,-dist)·Rz·Rx·Ry·T(-target)` (`Renderer::ViewMatrix`).
- Motions bind by CP932 names truncated to 15 bytes (`BoneTrackName`).
- Unregistered pose edits are "overrides" in `ModelInstance`; Enter calls
  `RegisterOverrides`, and `Seek` clears them, as MMD does.
- Undo (`App::undo/redo`): full motion snapshots for key edits
  (`PushUndo(app, model)`, model `-1` = camera) and cheap pose-only snapshots
  (`PushPoseUndo`). `ui.cpp` captures the pose at the start of each UI frame
  (`UiState::poseBefore`) and pushes it from `BeginPoseEdit()` when a gesture
  starts.
- Timeline selection is `UiState::tlSel` (`TlSel{RowKind, index, frame}`). Key
  moves and deletes go through `EditSelectedKeys` → `EditTrack`. A key on the
  model's summary row stands for every key of that model at that frame.
- The ImGui layout is kept in `~/.local/share/FuwaFuwaDance/fuwafuwadance/imgui.ini`.
  The dockspace ID is `"MainDockSpace2"`; change the ID to force a new default
  layout when panels are added.

## Done

Phase 1 (player): PMX/PMD, VMD bone/morph/camera/IK, Bullet physics, MMD-style
rendering, music, drag and drop, snapshot rendering.

Phase 2 (editor), all verified:

- Docked editor UI with CJK font (Noto Sans CJK), F1 help.
- Camera controls (user's choice): **left drag rotates, right/middle drag pans**,
  wheel zooms, rotation direction inverted on both axes. Numpad 1/3/7 view
  presets (Ctrl = opposite side).
- Bone picking, gizmo (X/Y/Z rings, white view ring, move arrows, X toggles
  local/global axes), Ctrl+drag free rotate/move, numeric fields.
- Register keys (Enter), delete, copy/paste pose (Ctrl+C/V), mirrored paste
  (Ctrl+Shift+V), reset (Ctrl+R / Ctrl+Shift+R), PgUp/PgDn key jumps.
- Undo/redo (Ctrl+Z / Ctrl+Y) for key edits, curve edits, camera key edits and
  pose edits.
- Timeline: one row per keyed bone/morph, select, drag to move, box-select,
  Delete, pan/zoom, draggable red frame line.
- Curve panel: interpolation of the key at the current frame (bone 4 channels,
  camera 6), handles, numeric values, presets.
- Self shadow (shadow map, MMD `full.fx`-like toon blend), toggle in Display.
- Save VMD (model or camera); round trip verified on real motions.
- `.pmm` 0002 loading; verified against a synthetic project generated from
  upstream `pmm_save.cpp`'s layout. **No real MMD-made `.pmm` has been tested**,
  because there is none on this machine.

## Fixed bugs (2026-12-07, verified offscreen; user has not re-tested yet)

1. **Red frame line could not be dragged with no keyframes.** `Seek()` clamped
   to `LastFrame(app)`; now it clamps to `[0, kMaxFrame]` (`app.hpp`), like
   MMD. Play from past the last key still restarts at 0 (`SetPlaying`).
2. **Loop did not loop.** Cause: the music was shorter than the motion
   (`bgm.wav` 15.07 s ≈ 452.1 frames, motion ends at 453). `Tick()` took the
   frame from `Audio::Position()`, which stops at the end of the music, so
   `target >= last` was never reached and playback froze there. Fix:
   `Audio::AtEnd()`; once every sample is handed to the device `Tick()` goes
   on with the wall clock (it keeps `playStartWall/Frame` in step while the
   music drives). This also fixes starting play past the end of the music.

## Phase 3 (2026-12-07): project save, camera keys, video export

Verified offscreen; the user has not tested them in the window yet.

- **Save `.pmm`** (`SavePMM`, File > Save project Ctrl+S / Save as
  Ctrl+Shift+S; VMD saves moved to the menu only). Written field by field after
  `../src/io/pmm_save.cpp`; the tail after the music path was checked against
  `../src/io/pmm_load_v2.cpp`'s read order. Track layout: dense record i =
  bone/morph i's frame-0 key (a first key > 0 is copied back to 0), sparse
  pool indices from boneCount up, prev/next links. Unmodelled sections get
  MMD's new-scene defaults (light key, gravity 9.8 / noise 10, self-shadow
  0.01125, identity camera basis...). External-parent selector table = root
  dummy + bones MMD types Move/IK (`ParentSelectors`). Paths are CP932 in
  `Z:\` form; a trailer `<utf8 lines>` + u32 length + `"MDSUTF8\0"` keeps
  UTF-8 paths (MMD stops reading before it). The loader now reads that trailer,
  maps `Z:\`, skips untouched single frame-0 keys (MMD stores one per bone),
  and only renormalizes drifted quaternions, so load+save is byte-stable.
  **Still not opened in a real MikuMikuDance**: please test with MMD/Wine.
- **Camera keys**: moving the view while a camera motion drives it is an
  unregistered change (`App::cameraEdited`, `EditCamera()`); Seek / play drop
  it. Enter registers it with the bone/morph changes, Ctrl+Enter
  (`RegisterCameraKey`) always registers the current view; Scene panel has
  numeric Position / Rotation / Distance / FOV, Register / Delete key, Revert.
  Undo uses the existing camera snapshots.
- **Video export** (File > Export video, Ctrl+E; `--export` on the CLI): size
  presets, 30/60 fps, frame range, music, CRF. While exporting `main.cpp`
  calls `exporter->Step(app, 0.04)` instead of `Tick`, a modal shows progress
  with Cancel; drops are ignored. Cancel / failure deletes the partial file.
  1080p runs at about 50 frames/s on this machine.
- CLI: `--save-pmm out.pmm`, `--export out.mp4 [--size] [--fps] [--range S:E]
  [--no-music]`.

## Physics fixes (2026-12-07, after the user saw resting objects tremble)

- `ModelPhysics::Readback` read the Bullet motion state, which extrapolates
  along the velocity by the leftover sub-step time (different every frame).
  MMD (`../src/physics/physics_frame.cpp`, 0x4B25D0) reads
  `body->getWorldTransform()`; now we do too (`BodyTransform`). Resting
  bones' frame-to-frame motion roughly halved (max 0.26 -> 0.14..0.19 px).
- Mode 2 bones kept the animated *position*, so they did not follow a
  swinging physics parent. Now, like MMD part 3, they take the physics
  rotation and sit at their rest offset from the parent.
- What is left (~0.1 px at 900p, only at 1/60 s step boundaries) is the
  steady solver wobble of Bullet 2.75 with gravity -98 and MMD's settings.
  Damping it further (more solver iterations, split impulse, sleeping)
  would be a deliberate deviation from MMD; not done, ask the user first.

## RAII (2026-12-07, user asked "fokus di RAII dulu")

No manual `new`/`delete`, `glGen`/`glDelete`, `close`, `waitpid`, `fclose`,
`iconv_close`, `stbi_image_free` or `SDL_Destroy*` pairs remain in our code;
each resource has one owner that frees it in its destructor.

- Physics: Bullet objects are `unique_ptr`s. Bodies and constraints use
  deleters (`physics_detail::RemoveBody/RemoveConstraint`, at namespace scope
  because GCC rejects a nested deleter with a default member initializer)
  that remove them from the world first. Member order is the destruction
  contract: world parts, world, ground, `bodies_`, `joints_` (joints die
  first, the world last but before its solver/broadphase/dispatcher/config).
  Inside `Body`: shape, motion, body (body dies first).
- Renderer / exporter / snapshot `Target`: `gl::` owners. Texture cache
  entries own their texture; `GpuModel::textures` are non-owning ids.
  `ReleaseModel` is just `models_.erase`.
- `main()`: `SdlSession` (SDL_Quit), `WindowPtr`, `GlContextPtr`, then the
  `App` (so the renderer, exporter and audio die before the context and
  window), `ImGuiSession` (backends shut down on any exit path).
- Audio: `stream_` is the last member so it closes (stopping the callback)
  before the samples and mutex go away. ffmpeg decode uses `Spawn` + `Pipe`.
- Exporter: `UniqueFd pipe_`, `ChildProcess ffmpeg_`, `unique_ptr<GpuTargets>`;
  the destructor only calls `Cancel()` (removes the partial file).
  A missing ffmpeg now reports "ffmpeg is not installed" even when it is
  noticed by a failed write.
- Snapshot conversion runs ffmpeg through `Spawn` instead of `std::system`
  (no shell quoting of paths).
- SDL save-dialog contexts: `unique_ptr` released into the callback, which
  takes it back (SDL calls it exactly once).
- Verified: snapshot at frame 200 bit-identical to the pre-refactor build
  (Release and ASan), `--save-pmm` output identical to before and stable on
  resave, CLI export with audio, UI export Cancel, missing-ffmpeg paths; ASan
  with LeakSanitizer clean except a 206-byte leak inside SDL's own
  `SDL_ShowSimpleMessageBox` (library internal, error path only).

## Session log, crash and hang reports (2026-12-07)

The user sees "Not Responding" at times after importing music, VMD, model
and camera, cause unknown; they asked for an automatic log. Not reproduced
here yet: waiting for a log from them.

- Log: `~/.local/share/FuwaFuwaDance/fuwafuwadance/logs/mds-<date>-<time>-<pid>.log`,
  newest 20 kept, only for interactive runs (`FFD_LOG=1` forces it in
  offscreen/batch runs, `FFD_LOG_DIR` redirects it, `FFD_NO_LOG=1` disables).
- Contents: header (build, command, kernel, session type, SDL, video/audio
  driver, GL renderer), each `LoadFile` / save with duration
  (`diag::Activity`), status and error messages, stderr (fd 2 is a pipe read
  by a tee thread that also forwards to the terminal), export start/end.
- Hangs: main loop calls `diag::Heartbeat()` and `diag::Phase("...")`. A
  watchdog thread reports `NOT RESPONDING` after 2 s without a frame,
  samples the main thread's stack (signal `SIGRTMIN+2` -> `backtrace()`),
  resolves our frames with `addr2line` (binary built with `-g1` and
  `-rdynamic`), repeats every 5 s (max 12), and logs `responding again`.
  Modal error dialogs are marked `waitingForUser` so they are not hangs.
- Crashes: handlers on an alternate stack write signal, phase, activity and
  `backtrace_symbols_fd` to the log and terminal, then re-raise (exit 139).
  Not installed in ASan builds. Uncaught exceptions are logged then abort.
- Unclean end detection: the log is `flock`ed while running and ends with
  `=== session end ===`; the next start reports a previous log without the
  marker (and not locked) in its status bar and log header.
- Test hooks: `FFD_DEBUG_STALL=<seconds>` (stalls the 10th frame),
  `FFD_DEBUG_CRASH=1` (SIGSEGV at the 10th frame). Verified both, with Release
  and ASan (clean); snapshot and `.pmm` output unchanged.
- **Found by the first real log (user, 08:04):** the "Not Responding" was a
  deadlock, not slow loading. Main thread: `Audio::Position()` held
  `Audio::mutex_` and called `SDL_GetAudioStreamQueued` (needs SDL's stream
  lock). Audio thread: SDL holds the stream lock while calling
  `Audio::Callback`, which takes `mutex_`. ABBA -> both wait forever, at a
  random moment during playback. Fix: `StreamLock` in audio.cpp takes
  `SDL_LockAudioStream` first, then `mutex_`, everywhere except the callback
  (where SDL already holds it). Rule: never call SDL on the stream while
  holding only `mutex_`.
- Measured with Ye Shunguang + 喵 motion/camera/bgm.wav (15 s): model 0.10 s,
  motion 0.02 s, music 0.43 s; all loading is on the main thread, so long
  songs / big texture sets block the UI (likely suspect; async loading is the
  fix if the user's log confirms it).

## Performance, step 1 (2026-12-07, user: "yang urgent terapkan")

The user wants it light for low-end devices and many objects (buildings are
planned). Proposed list (in chat): 1 overlay, 2 static objects, 3 frustum
culling, 4 shadow, 5 GPU skinning, 6 draw calls, 7 quality presets, 8 power
saving. Done now: 1, 4 (resolution part), 6 (texture/uniform caching), 7, 8.
Next when asked: 5 (GPU skinning, must stay identical incl. SDEF/morphs),
then 2 + 3 together with accessories / stages (`.x`).

- `ViewportTarget` (main.cpp): the interactive 3D view renders into its own
  FBO (MSAA renderbuffers + resolve) at `quality.renderScale`, then
  `glBlitFramebuffer` into the viewport rect (GL_LINEAR when scaled). The
  window has **no MSAA** any more (blitting into a multisampled default
  framebuffer is invalid). Snapshot / export paths unchanged and identical.
- `RenderOptions::pixelScale` keeps edge widths in displayed pixels;
  `RenderOptions::shadowMapSize` -> `Renderer::CreateShadowMap` on change.
  During an export the view uses the export's 4096 map (no recreate thrash).
- `QualitySettings` in `App` (`ApplyQualityPreset`): Low = 0x MSAA, 0.75,
  1024; Medium = 2x, 1.0, 2048; High = 4x, 1.0, 4096 (default, the old look).
  Saved in imgui.ini via an ImGui settings handler (`RegisterSettings`,
  section `[FuwaFuwaDance][Settings]`), also `PowerSaving`, `PerfOverlay`.
- Renderer: per-material texture/sphere/toon ids resolved once in `Prepare`
  (`GpuModel::materialTextures`); model-program uniform locations cached
  (`ModelUniforms mu_`); every draw goes through `DrawElements` (counts).
- Power saving (main loop): idle when not playing/exporting, no text input,
  >1 s since the last event and >5 s with physics on; then
  `SDL_WaitEventTimeout(nullptr, 500)`. File dialogs wake it
  (`WakeMainLoop()` pushes `SDL_EVENT_USER`). Minimized / occluded / hidden
  window: Tick only, no render, 10 ms sleep. A velocity-based "physics at
  rest" test was tried and dropped: a resting model keeps ~1 unit/s solver
  wobble on small bodies forever.
- Measured (Ye Shunguang, 1600x900 window, offscreen run): GPU for the 3D
  view High 3.9 ms -> Low 1.6 ms; CPU: UI ~2.2 ms, animation ~1.0, skinning
  ~0.8, physics ~0.4, upload ~0.25. Idle CPU 0 % ~6 s after the last input
  (was ~140 % without vsync in the offscreen driver).
- Test hooks: `FFD_QUALITY=low|medium|high`, `FFD_PERF=1` (overlay on).

## Accessories / stages (2026-12-07, user's test stage: Cosmo-Pod)

Test data: `~/Documents/MMD/Stage/mmd_gumi_s_cosmo_pod_stage_set_by_trackdancer_d52gpcp/`
(5 text `.x` from SketchUp; stage.x is 8.9 MB, 50k triangles, loads in ~0.3 s).
Verified offscreen; **the user has not looked at it in the window yet**.

- Loader (`xfile.cpp`): generic token tree, frames' `FrameTransformMatrix`
  applied (D3D row matrix read column-major = glm form), fan triangulation,
  vertices split per (position, normal index), one subset per material in
  file order, short face-material lists repeat the last index, meshes
  without materials get gray 0.5. Like MMD, a mesh that is not
  position+normal+uv gets D3DXComputeNormals (angle weighted) even if the
  file had normals. Binary verified with a text->binary converter (pixel
  identical snapshot); truncated files give errors (ASan clean).
- Texture types as `../src/render/accessory.cpp`: `a*b.sph/.spa` (4/5),
  `.sph`/`.spa` alone (1/2), `screen.bmp` (3: no capture here -> untextured).
- Rendering = MMD's fixed-function path, per vertex: material ambient = file
  diffuse, diffuse/specular x0.1, light diffuse 10, light ambient = light
  color - 0.3, normals by inverse transpose of world **without
  renormalizing** (world has scale Si*10, so shading depends on Si, as in
  MMD). Back faces culled, alpha test 1/255, additive blend option, drawn
  before the models (MMD's accessory split order). Shadow on (MMD default
  off): ground shadow, cast into the self-shadow map, receive with the
  effect-path approximation (normalized normals, diffuse * shadow).
- Placement: `S(Si*10) Rz Rx Ry T(pos)` (row order), attached =
  bone `global` * that (bone index max(parentBone, 0)).
- Scene panel "Accessories": list (visible, remove), position, rotation
  (deg), Si, opacity, shadow, additive, attach to model + bone.
  Keys, undo and timeline rows: see the next section.
- `.pmm`: accessory blocks read and written (pmm_save.cpp layout, opacity
  byte quirk), keys kept; `ApplyAccessoryKeys` follows MMD (scale/opacity
  linear, the rest steps) only when there are >= 2 keys, so UI edits of a
  static accessory are not reverted. Trailer gets `accessory\t<path>` lines in
  file order. Save -> load -> save byte-stable; trailer stripped still
  finds files through `Z:\`.

## Performance step 3: frustum culling (2026-12-07)

- `BoxInFrustum(mvp, lo, hi, margin)` (renderer.cpp): all 8 corners outside
  one homogeneous clip plane -> culled.
- Accessories: whole mesh, then per material (local bounds in
  `GpuAccessory::materialBounds`), also for their ground shadows
  (`viewProj * shadow * world`).
- Models: skinned AABB each frame; model (5 % x/y margin for edges) and
  ground shadow tested separately; fully culled models skip the upload too
  (the shadow-map pass still uploads them).
- F3 overlay shows `culled` and accessory triangle count.
- Verified: snapshots at 7 frames of the camera motion with the stage are
  byte-identical to the build without culling; ~10 parts culled per frame
  in the stage view; ASan export clean.
- Next performance items: 5 (GPU skinning), 2 (static objects: accessories
  are already static VBOs), shadow-map culling.

## Accessory keys, undo, timeline rows (2026-12-07)

Verified offscreen (UI scripts) and with ASan; **the user has not tried it**.

- Like MMD (`LoadAccessoryFile` 0x460B30 sets frame[0]), every loaded
  accessory gets a frame-0 key from its load-time placement. Register =
  MMD's `RegisterAccessoryKey` (0x413CB0): overwrite a key at that frame or
  insert one (`RegisterAccessoryKey` in accessory.cpp, `RegisterAccessory`
  in app.cpp with undo). The frame-0 key cannot be deleted or moved, and no
  other key can be moved onto frame 0 (the move is clamped per accessory).
- `Accessory::edited` = unregistered panel change (orange "Changed" line,
  Revert button). Enter / "Register (Enter)" / Edit menu register every
  edited accessory together with bones and the camera; "Discard
  unregistered changes" reverts them (`RevertAccessoryEdit`). With >= 2 keys
  a seek drops the change (keys apply again), as MMD. **Kept deviation:**
  with only the frame-0 key the change survives seeks and is what `.pmm`
  saves (MMD would snap back to the frame-0 key). The workflow is: change at
  frame 30 -> Enter -> keys at 0 (old) and 30 (new).
- Undo: `UndoEntry::accessory` >= 0 holds an `AccessoryState` (keys,
  placement, additive, edited, appliedFrame). Panel widgets push one entry
  per gesture (placement compared before/after the widgets,
  `UiState::accessoryGesture` until no item is active); the visible
  checkbox in the list pushes its own entry. `RemoveAccessory` drops that
  accessory's entries and renumbers the rest.
- Timeline: one orange row per accessory after Camera (label click
  selects it, key click seeks and selects it, box select, drag move,
  Delete keys). Selection is cleared when the accessory count changes.
  Accessory keys count in `LastFrame` and in PgUp/PgDn.
- `RemoveModel` also renumbers `parentModel` inside accessory keys.
- After loading a `.pmm` no accessory is selected (UI scripts must click the
  row at y ≈ 162 / 188 first; the panel's Scale field is at y ≈ 266,
  Register key at (42, 390), accessory rows in the timeline start at y ≈ 791).

## Performance step 4: GPU skinning + shadow-map culling (2026-12-07)

The user's laptop is this machine: Acer Aspire A314-23M, Ryzen 5 7520U
(4c/8t Zen 2), **Radeon 610M iGPU** (2 CUs, radeonsi), 8 GB RAM,
1366x768 panel. "Langsung buat aja yang urgent."

- `SetGpuSkinning()` / `GpuSkinning()` (animation.hpp, a global set by
  `ApplySkinningMode(app)` every `Tick` and after the renderer is made):
  quality setting `gpuSkinning` (default on, View > Quality > "Skin models
  on the GPU", `GpuSkinning=` in imgui.ini, `FFD_SKINNING=cpu|gpu` for
  tests) and `Renderer::GpuSkinningAvailable()` (the shader linked; if not,
  CPU with a stderr note and the menu item greyed out).
- GPU path: `Skin()` only computes the bone matrices and the bounds.
  `Renderer::SkinOnGpu` uploads the matrices to a texture buffer (RGBA32F,
  4 texels per bone, unit 7), uploads morphed rest positions + UVs only for
  `[MorphBegin, MorphEnd)` (the vertices any vertex/UV morph touches) and
  only when `MorphVersion()` changed, then one transform feedback pass
  (`kSkinVS`, rasterizer discard) writes skinned position + normal into
  `skinnedVbo`; `gpuVao` reads that + morph UVs + edge scale, so the
  shadow-map, model, edge and ground-shadow passes are unchanged
  (`GpuModel::drawVao` picks the VAO). The shader ports `Skin()` exactly,
  incl. glm `quat_cast` / `slerp` / `mat3_cast` for SDEF.
- `ApplyMorphs` now resets only the morph range (CPU saving in both modes).
- Bounds (`BoundsMin/Max`, used for culling and to fit the shadow-map
  frustum): CPU = exact; GPU = per-bone rest-space vertex boxes (widened by
  the vertex morphs' reach) under each bone matrix. For Ye Shunguang the
  box is within ~3 % of exact.
- Verified: CPU vs GPU snapshots of all 5 test models (`--no-self-shadow`):
  max diff 0-1/255 except Flandre (SDEF) with 28 scattered edge pixels,
  worst 9/255. With self shadow the looser bounds change ~865 pixels (max
  13/255). Release == ASan output; export works.
- Measured (Ye Shunguang + camera, 1366x768, High): skinning 0.96 ->
  0.02 ms, upload 0.22 -> 0.05 ms, vertex upload 0.96 -> 0.03 MB/frame,
  GPU 3.49 -> 3.21 ms, 219 -> 280 fps (offscreen, no vsync).
- Shadow-map pass: accessories culled per mesh and per material against
  `lightViewProj_` (what lies outside would be clipped anyway). Cosmo-Pod
  stage + model with accessory shadows on: 16 of 63 shadow draws culled at
  frame 200, snapshots byte-identical at frames 100-400.
- Test helper kept in scratchpad: `vac/*.vac` (stage parts with shadow on).
- Ideas left: `ParallelFor` creates threads every call (CPU path only now);
  async loading; light-frustum fit that ignores off-screen models.

## Fit camera to model (2026-12-07)

User: with a camera VMD made for a taller model, short characters showed
only the top of the head; "alternatif atau cara apapun, pokoknya yang
terbaik". Not a bug: camera keys are absolute. People adapt cameras by
hand: `CHUCHUCHU/YYBCanera.vmd` is `Camera.vmd` with every target Y - 3.

- `CameraFit` (app.hpp): target.y * scale + offsetY, distance * scale;
  X / Z kept (dance travel is not scaled with the model). `preview` applies
  it in `CurrentCamera()` (identical to the baked result: camera values
  interpolate linearly), `ApplyCameraFit` bakes the keys in range with
  `PushUndo(app, -1)`.
- Auto scale = `ModelHeadHeight` (bone 頭 / head / Head / 首 / neck, else
  87 % of the top vertex) / `CameraHeadHeight` (median target Y of the
  nearest 30 % of keys by |distance|, minus 1). Head heights: Flandre 12.98,
  Ye Shunguang 13.51, 鸣潮 14.46, Copano 17.54, Oguri 17.75. Cameras:
  喵 15.73 (Ye -> x0.86), CHUCHUCHU 16.82 (Flandre -> x0.77), YYB 13.8.
  Checked with contact sheets: close-ups that showed only the hat now frame
  the face.
- UI: Scene > Camera "Fit to model..." and Edit menu open a floating window
  (model, head heights, "Camera made for" editable, Height scale, Extra
  height, All frames / range, Preview, Auto, No change, Apply, Cancel).
  The Scene panel suggests it ("Camera looks made for a taller model
  (x0.77)", Fit now / Ignore) when |auto - 1| >= 0.08; the estimate is
  cached on a key signature so it disappears after Apply.
- Test hook: `FFD_CAMERA_FIT=auto|<scale>` bakes the fit after loading
  (works with --snapshot). UI script: at 1600x900 with one model and no
  accessory, "Fit now..." is at (33, 302), Apply at (117, 373).

## Own repository and packaging (2026-12-07)

User: "mau jadi milik ku sendiri untuk versi Linux only, jadi di release ada
file appimage, native, dan tar.gz, kalo bisa masuk ke AUR". Chose: delete
the fork, new standalone repo with a fresh history (Linux code only);
native = Arch .pkg.tar.zst + .deb + .rpm; no AUR account yet.

- Layout: `src/`, `third_party/{imgui,stb,bullet275}` (Bullet 2.75 `src`
  unmodified + its LICENSE), `data/` (desktop, mime, icon, AppStream
  metainfo), `packaging/arch/PKGBUILD` (AUR, from the GitHub tag tarball,
  system sdl3), `packaging/appimage/build-appimage.sh` (linuxdeploy),
  `.github/workflows/release.yml`, `THIRD-PARTY-NOTICES.md`, `CLAUDE.md`.
- MikuMikuDance's toon textures are no longer used or shipped (extracted MMD
  resources, outside MIT). `Renderer::SharedToon` searches `$FFD_TOON_DIR`,
  `$XDG_DATA_HOME|~/.local/share/fuwafuwadance/toon`, `<bin>/../share/
  fuwafuwadance/toon`, the optional CMake `FFD_TOON_DIR`, as `toonNN`
  .bmp/.png; else built-in ramps (own colors). The 5 test models render
  identically (they use their own toons or toon00 = white).
- Version: `project(... VERSION 0.1.0)` -> `FFD_VERSION`, `--version`, log
  header. Bump it (and the metainfo `<release>`, PKGBUILD pkgver) per release.
- CMake: `FFD_BUNDLED_SDL` (FetchContent SDL3 3.4.22 tarball, sha256 pinned,
  static); glm found or fetched (1.0.1, pinned); CPack TGZ / DEB (shlibdeps,
  recommends ffmpeg) / RPM (autoreq); GNUInstallDirs; the launcher gets an
  absolute Exec= only when the prefix is under $HOME.
- CI (`release.yml`): job `portable` in an ubuntu:22.04 container (glibc 2.35,
  g++-12, pip cmake): bundled SDL, cpack TGZ;DEB;RPM, AppImage; job `arch` in
  archlinux:base-devel: makepkg on a `git archive`-like tarball; job
  `release` on `v*` tags: `gh release create` with all files and
  SHA256SUMS.txt. `workflow_dispatch` builds artifacts only.
- Verified: system build, bundled build (binary needs only libepoxy +
  libc/libstdc++), makepkg of the real v0.1.0 tag tarball, CI run green
  (all jobs), CI AppImage runs here and renders identically. The .deb
  depends only on libc6/libepoxy0/libgcc-s1/libstdc++6. .deb / .rpm not yet
  installed on a real Ubuntu / Fedora. makepkg's `-debug` package is left
  out of releases.
- App icon: `data/fuwafuwadance.svg` (+ 128 / 256 PNGs rendered from it with
  rsvg-convert), drawn for this project on 2026-12-07: a coral ribbon's
  motion path with three keyframe diamonds cut into it, on a flat ink tile
  (#1d1930 / #ff6f91; no gradients, glows or sparkles, by the user's
  /unslop). The icon used before was MikuMikuDance's own app.ico (from
  upstream res/assets): it was removed from the whole git history and
  v0.1.0 was re-released. Never take icons or images from the upstream
  `res/` folder: they are extracted MMD resources.
- Renamed MikuDanceStudio-Linux -> FuwaFuwaDance (user: name from MMD's style
  but no "MMD"/"Miku"; candidates were web-checked first, as the user asked).
  Env vars / CMake options use `FFD_`; `MigrateOldSettings` (main.cpp) copies
  the old imgui.ini once, renaming `[MikuDanceStudio]` sections.

## Not done yet (ideas the user saw)

Compressed `.x`; light and self-shadow keys; IK on/off and
visibility key editing; timeline tools (insert/delete frame space, range
select, key copy/paste); old `.pmm` 0001; MME effects (probably not worth it).

## Testing without clicking

The assistant cannot click the window, so UI behavior is tested offscreen:

```sh
fuwafuwadance FILES... --snapshot out.png --at FRAME --size WxH [--free-camera] [--no-self-shadow]
fuwafuwadance FILES... --ui-snapshot out.png --size 1600x900 [--at F] [--select-bone 左腕]
FFD_UI_SCRIPT="5 move 911 281; 8 down 1; 12 move 912 360; 14 up 1; 18 key ctrl+z" \
FFD_DUMP_BONE=左ひじ fuwafuwadance ... --ui-snapshot out.png
```

- `FFD_UI_SCRIPT`: `FRAME op args` separated by `;`. The ops are
  `move x y`, `down b`, `up b` (1 left, 2 middle, 3 right) and
  `key NAME` with NAME = a letter, `return`, `delete` or `space`, optionally
  `ctrl+` in front (e.g. `ctrl+s`, `ctrl+return`). The snapshot is taken 3 UI
  frames after the last event (add dummy `move` events to run longer).
- `FFD_DUMP_FRAME=1` prints `frame <ui frame> <app.frame> playing|stopped`
  plus the camera (target x/y, yaw, distance, `edited`, key count) each UI
  frame.
- `pmmparse.py` (scratchpad, may be gone) was an independent Python parser of
  the whole written `.pmm` used to check structure and key chains.
- `FFD_DUMP_BONE=name` prints the bone's screen position each UI frame
  (`dump <frame> x y`).
- At 1600x900 with the default layout: the viewport is x 320–1280, the
  timeline rows start at y ≈ 774 (Camera), 792 (model), then one row every
  18 px; frame 0 is at x ≈ 499 with about 1.58 px per frame.
- Scratch helpers lived in the session scratchpad and may be gone: a VMD round
  trip test, an edit-API test, and `mkpmm.py`, the synthetic `.pmm` generator
  that follows `../src/io/pmm_save.cpp`.

Test data on this machine:

- Models: `~/Documents/MMD/Models/` (Ye Shunguang: standard MMD bones and
  physics; Oguri Cap / 1098 Copano Rickey: Unity-style English bone names, so
  VMDs don't move them; 鸣潮_锁暝), `~/Downloads/Miy*/` (Flandre, mojibake
  folder name: use glob/Python to reach it).
- Motions: `~/Documents/MMD/Motion/喵/{动作＋表情.vmd, camera.vmd, 洛茜.vmd, bgm.wav}`.
