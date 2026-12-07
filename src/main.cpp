// FuwaFuwaDance for Linux - native editor / player.
//
//   fuwafuwadance [model.pmx|pmd] [stage.x] [motion.vmd] [camera.vmd] [project.pmm] [music]
//
// Files can also be dropped onto the window or opened with Ctrl+O.
#include <SDL3/SDL.h>
#include <epoxy/gl.h>

#include <csignal>
#include <cstdio>
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"

#include "app.hpp"
#include "theme.hpp"
#include "diag.hpp"
#include "perf.hpp"
#include "pmm.hpp"
#include "fs.hpp"
#include "gl.hpp"
#include "process.hpp"
#include "raii.hpp"
#include "ui.hpp"

using namespace mds;

namespace {

// Test helper: FFD_UI_SCRIPT="t move x y; t down b; t up b; t key NAME; ..."
// replays input at UI frame t during --ui-snapshot (buttons 1 left, 2
// middle, 3 right; keys: delete, return, x, ctrl+... not supported).
struct ScriptEvent {
    int frame;
    std::string op;
    float a = 0, b = 0;
    std::string key;
};

std::vector<ScriptEvent> ParseScript(const char* text) {
    std::vector<ScriptEvent> out;
    if (!text)
        return out;
    std::string s(text);
    std::size_t pos = 0;
    while (pos < s.size()) {
        std::size_t end = s.find(';', pos);
        if (end == std::string::npos)
            end = s.size();
        const std::string item = s.substr(pos, end - pos);
        pos = end + 1;
        ScriptEvent e;
        char op[16] = {}, key[32] = {};
        if (std::sscanf(item.c_str(), " %d %15s", &e.frame, op) != 2)
            continue;
        e.op = op;
        if (e.op == "move")
            std::sscanf(item.c_str(), " %*d %*s %f %f", &e.a, &e.b);
        else if (e.op == "down" || e.op == "up")
            std::sscanf(item.c_str(), " %*d %*s %f", &e.a);
        else if (e.op == "key")
            std::sscanf(item.c_str(), " %*d %*s %31s", key);
        e.key = key;
        out.push_back(e);
    }
    return out;
}

void PushScriptEvent(SDL_Window* window, const ScriptEvent& e, float& mx, float& my) {
    SDL_Event ev{};
    const SDL_WindowID id = SDL_GetWindowID(window);
    if (e.op == "move") {
        ev.type = SDL_EVENT_MOUSE_MOTION;
        ev.motion.windowID = id;
        ev.motion.xrel = e.a - mx;
        ev.motion.yrel = e.b - my;
        ev.motion.x = mx = e.a;
        ev.motion.y = my = e.b;
    } else if (e.op == "down" || e.op == "up") {
        ev.type = e.op == "down" ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
        ev.button.windowID = id;
        ev.button.button = static_cast<Uint8>(e.a);
        ev.button.down = e.op == "down";
        ev.button.clicks = 1;
        ev.button.x = mx;
        ev.button.y = my;
    } else if (e.op == "key") {
        SDL_Keycode k = SDLK_UNKNOWN;
        SDL_Scancode sc = SDL_SCANCODE_UNKNOWN;
        std::string name = e.key;
        const bool ctrl = name.rfind("ctrl+", 0) == 0;
        if (ctrl)
            name = name.substr(5);
        if (name.size() == 1 && name[0] >= 'a' && name[0] <= 'z') {
            k = static_cast<SDL_Keycode>(SDLK_A + (name[0] - 'a'));
            sc = static_cast<SDL_Scancode>(SDL_SCANCODE_A + (name[0] - 'a'));
        } else if (name == "delete") { k = SDLK_DELETE; sc = SDL_SCANCODE_DELETE; }
        else if (name == "return") { k = SDLK_RETURN; sc = SDL_SCANCODE_RETURN; }
        else if (name == "space") { k = SDLK_SPACE; sc = SDL_SCANCODE_SPACE; }
        else if (name == "escape") { k = SDLK_ESCAPE; sc = SDL_SCANCODE_ESCAPE; }
        else if (name == "f12") { k = SDLK_F12; sc = SDL_SCANCODE_F12; }
        auto push = [&](SDL_Keycode key, SDL_Scancode code, bool down, SDL_Keymod mod) {
            SDL_Event kev{};
            kev.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
            kev.key.windowID = id;
            kev.key.key = key;
            kev.key.scancode = code;
            kev.key.mod = mod;
            kev.key.down = down;
            SDL_PushEvent(&kev);
        };
        const SDL_Keymod mod = ctrl ? SDL_KMOD_LCTRL : SDL_KMOD_NONE;
        if (ctrl)
            push(SDLK_LCTRL, SDL_SCANCODE_LCTRL, true, mod);
        push(k, sc, true, mod);
        push(k, sc, false, mod);
        if (ctrl)
            push(SDLK_LCTRL, SDL_SCANCODE_LCTRL, false, SDL_KMOD_NONE);
        return;
    }
    SDL_PushEvent(&ev);
}

// This program was called MikuDanceStudio before 0.1.0: carry its layout and
// quality settings over once, renaming the settings section.
static void MigrateOldSettings(const std::string& iniPath) {
    std::error_code ec;
    if (std::filesystem::exists(iniPath, ec))
        return;
    std::string dataHome;
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && data[0])
        dataHome = data;
    else if (const char* home = std::getenv("HOME"))
        dataHome = std::string(home) + "/.local/share";
    else
        return;
    std::FILE* in = std::fopen((dataHome + "/MikuDanceStudio/mikudancestudio/imgui.ini").c_str(), "rb");
    if (!in)
        return;
    std::string text;
    char buf[4096];
    for (size_t n; (n = std::fread(buf, 1, sizeof buf, in)) > 0;)
        text.append(buf, n);
    std::fclose(in);
    const std::string from = "[MikuDanceStudio]", to = "[FuwaFuwaDance]";
    for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size())
        text.replace(at, from.size(), to);
    if (std::FILE* out = std::fopen(iniPath.c_str(), "wb")) {
        std::fwrite(text.data(), 1, text.size(), out);
        std::fclose(out);
    }
}

