# FuwaFuwaDance

Play and edit MikuMikuDance data natively on Linux: no Wine, no DirectX.
PMX/PMD models, VMD motions and camera motions, DirectX `.x` accessories and
stages, MikuMikuDance projects (`.pmm`) and music, with Bullet physics set up
like MikuMikuDance v9.32, a docked editor and video export.

It uses SDL3 for the window, input and audio, OpenGL 3.3 for rendering, Dear
ImGui for the editor and the unmodified Bullet 2.75 sources MikuMikuDance's
physics behaves like (Bullet 3.25 is built in too, selectable for comparison). It started as the Linux port of
[MikuDanceStudio](https://github.com/jstzwj/MikuDanceStudio), the open-source
Windows reconstruction of MikuMikuDance, and is now developed on its own,
Linux only.

## Install

Download a package from the
[latest release](https://github.com/ZeonPlay/FuwaFuwaDance/releases/latest):

| Package | For | Install |
|---|---|---|
| `.AppImage` | any distribution | `chmod +x FuwaFuwaDance-*.AppImage` and run it |
| `.deb` | Ubuntu, Debian, Mint, Pop!_OS | `sudo apt install ./fuwafuwadance_*_amd64.deb` |
| `.rpm` | Fedora, openSUSE | `sudo dnf install ./fuwafuwadance-*.x86_64.rpm` |
| `.pkg.tar.zst` | Arch, CachyOS, Manjaro | `sudo pacman -U fuwafuwadance-*.pkg.tar.zst`, or `fuwafuwadance` from the AUR |
| `.tar.gz` | anything else | unpack, run `bin/fuwafuwadance` |

Install `ffmpeg` too: it decodes music other than WAV and encodes exported
videos.

### Toon textures

MikuMikuDance's shared toon textures (`toon01.bmp` ... `toon10.bmp`) are not
distributed with this program; built-in ramps are used instead. If you own
MikuMikuDance, copy them from its `Data` folder to
`~/.local/share/fuwafuwadance/toon/` for the exact MikuMikuDance look.
Models that bring their own toon textures are not affected.

## Features

- PMX 2.0/2.1 and PMD models (BDEF1/2/4, SDEF, QDEF as BDEF4)
- VMD bone, morph, camera and IK on/off tracks with MMD bezier interpolation
- Bone deform order (layers, after-physics bones), append (付与) rotation and
  translation, CCD IK with MMD's per-iteration limit and knee "plane" solve
- Group, vertex, bone, UV and material morphs
- Bullet physics set up like MikuMikuDance v9.32: gravity -98, fixed 1/60 s
  steps, kinematic / dynamic / dynamic+bone-position bodies, 6DOF spring joints,
  collision groups, the joint overstretch clamp
- Motions on models without standard MMD bones (for example models
  extracted from games): a bone map gives their bones MMD names, rotations
  are carried over through a standard MMD skeleton and T-pose arms are
  lowered to MMD's rest pose. Built in: Umamusume. Add your own as
  `~/.local/share/fuwafuwadance/bonemap/NAME.csv`, one `MMD name,model
  name` pair per line (`#` comments); a fitting map of yours wins. Scene >
  "Use pose as rest" takes the pose you set as the rest pose instead (like
  mmd_tools' "Treat Current Pose as Rest Pose"). No leg IK is added yet, and
  facial expressions are not mapped.
- Two physics engines in one program: Bullet 2.75 (default, as MMD) and
  Bullet 3.25 (View > Physics engine, or `--physics bullet3`); the choice is
  remembered
- MMD look: diffuse + ambient, texture, sphere maps (sph/spa), toon, specular,
  edges (outlines), planar ground shadow, self shadow (shadow map, toggle in
  Display), grid
- Music in any format ffmpeg can decode; playback follows the audio clock
- MikuMikuDance projects (`.pmm`, format 0002), load and save: models with
  their keys, IK on/off and visibility, the camera, light, the current frame,
  loop and music. Paths saved on Windows (`C:\...`) are looked up next to the
  project. Saved projects follow MikuMikuDance 9.32's
  own writer; paths are stored in Wine's `Z:\` form, plus a UTF-8 copy after
  the MMD data for names CP932 cannot spell
- Accessories and stages: DirectX `.x` (text and binary; not compressed) and
  `.vac`, placed like MikuMikuDance (position, rotation, Si, opacity, shadow,
  additive, attached to a model's bone), with keys (register, timeline rows,
  move / delete, undo), saved in `.pmm`
- Fit camera to model (Scene > Camera > Fit to model): scales a camera
  motion's height for a model taller or shorter than the one it was made for,
  with a live preview; the Scene panel suggests it when a camera looks made
  for another height
- Camera editing: move the view and press Enter (or Ctrl+Enter) to register a
  camera key, numeric position / rotation / distance / FOV in the Scene panel
- Video export (File > Export video, Ctrl+E): H.264 + AAC (`.mp4`, `.mkv`,
  `.mov`) or VP9 + Opus (`.webm`), any size, 30 or 60 fps, a frame range,
  4x MSAA, physics stepped per output frame
- Editor: Scene, Bones (tree), Bone, Curve, Morphs and Timeline panels; click
  bones in the view, rotate / move them with the gizmo, Ctrl + drag or numeric
  fields, register keys (Enter), move / delete keys in the timeline, edit
  interpolation curves, undo / redo, save model or camera motion as VMD
- Drag and drop, open dialog, File > Open recent (last 10 files), free camera
  or VMD camera
- Outline thickness (View > Edge thickness or the Scene panel, 0 to 3x, also
  used by video export) and a viewport background colour, both remembered
- Save image (File > Save image, F12): the 3D view without the editor
  overlays, 2x supersampled, as a PNG in `~/Pictures/FuwaFuwaDance`
- Loop range: I / O (or In / Out in the timeline) set where the loop starts
  and ends; pressing again at the same frame clears the point
- Texture paths written on Windows (backslashes, wrong letter case) resolve

## Build from source

Dependencies: CMake 3.21+, a C++20 compiler (GCC 12+ or Clang 15+), Ninja,
pkg-config, libepoxy, SDL3 and glm (Arch: `sdl3 libepoxy glm cmake ninja`).
Without SDL3 or glm packages, `-DFFD_BUNDLED_SDL=ON` builds SDL3 from source
(it then needs the X11 / Wayland / audio development headers) and glm is
downloaded automatically.

```sh
git clone https://github.com/ZeonPlay/FuwaFuwaDance.git
cd FuwaFuwaDance
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build
./build/fuwafuwadance model.pmx motion.vmd camera.vmd music.wav
```

Install into `~/.local` (binary, launcher entry, icon and the
`.pmx/.pmd/.vmd/.pmm` file types):

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="$HOME/.local"
ninja -C build install
update-mime-database ~/.local/share/mime
update-desktop-database ~/.local/share/applications
```

Release packages are built by `.github/workflows/release.yml` when a `v*`
tag is pushed (`packaging/` holds the PKGBUILD and the AppImage script).

## Controls

Press F1 in the window for the full list.

| Key / mouse | Action |
|---|---|
| Space | play / pause |
| Home / End | first / last frame |
| Left / Right | previous / next frame (Shift: 10) |
| Up / Down | previous / next key of the selected bone |
| Left drag | rotate view |
| Right or middle drag, Shift + left drag | pan |
| Wheel | zoom |
| Click a bone dot | select the bone |
| Click empty space | deselect the bone (its gizmo goes away) |
| Drag a gizmo ring / arrow | rotate around X, Y, Z or the view (white ring) / move along an axis |
| X | gizmo local / global axes |
| T | show / hide the gizmo, keeping the selection (also View > Gizmo) |
| Ctrl + left / right drag | free-rotate / move the selected bone |
| Enter | register changed bones, morphs and camera as keys |
| Ctrl+Enter | register the current view as a camera key |
| Delete | delete the selected bone's key at this frame |
| Ctrl+Z / Ctrl+Y | undo / redo key edits |
| Ctrl+O | open models, motions, projects, music |
| Ctrl+S / Ctrl+Shift+S | save project (.pmm) / save as |
| Ctrl+E | export video |
| Ctrl+C / Ctrl+V | copy / paste the pose (selected bone, or the whole model) |
| Ctrl+Shift+V | paste mirrored (left <-> right) |
| Ctrl+R / Ctrl+Shift+R | reset the selected bone / the whole pose |
| PgUp / PgDn | previous / next key of the model or camera |
| Num 1 / 3 / 7 | front / right side / top view (Ctrl: back / left / bottom) |
| Esc | deselect |
| Ctrl+Q | quit |
| C | VMD camera on/off |
| R | reset view |
| P / E / G / H / L | physics / edges / ground shadow / grid / loop |
| I / O | loop range start / end at this frame |
| F12 | save the 3D view as a PNG |
| F11 | fullscreen |
| F3 | performance overlay |

Timeline: every keyed bone and morph has its own row. Click a key to select it
and jump to it, drag selected keys to move them, Ctrl/Shift+click to add to the
selection, drag on empty space to box-select, Delete to remove. Right or middle
drag scrolls, Ctrl+wheel (or the wheel over the frame ruler) zooms. Keys on the
model's row stand for every key of the model at that frame.

Curve panel: shows the interpolation curve of the selected bone's (or the
camera's) key at the current frame, the curve of the segment that ends there.
Drag the red / blue handles, type the values or use a preset.

Pose and camera changes that are not registered are dropped when the frame
changes, as in MikuMikuDance. Model and camera motions can still be saved as
VMD from the File menu. The panel layout is kept in
`~/.local/share/FuwaFuwaDance/fuwafuwadance/imgui.ini`.

## Rendering a still frame

```sh
fuwafuwadance model.pmx motion.vmd --snapshot out.png --at 300 --size 1280x720 [--free-camera]
```

Physics is simulated from frame 0 up to the requested frame. `--ui-snapshot
out.png` renders the whole editor window instead.

## Batch use

```sh
fuwafuwadance model.pmx motion.vmd camera.vmd music.wav --save-pmm scene.pmm
fuwafuwadance scene.pmm --export dance.mp4 [--size 1920x1080] [--fps 60] [--range 0:900] [--no-music]
```

## Performance

View > Quality picks how the 3D view is rendered: Low (no MSAA, 75 % render
scale, 1024 self-shadow map) for weak or older GPUs, Medium (2x MSAA, 2048),
High (4x MSAA, 4096, the MikuMikuDance look), or single settings. Snapshots
and video export always render at full quality. "Skin models on the GPU"
(on by default) skins in a shader instead of on the CPU; turn it off if a
driver draws models wrongly. With "Power saving when
idle" (on by default) the app stops redrawing when nothing plays and there is
no input (after giving physics 5 s to settle), and draws nothing while the
window is minimized. F3 shows where the frame time goes (CPU per section, GPU
time of the 3D view, draw calls, triangles, vertex upload).

## Logs (crashes and freezes)

Every interactive run writes a log to
`~/.local/share/FuwaFuwaDance/fuwafuwadance/logs/` (Help > Open log
folder; the newest 20 are kept): what was loaded and how long it took,
everything printed to stderr, a stack trace if the app crashes, and a report
whenever the window stops responding for 2 s or more (what it was doing and
where the main thread was stuck, repeated every 5 s while it lasts). After a
crash or a forced close the next start says so and names the log. Set
`FFD_NO_LOG=1` to turn logging off.

## Notes

- Motions bind to bones and morphs by their Japanese (CP932) names, exactly
  like MikuMikuDance. Models ripped from games often use English/Unity bone
  names (`Hip`, `Spine`, ...); standard motions do not move them here or in MMD.
- Old projects in format 0001 (MikuMikuDance before 7.40) are not read yet.
- Dear ImGui (`third_party/imgui`, MIT) and stb_image (`third_party/stb`,
  public domain / MIT) are bundled.
- Shared toon textures: see "Toon textures" above.

## Credits and license

MIT licensed (see `LICENSE`). Based on
[MikuDanceStudio](https://github.com/jstzwj/MikuDanceStudio) (MIT, its
contributors); follows the behavior of
[MikuMikuDance](https://learnmmd.com/downloads/) by Yu Higuchi, none of whose
files are distributed here. Third-party components and their licenses are
listed in [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
