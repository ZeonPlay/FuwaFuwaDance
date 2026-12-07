# Third-party notices

FuwaFuwaDance is MIT licensed (see `LICENSE`). It includes or links
the following components, each under its own license.

| Component | Where | License |
|---|---|---|
| Bullet Physics 2.75 (Erwin Coumans) | `third_party/bullet275`, compiled in, unmodified | zlib, `third_party/bullet275/LICENSE.txt` |
| Bullet Physics 3.25 (Erwin Coumans) | `third_party/bullet3` (LinearMath, BulletCollision, BulletDynamics only), compiled in, unmodified | zlib, `third_party/bullet3/LICENSE.txt` |
| Dear ImGui (Omar Cornut) | `third_party/imgui`, compiled in | MIT, `third_party/imgui/LICENSE.txt` |
| stb_image (Sean Barrett) | `third_party/stb`, compiled in | public domain (Unlicense) or MIT, see the end of `stb_image.h` |
| SDL 3 (Sam Lantinga and contributors) | linked; compiled in statically in the .deb, .rpm, AppImage and tar.gz builds | zlib, installed as `licenses/SDL3.txt` in those builds |
| OpenGL Mathematics (GLM, G-Truc Creation) | header-only, compiled in | MIT (below) |
| libepoxy | linked dynamically | MIT |
| FFmpeg | run as a separate program when installed (music decoding, video export) | LGPL / GPL, not distributed with this program |

MikuMikuDance (Yu Higuchi) is the program whose behavior this project follows.
None of its files are distributed here. The upstream Windows reconstruction,
[MikuDanceStudio](https://github.com/jstzwj/MikuDanceStudio), is MIT licensed
("Copyright (c) 2026 MikuDanceStudio contributors"), kept in `LICENSE`.

## OpenGL Mathematics (GLM)

```
Copyright (c) 2005 - G-Truc Creation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```