const char* kUsage =
    "usage: fuwafuwadance [files...]\n"
    "       fuwafuwadance files... --snapshot out.png [--at FRAME] [--size WxH] [--free-camera]\n"
    "       fuwafuwadance files... --ui-snapshot out.png [--size WxH]\n"
    "       fuwafuwadance files... --save-pmm project.pmm\n"
    "       fuwafuwadance files... --export video.mp4 [--size WxH] [--fps 30|60] [--range START:END]\n"
    "                                [--free-camera] [--no-music]\n"
    "Any mode: --physics bullet275|bullet3 (rigid-body engine; default: the saved choice, else 2.75)\n\n"
    "Opens PMX/PMD models, .x/.vac accessories, VMD motions, PMM projects and music files.\n"
    "Press F1 in the window for the controls.";

// Offscreen colour + depth target for snapshots; frees itself.
struct Target {
    gl::Framebuffer fbo;
    gl::Renderbuffer color, depth;
    int w = 0, h = 0;

    bool Create(int width, int height) {
        w = width;
        h = height;
        fbo = gl::Framebuffer::Create();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        color = gl::Renderbuffer::Create();
        glBindRenderbuffer(GL_RENDERBUFFER, color);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color);
        depth = gl::Renderbuffer::Create();
        glBindRenderbuffer(GL_RENDERBUFFER, depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
        return glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    int Save(const std::string& out) const {
        std::vector<unsigned char> pixels(static_cast<std::size_t>(w) * h * 3);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
        const std::string ppm = out + ".ppm";
        {
            const UniqueFile f(std::fopen(ppm.c_str(), "wb"));
            if (!f)
                return 1;
            std::fprintf(f.get(), "P6\n%d %d\n255\n", w, h);
            for (int y = h - 1; y >= 0; --y)
                std::fwrite(pixels.data() + static_cast<std::size_t>(y) * w * 3, 1,
                            static_cast<std::size_t>(w) * 3, f.get());
        } // closed (and flushed) before ffmpeg reads it
        std::string error;
        ChildProcess ffmpeg = Spawn({"ffmpeg", "-nostdin", "-v", "error", "-y", "-i", ppm, out}, -1, -1, -1, &error);
        const bool ok = ffmpeg.Running() && ExitedWith(ffmpeg.Wait(), 0);
        std::error_code ec;
        std::filesystem::remove(ppm, ec);
        if (!ok) {
            std::fprintf(stderr, "snapshot: ffmpeg failed %s\n", error.c_str());
            return 1;
        }
        std::printf("snapshot: %s\n", out.c_str());
        return 0;
    }
};

// The interactive 3D view: the scene is rendered into its own buffers at
// the quality settings (MSAA samples, render scale), then copied into the
// viewport rectangle of the window.  The window itself has no MSAA, so
// these can change while the app runs.
class ViewportTarget {
public:
    // Renders into rect (x, y, w, h) of the framebuffer `dst`.
    void Render(App& app, GLuint dst, int x, int y, int w, int h, int msaa, float scale, int shadowMapSize) {
        scale = std::clamp(scale, 0.25f, 1.0f);
        const int rw = std::max(1, static_cast<int>(std::lround(w * scale)));
        const int rh = std::max(1, static_cast<int>(std::lround(h * scale)));
        GLint maxSamples = 0;
        glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
        const int samples = std::clamp(msaa, 0, static_cast<int>(maxSamples));
        if (!Ensure(rw, rh, samples))
            return;
        glBindFramebuffer(GL_FRAMEBUFFER, samples > 0 ? msFbo_ : fbo_);
        RenderScene(app, 0, 0, rw, rh, static_cast<float>(rw) / static_cast<float>(w), shadowMapSize);
        glDisable(GL_SCISSOR_TEST);
        if (samples > 0) { // resolve
            glBindFramebuffer(GL_READ_FRAMEBUFFER, msFbo_);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo_);
            glBlitFramebuffer(0, 0, rw, rh, 0, 0, rw, rh, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        }
        glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo_);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst);
        glBlitFramebuffer(0, 0, rw, rh, x, y, x + w, y + h, GL_COLOR_BUFFER_BIT,
                          rw == w && rh == h ? GL_NEAREST : GL_LINEAR);
        glBindFramebuffer(GL_FRAMEBUFFER, dst);
        perf::Report& info = perf::Info();
        info.renderW = rw;
        info.renderH = rh;
        info.msaa = samples;
    }

private:
    bool Ensure(int w, int h, int samples) {
        if (w == w_ && h == h_ && samples == samples_)
            return ok_;
        w_ = w;
        h_ = h;
        samples_ = samples;
        msFbo_.reset();
        msColor_.reset();
        msDepth_.reset();
        fbo_.reset();
        color_.reset();
        depth_.reset();
        ok_ = true;
        if (samples > 0) {
            msFbo_ = gl::Framebuffer::Create();
            glBindFramebuffer(GL_FRAMEBUFFER, msFbo_);
            msColor_ = gl::Renderbuffer::Create();
            glBindRenderbuffer(GL_RENDERBUFFER, msColor_);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, msColor_);
            msDepth_ = gl::Renderbuffer::Create();
            glBindRenderbuffer(GL_RENDERBUFFER, msDepth_);
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, msDepth_);
            ok_ = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        }
        fbo_ = gl::Framebuffer::Create();
        glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
        color_ = gl::Renderbuffer::Create();
        glBindRenderbuffer(GL_RENDERBUFFER, color_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_);
        if (samples == 0) { // rendered into directly
            depth_ = gl::Renderbuffer::Create();
            glBindRenderbuffer(GL_RENDERBUFFER, depth_);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth_);
        }
        ok_ = ok_ && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
        if (!ok_)
            diag::Write("viewport render target %dx%d (%d samples) is not usable", w, h, samples);
        return ok_;
    }

    gl::Framebuffer msFbo_;
    gl::Renderbuffer msColor_, msDepth_;
    gl::Framebuffer fbo_; // render target without MSAA, resolve target with it
    gl::Renderbuffer color_, depth_;
    int w_ = 0, h_ = 0, samples_ = -1;
    bool ok_ = false;
};

// File > Save image (F12): the 3D view without the editor overlays, at the
// view's size, rendered at twice the size and averaged down (smooth edges
// whatever the quality setting).  Written with SDL_SavePNG.
bool SaveViewImage(App& app, int w, int h, std::string* error) {
    const int ss = std::max(w, h) * 2 <= 8192 ? 2 : 1;
    Target t;
    if (!t.Create(w * ss, h * ss)) {
        *error = "framebuffer incomplete";
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    RenderScene(app, 0, 0, w * ss, h * ss, static_cast<float>(ss), app.options.shadowMapSize);
    std::vector<unsigned char> big(static_cast<std::size_t>(w) * ss * h * ss * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w * ss, h * ss, GL_RGBA, GL_UNSIGNED_BYTE, big.data());
    SDL_Surface* surface = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!surface) {
        *error = SDL_GetError();
        return false;
    }
    const std::size_t bigRow = static_cast<std::size_t>(w) * ss * 4;
    for (int y = 0; y < h; ++y) {
        auto* out = static_cast<unsigned char*>(surface->pixels) + static_cast<std::size_t>(y) * surface->pitch;
        const int srcY = (h - 1 - y) * ss; // GL rows are bottom-up
        for (int x = 0; x < w; ++x) {
            for (int c = 0; c < 3; ++c) {
                int sum = 0;
                for (int dy = 0; dy < ss; ++dy)
                    for (int dx = 0; dx < ss; ++dx)
                        sum += big[static_cast<std::size_t>(srcY + dy) * bigRow +
                                   static_cast<std::size_t>(x * ss + dx) * 4 + static_cast<std::size_t>(c)];
                out[x * 4 + c] = static_cast<unsigned char>(sum / (ss * ss));
            }
            out[x * 4 + 3] = 255;
        }
    }
    const bool ok = SDL_SavePNG(surface, app.saveImagePath.c_str());
    if (!ok)
        *error = SDL_GetError();
    SDL_DestroySurface(surface);
    return ok;
}

// GPU time of the scene, read a few frames late so the CPU never waits.
class GpuTimer {
public:
    void Begin() {
        if (!queries_[0]) {
            for (auto& q : queries_)
                q = gl::Query::Create();
        }
        glBeginQuery(GL_TIME_ELAPSED, queries_[next_]);
    }
    void End() {
        glEndQuery(GL_TIME_ELAPSED);
        pending_[next_] = true;
        next_ = (next_ + 1) % kCount;
    }
    // Milliseconds of the oldest finished measurement, -1 if none is ready.
    double Read() {
        const int i = next_; // the oldest slot
        if (!pending_[i])
            return -1;
        GLint ready = 0;
        glGetQueryObjectiv(queries_[i], GL_QUERY_RESULT_AVAILABLE, &ready);
        if (!ready)
            return -1;
        GLuint64 ns = 0;
        glGetQueryObjectui64v(queries_[i], GL_QUERY_RESULT, &ns);
        pending_[i] = false;
        return static_cast<double>(ns) * 1e-6;
    }

private:
    static constexpr int kCount = 4;
    gl::Query queries_[kCount];
    bool pending_[kCount] = {};
    int next_ = 0;
};

// SDL_Init / SDL_Quit.
class SdlSession {
public:
    explicit SdlSession(SDL_InitFlags flags) : ok_(SDL_Init(flags)) {}
    ~SdlSession() { SDL_Quit(); }
    SdlSession(const SdlSession&) = delete;
    SdlSession& operator=(const SdlSession&) = delete;
    explicit operator bool() const { return ok_; }

private:
    bool ok_;
};

using WindowPtr = std::unique_ptr<SDL_Window, FreeWith<SDL_DestroyWindow>>;
using GlContextPtr = std::unique_ptr<SDL_GLContextState, FreeWith<SDL_GL_DestroyContext>>;

// The Dear ImGui context and, once initialised, its SDL3 / OpenGL backends.
// Must be destroyed while the GL context is alive.
class ImGuiSession {
public:
    ImGuiSession() {
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
    }
    ~ImGuiSession() {
        if (backends_) {
            ImGui_ImplOpenGL3_Shutdown();
            ImGui_ImplSDL3_Shutdown();
        }
        ImGui::DestroyContext();
    }
    ImGuiSession(const ImGuiSession&) = delete;
    ImGuiSession& operator=(const ImGuiSession&) = delete;

    void InitBackends(SDL_Window* window, SDL_GLContext gl) {
        ImGui_ImplSDL3_InitForOpenGL(window, gl);
        ImGui_ImplOpenGL3_Init("#version 330");
        backends_ = true;
    }

private:
    bool backends_ = false;
};

// Renders `frame` (simulating physics from frame 0) into a PNG.
int Snapshot(App& app, const std::string& out, double frame, int w, int h) {
    Target t;
    if (!t.Create(w, h)) {
        std::fprintf(stderr, "snapshot framebuffer incomplete\n");
        return 1;
    }
    Seek(app, 0);
    const double step = 1.0 / 60.0;
    for (double f = 0; f < frame; f += step * kFps) {
        app.frame = f;
        for (auto& m : app.models)
            m->Update(static_cast<float>(f), static_cast<float>(step), app.physics);
    }
    app.frame = frame;
    for (auto& m : app.models)
        m->Update(static_cast<float>(frame), static_cast<float>(step), app.physics);
    RenderScene(app, 0, 0, w, h);
    return t.Save(out);
}

void LoadFonts(float scale) {
    ImGuiIO& io = ImGui::GetIO();
    static const char* kFonts[] = {
        "/usr/share/fonts/noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/google-noto-cjk/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/noto-cjk/NotoSansCJKjp-Regular.otf",
        "/usr/share/fonts/wenquanyi/wqy-zenhei/wqy-zenhei.ttc",
        "/usr/share/fonts/TTF/wqy-zenhei.ttc",
    };
    for (const char* path : kFonts) {
        if (SDL_GetPathInfo(path, nullptr)) {
            ImFontConfig cfg;
            cfg.FontNo = 0;
            if (io.Fonts->AddFontFromFileTTF(path, theme::kFontBody, &cfg))
                break;
        }
    }
    if (io.Fonts->Fonts.empty())
        io.Fonts->AddFontDefault();
    ImGuiStyle& style = ImGui::GetStyle();
    style.FontSizeBase = theme::kFontBody;
    style.FontScaleDpi = scale; // the meta size (PushFont(nullptr, 13)) scales too
}

void Style() {
    using namespace theme;
    ImGui::StyleColorsDark();
    ImGuiStyle& s = ImGui::GetStyle();
    // Spacing on a 4 px grid; buttons and fields are 24 px tall.
    s.WindowPadding = ImVec2(12, 8);
    s.FramePadding = ImVec2(8, 4);
    s.ItemSpacing = ImVec2(8, 4);
    s.ItemInnerSpacing = ImVec2(4, 4);
    s.CellPadding = ImVec2(4, 2);
    s.IndentSpacing = 16;
    s.ScrollbarSize = 12;
    s.ScrollbarPadding = 2;
    s.GrabMinSize = 12;
    s.SeparatorTextPadding = ImVec2(0, 4);
    s.SeparatorTextBorderSize = 1;
    // Radius by size: grabs 4, controls 6, popups and children 8.
    s.WindowRounding = 0;
    s.ChildRounding = 8;
    s.PopupRounding = 8;
    s.FrameRounding = 6;
    s.GrabRounding = 4;
    s.TabRounding = 6;
    s.ScrollbarRounding = 6;
    s.MenuItemRounding = 4;
    // Hairlines instead of shadows.
    s.WindowBorderSize = 1;
    s.ChildBorderSize = 1;
    s.PopupBorderSize = 1;
    s.FrameBorderSize = 0;
    s.TabBorderSize = 0;
    s.TabBarBorderSize = 1;
    s.TabBarOverlineSize = 2;
    s.DockingSeparatorSize = 2;

    ImVec4* c = s.Colors;
    const auto set = [c](ImGuiCol slot, ImU32 color) { c[slot] = Vec(color); };
    set(ImGuiCol_Text, kText);
    set(ImGuiCol_TextDisabled, kMuted);
    set(ImGuiCol_WindowBg, kPanel);
    set(ImGuiCol_ChildBg, Rgb(0, 0, 0, 0));
    set(ImGuiCol_PopupBg, kField);
    set(ImGuiCol_Border, kLine);
    set(ImGuiCol_BorderShadow, Rgb(0, 0, 0, 0));
    set(ImGuiCol_FrameBg, kField);
    set(ImGuiCol_FrameBgHovered, kRaised);
    set(ImGuiCol_FrameBgActive, kHover);
    set(ImGuiCol_TitleBg, kDeep);
    set(ImGuiCol_TitleBgActive, kDeep);
    set(ImGuiCol_TitleBgCollapsed, kDeep);
    set(ImGuiCol_MenuBarBg, kDeep);
    set(ImGuiCol_ScrollbarBg, Rgb(0, 0, 0, 0));
    set(ImGuiCol_ScrollbarGrab, kHover);
    set(ImGuiCol_ScrollbarGrabHovered, kPressed);
    set(ImGuiCol_ScrollbarGrabActive, Rgb(66, 66, 74));
    set(ImGuiCol_CheckMark, kText);
    set(ImGuiCol_SliderGrab, Rgb(92, 92, 102));
    set(ImGuiCol_SliderGrabActive, kAccent);
    set(ImGuiCol_Button, kRaised);
    set(ImGuiCol_ButtonHovered, kHover);
    set(ImGuiCol_ButtonActive, kPressed);
    set(ImGuiCol_Header, kRaised);
    set(ImGuiCol_HeaderHovered, kHover);
    set(ImGuiCol_HeaderActive, kPressed);
    set(ImGuiCol_Separator, kLine);
    set(ImGuiCol_SeparatorHovered, kPressed);
    set(ImGuiCol_SeparatorActive, kAccent);
    set(ImGuiCol_ResizeGrip, Rgb(0, 0, 0, 0));
    set(ImGuiCol_ResizeGripHovered, kPressed);
    set(ImGuiCol_ResizeGripActive, kAccent);
    set(ImGuiCol_InputTextCursor, kText);
    set(ImGuiCol_Tab, kDeep);
    set(ImGuiCol_TabHovered, kHover);
    set(ImGuiCol_TabSelected, kPanel);
    set(ImGuiCol_TabSelectedOverline, kAccent);
    set(ImGuiCol_TabDimmed, kDeep);
    set(ImGuiCol_TabDimmedSelected, kPanel);
    set(ImGuiCol_TabDimmedSelectedOverline, Rgb(0, 0, 0, 0));
    set(ImGuiCol_DockingPreview, Rgb(255, 111, 145, 70));
    set(ImGuiCol_DockingEmptyBg, kDeep);
    set(ImGuiCol_TableHeaderBg, kField);
    set(ImGuiCol_TableBorderStrong, kLine);
    set(ImGuiCol_TableBorderLight, kGrid);
    set(ImGuiCol_TableRowBg, Rgb(0, 0, 0, 0));
    set(ImGuiCol_TableRowBgAlt, Rgb(236, 236, 240, 6));
    set(ImGuiCol_TextLink, kAccent);
    set(ImGuiCol_TextSelectedBg, Rgb(255, 111, 145, 70));
    set(ImGuiCol_TreeLines, kLine);
    set(ImGuiCol_DragDropTarget, kAccent);
    set(ImGuiCol_NavCursor, kAccent);
    set(ImGuiCol_NavWindowingDimBg, Rgb(0, 0, 0, 120));
    set(ImGuiCol_ModalWindowDimBg, Rgb(0, 0, 0, 120));
}

} // namespace

int main(int argc, char** argv) {
    std::vector<std::string> files;
    std::string snapshotPath, uiSnapshotPath, selectBone;
    double snapshotFrame = 0;
    int snapshotW = 1280, snapshotH = 720;
    bool freeCam = false, noSelfShadow = false, noMusic = false;
    std::string savePmmPath, exportPath;
    int exportFps = 30, rangeStart = 0, rangeEnd = -1;
    bool sizeGiven = false;
    bool physicsFromCli = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--snapshot" && i + 1 < argc)
            snapshotPath = argv[++i];
        else if (a == "--ui-snapshot" && i + 1 < argc)
            uiSnapshotPath = argv[++i];
        else if (a == "--at" && i + 1 < argc)
            snapshotFrame = std::atof(argv[++i]);
        else if (a == "--size" && i + 1 < argc)
            sizeGiven = std::sscanf(argv[++i], "%dx%d", &snapshotW, &snapshotH) == 2;
        else if (a == "--save-pmm" && i + 1 < argc)
            savePmmPath = argv[++i];
        else if (a == "--export" && i + 1 < argc)
            exportPath = argv[++i];
        else if (a == "--fps" && i + 1 < argc)
            exportFps = std::atoi(argv[++i]);
        else if (a == "--range" && i + 1 < argc)
            std::sscanf(argv[++i], "%d:%d", &rangeStart, &rangeEnd);
        else if (a == "--no-music")
            noMusic = true;
        else if (a == "--free-camera")
            freeCam = true;
        else if (a == "--select-bone" && i + 1 < argc)
            selectBone = argv[++i];
        else if (a == "--no-self-shadow")
            noSelfShadow = true;
        else if (a == "--physics" && i + 1 < argc) {
            PhysicsEngine e;
            if (!ParsePhysicsEngine(argv[++i], e)) {
                std::fprintf(stderr, "--physics: use bullet275 or bullet3\n");
                return 2;
            }
            SetCurrentPhysicsEngine(e);
            physicsFromCli = true;
        }
        else if (a == "--version") {
            std::printf("fuwafuwadance %s\n", FFD_VERSION);
            return 0;
        } else if (a == "-h" || a == "--help") {
            std::printf("%s\n", kUsage);
            return 0;
        } else
            files.push_back(a);
    }
    const bool batch = !savePmmPath.empty() || !exportPath.empty();
    const bool offscreen = !snapshotPath.empty() || !uiSnapshotPath.empty() || batch;

    // Owners below are destroyed in reverse order: the App (renderer, GL
    // objects, audio) before the GL context, the window, then SDL_Quit.
    // Interactive runs keep a session log with crash and hang reports.
    std::optional<diag::Session> logSession;
    if ((!offscreen || std::getenv("FFD_LOG")) && !std::getenv("FFD_NO_LOG"))
        logSession.emplace(argc, argv);
    const SdlSession sdl(SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    if (!sdl) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    // No MSAA on the window: the 3D view has its own buffers (ViewportTarget).
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);

    const int winW = uiSnapshotPath.empty() ? 1600 : snapshotW;
    const int winH = uiSnapshotPath.empty() ? 900 : snapshotH;
    const SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                  SDL_WINDOW_HIGH_PIXEL_DENSITY | (offscreen ? SDL_WINDOW_HIDDEN : 0);
    WindowPtr window(SDL_CreateWindow("FuwaFuwaDance", winW, winH, flags));
    if (!window) {
        std::fprintf(stderr, "window creation failed: %s\n", SDL_GetError());
        return 1;
    }
    const GlContextPtr gl(SDL_GL_CreateContext(window.get()));
    if (!gl) {
        std::fprintf(stderr, "OpenGL 3.3 context failed: %s\n", SDL_GetError());
        return 1;
    }
    SDL_GL_MakeCurrent(window.get(), gl.get());
    SDL_GL_SetSwapInterval(1);
    if (diag::Active()) {
        diag::Write("video driver: %s; OpenGL %s; %s (%s)", SDL_GetCurrentVideoDriver(),
                    reinterpret_cast<const char*>(glGetString(GL_VERSION)),
                    reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
                    reinterpret_cast<const char*>(glGetString(GL_VENDOR)));
        if (const char* driver = SDL_GetCurrentAudioDriver())
            diag::Write("audio driver: %s", driver);
    }

    const auto appOwner = std::make_unique<App>(); // after the context: destroyed before it
    App& app = *appOwner;
    app.window = window.get();
    app.savedPhysicsEngine = CurrentPhysicsEngine();
    app.physicsEngineFromCli = physicsFromCli;

    int exitCode = 0;
    try {
        app.renderer = std::make_unique<Renderer>();
        if (const char* s = std::getenv("FFD_SKINNING")) // test helper: cpu, gpu
            app.quality.gpuSkinning = s[0] != 'c';
        ApplySkinningMode(app);
        for (const auto& f : files)
            LoadFile(app, f, false);
        if (freeCam)
            app.motionCamera = false;
        if (const char* fit = std::getenv("FFD_CAMERA_FIT")) { // test helper: auto or a scale
            AutoCameraFit(app, app.cameraFit, app.models.empty() ? -1 : 0);
            if (std::strcmp(fit, "auto") != 0)
                app.cameraFit.scale = static_cast<float>(std::atof(fit));
            std::printf("camera fit: model head %.2f, camera head %.2f, scale %.2f\n", app.cameraFit.modelHead,
                        app.cameraFit.cameraHead, app.cameraFit.scale);
            ApplyCameraFit(app);
        }
        if (noSelfShadow)
            app.options.selfShadow = false;

        if (batch) {
            if (!savePmmPath.empty()) {
                std::vector<std::string> warnings;
                SavePMM(app, savePmmPath, &warnings);
                for (const auto& w : warnings)
                    std::fprintf(stderr, "warning: %s\n", w.c_str());
                std::printf("saved %s\n", savePmmPath.c_str());
            }
            if (!exportPath.empty()) {
                VideoExportSettings s;
                s.path = exportPath;
                if (sizeGiven) {
                    s.width = snapshotW;
                    s.height = snapshotH;
                }
                s.fps = exportFps;
                s.startFrame = rangeStart;
                s.endFrame = rangeEnd >= 0 ? rangeEnd : static_cast<int>(std::ceil(LastFrame(app)));
                s.audio = !noMusic;
                VideoExporter exporter;
                std::string error;
                if (!exporter.Start(app, s, &error))
                    throw std::runtime_error("export: " + error);
                const double t0 = NowSeconds();
                while (exporter.Step(app, 1.0))
                    std::printf("\rexport %d / %d", exporter.FramesDone(), exporter.FrameCount()), std::fflush(stdout);
                std::printf("\n");
                if (!exporter.Succeeded())
                    throw std::runtime_error("export: " + exporter.Error());
                std::printf("exported %s (%d frames, %.1f s)\n", exporter.Settings().path.c_str(),
                            exporter.FrameCount(), NowSeconds() - t0);
            }
        } else if (!snapshotPath.empty()) {
            exitCode = Snapshot(app, snapshotPath, snapshotFrame, snapshotW, snapshotH);
        } else {
            ImGuiSession imgui; // shut down when this block is left, on any path
            ImGuiIO& io = ImGui::GetIO();
            io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
            // keep the layout in the user's config dir
            static std::string iniPath;
            if (const std::unique_ptr<char, FreeWith<SDL_free>> pref{
                    SDL_GetPrefPath("FuwaFuwaDance", "fuwafuwadance")}) {
                iniPath = std::string(pref.get()) + "imgui.ini";
                io.IniFilename = offscreen ? nullptr : iniPath.c_str();
                if (!offscreen)
                    MigrateOldSettings(iniPath);
            }
            RegisterSettings(app); // quality / power settings live in imgui.ini
            if (const char* q = std::getenv("FFD_QUALITY")) // test helper: low, medium, high
                ApplyQualityPreset(app.quality, q[0] == 'l' ? QualitySettings::Low
                                                : q[0] == 'm' ? QualitySettings::Medium
                                                              : QualitySettings::High);
            if (std::getenv("FFD_PERF")) // test helper: overlay on
                app.showPerf = true;
            const float scale = SDL_GetDisplayContentScale(SDL_GetDisplayForWindow(app.window));
            Style();
            if (scale > 1.0f)
                ImGui::GetStyle().ScaleAllSizes(scale);
            LoadFonts(scale > 0 ? scale : 1.0f);
            imgui.InitBackends(window.get(), gl.get());

            Target uiTarget;
            if (!uiSnapshotPath.empty() && !uiTarget.Create(snapshotW, snapshotH))
                throw std::runtime_error("ui snapshot framebuffer incomplete");

            bool hasMotion = !app.cameraMotion.camera.empty();
            for (const auto& m : app.models)
                hasMotion = hasMotion || m->HasMotion();
            if ((hasMotion || app.audio.Loaded()) && uiSnapshotPath.empty())
                SetPlaying(app, true);
            if (!uiSnapshotPath.empty() && snapshotFrame > 0)
                Seek(app, snapshotFrame);
            if (ModelInstance* m = app.SelectedModel()) {
                app.selectedBone = -1;
                const auto& bones = m->GetModel().bones;
                for (std::size_t i = 0; i < bones.size(); ++i) {
                    if (!selectBone.empty() && bones[i].name == selectBone)
                        app.selectedBone = static_cast<int>(i);
                }
            }

            const std::vector<ScriptEvent> script =
                uiSnapshotPath.empty() ? std::vector<ScriptEvent>{} : ParseScript(std::getenv("FFD_UI_SCRIPT"));
            int scriptEnd = 4;
            for (const auto& se : script)
                scriptEnd = std::max(scriptEnd, se.frame + 3);
            float scriptX = 0, scriptY = 0;
            double last = NowSeconds(), fpsTimer = 0;
            int frames = 0, loops = 0;
            if (!diag::PreviousUncleanLog().empty()) {
                diag::Write("previous session ended unexpectedly; its log: %s",
                            diag::PreviousUncleanLog().c_str());
                SetStatus(app, "The previous session crashed or was closed by force. Its log: " +
                                   diag::PreviousUncleanLog() + " (Help > Open log folder)");
            }
            ViewportTarget viewport;
            GpuTimer gpuTimer;
            double lastActivity = NowSeconds();
            while (!app.quit) {
                diag::Heartbeat();
                const double loopStart = perf::Now();
                // Power saving: while nothing plays, moves or gets input,
                // sleep until an event instead of redrawing at 60 fps.
                // Physics gets 5 s to settle (hair, skirts) after the last input
                // or after playback stops; a resting model keeps a tiny solver
                // wobble forever, so waiting for zero velocity would never end.
                const bool exporting = app.exporter && app.exporter->Active();
                if (app.playing || exporting)
                    lastActivity = NowSeconds();
                const double quiet = NowSeconds() - lastActivity;
                const bool physicsSettling = app.physics && !app.models.empty() && quiet < 5.0;
                const bool busy = !uiSnapshotPath.empty() || !app.quality.powerSaving || app.playing ||
                                  exporting || io.WantTextInput || quiet < 1.0 || physicsSettling;
                perf::Info().idle = !busy;
                if (!busy) {
                    diag::Phase("idle (power saving)");
                    const bool woke = SDL_WaitEventTimeout(nullptr, 500);
                    last = NowSeconds(); // no catch-up step after sleeping
                    if (!woke) {
                        ProcessQueues(app);
                        continue;
                    }
                }
                // Minimized or covered: keep time (music) but draw nothing.
                const SDL_WindowFlags winFlags = SDL_GetWindowFlags(app.window);
                const bool hidden = uiSnapshotPath.empty() &&
                                    (winFlags & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN));
                diag::Phase("events");
                std::optional<perf::Scope> eventsTimer(std::in_place, perf::Section::Events);
                for (const auto& se : script) {
                    if (se.frame == loops)
                        PushScriptEvent(app.window, se, scriptX, scriptY);
                }
                SDL_Event e;
                while (SDL_PollEvent(&e)) {
                    lastActivity = NowSeconds();
                    ImGui_ImplSDL3_ProcessEvent(&e);
                    if (e.type == SDL_EVENT_QUIT)
                        app.quit = true;
                    else if (e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
                             e.window.windowID == SDL_GetWindowID(app.window))
                        app.quit = true;
                    else if (e.type == SDL_EVENT_DROP_FILE && e.drop.data &&
                             !(app.exporter && app.exporter->Active()))
                        LoadFile(app, e.drop.data, true);
                }
                diag::Phase("open / save queue");
                ProcessQueues(app);
                static int debugFrame = 0; // test helpers for the log's hang / crash reports
                if (++debugFrame == 10) {
                    if (const char* s = std::getenv("FFD_DEBUG_STALL")) {
                        const diag::Activity stall("debug stall");
                        SDL_Delay(static_cast<Uint32>(std::atof(s) * 1000));
                    }
                    if (std::getenv("FFD_DEBUG_CRASH"))
                        std::raise(SIGSEGV);
                }

                eventsTimer.reset();
                const double now = NowSeconds();
                const double dt = now - last;
                last = now;
                if (hidden) {
                    if (exporting)
                        app.exporter->Step(app, 0.04);
                    else
                        Tick(app, dt);
                    SDL_Delay(10); // no vsync to pace us without swapping
                    continue;
                }

                ImGui_ImplOpenGL3_NewFrame();
                ImGui_ImplSDL3_NewFrame();
                if (!uiSnapshotPath.empty()) {
                    io.DisplaySize = ImVec2(static_cast<float>(snapshotW), static_cast<float>(snapshotH));
                    io.DisplayFramebufferScale = ImVec2(1, 1);
                }
                std::optional<perf::Scope> uiTimer(std::in_place, perf::Section::Ui);
                ImGui::NewFrame();
                diag::Phase("UI");
                DrawUI(app);
                uiTimer.reset();
                if (app.exporter && app.exporter->Active()) {
                    diag::Phase("video export");
                    app.exporter->Step(app, 0.04); // renders offscreen, keeps the UI alive
                } else {
                    diag::Phase("animation / physics");
                    Tick(app, dt);
                }
                uiTimer.emplace(perf::Section::Ui);
                ImGui::Render();
                uiTimer.reset();
                diag::Phase("render");

                int w = 0, h = 0;
                SDL_GetWindowSizeInPixels(app.window, &w, &h);
                if (!uiSnapshotPath.empty()) {
                    w = snapshotW;
                    h = snapshotH;
                    glBindFramebuffer(GL_FRAMEBUFFER, uiTarget.fbo);
                }
                const float sx = io.DisplaySize.x > 0 ? w / io.DisplaySize.x : 1.0f;
                const float sy = io.DisplaySize.y > 0 ? h / io.DisplaySize.y : 1.0f;
                glViewport(0, 0, w, h);
                glDisable(GL_SCISSOR_TEST);
                glClearColor(15 / 255.0f, 15 / 255.0f, 18 / 255.0f, 1.0f); // theme::kDeep
                glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
                const int vx = static_cast<int>(app.viewX * sx);
                const int vw = static_cast<int>(app.viewW * sx);
                const int vh = static_cast<int>(app.viewH * sy);
                const int vy = h - static_cast<int>(app.viewY * sy) - vh;
                if (vw > 0 && vh > 0) {
                    GLint dst = 0;
                    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dst);
                    // during an export the view uses its shadow size (no resizing back and forth)
                    const int shadow = exporting ? app.options.shadowMapSize : app.quality.shadowMapSize;
                    gpuTimer.Begin();
                    viewport.Render(app, static_cast<GLuint>(dst), vx, vy, vw, vh, app.quality.msaa,
                                    app.quality.renderScale, shadow);
                    gpuTimer.End();
                    if (!app.saveImagePath.empty()) {
                        std::string error;
                        if (SaveViewImage(app, std::max(vw, 1), std::max(vh, 1), &error))
                            SetStatus(app, "Saved image " + app.saveImagePath);
                        else
                            ShowError(app, "Cannot save the image: " + error);
                        app.saveImagePath.clear();
                        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(dst));
                        glViewport(0, 0, w, h);
                    }
                    perf::Info().shadowSize = app.renderer->ShadowMapSize();
                }
                std::optional<perf::Scope> presentTimer(std::in_place, perf::Section::Present);
                glViewport(0, 0, w, h);
                ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

                if (!uiSnapshotPath.empty()) {
                    // a few frames so the docking layout settles
                    if (std::getenv("FFD_DUMP_FRAME")) // test helper: the frame each UI frame
                        std::printf("frame %d %.2f %s cam %.2f %.2f %.2f d %.2f%s keys %zu\n", loops, app.frame,
                                    app.playing ? "playing" : "stopped", CurrentCamera(app).target.x,
                                    CurrentCamera(app).target.y, CurrentCamera(app).rotation.y,
                                    CurrentCamera(app).distance, app.cameraEdited ? " edited" : "",
                                    app.cameraMotion.camera.size());
                    if (const char* dump = std::getenv("FFD_DUMP_BONE")) {
                        // test helper: print a bone's screen position each frame
                        if (ModelInstance* m = app.SelectedModel()) {
                            const auto& bones = m->GetModel().bones;
                            for (std::size_t i = 0; i < bones.size(); ++i) {
                                if (bones[i].name != dump)
                                    continue;
                                const ViewCamera cam = CurrentCamera(app);
                                const glm::mat4 vpm = Renderer::ProjectionMatrix(cam, app.viewW / app.viewH) *
                                                      Renderer::ViewMatrix(cam);
                                const glm::vec4 c = vpm * glm::vec4(glm::vec3(m->Nodes()[i].global[3]), 1.0f);
                                std::printf("dump %d %.3f %.3f\n", loops,
                                            app.viewX + (c.x / c.w * 0.5f + 0.5f) * app.viewW,
                                            app.viewY + (0.5f - c.y / c.w * 0.5f) * app.viewH);
                            }
                        }
                    }
                    presentTimer.reset();
                    perf::EndFrame(perf::Now() - loopStart, gpuTimer.Read());
                    if (++loops >= scriptEnd) {
                        exitCode = uiTarget.Save(uiSnapshotPath);
                        break;
                    }
                    continue;
                }
                diag::Phase("present (swap buffers)");
                SDL_GL_SwapWindow(app.window);
                presentTimer.reset();
                perf::EndFrame(perf::Now() - loopStart, gpuTimer.Read());

                ++frames;
                fpsTimer += dt;
                if (fpsTimer >= 0.5) {
                    app.fps = frames / fpsTimer;
                    frames = 0;
                    fpsTimer = 0;
                }
            }
        }
    } catch (const std::exception& e) {
        ShowError(app, e.what());
        exitCode = 1;
    }

    return exitCode; // the owners above clean up in reverse order
}
