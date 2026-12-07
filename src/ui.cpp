#include "ui.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>
#include <cstring>
#include <string>
#include <vector>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/constants.hpp>
#include <glm/gtc/quaternion.hpp>

#include "imgui.h"
#include "imgui_internal.h"

#include "app.hpp"
#include "theme.hpp"
#include "diag.hpp"
#include "fs.hpp"
#include "perf.hpp"

namespace mds {
namespace {

// The one filled, coral button of a group: the action that matters there
// (play, register, export, apply).  Everything else is a quiet button.
bool PrimaryButton(const char* label, ImVec2 size = ImVec2(0, 0)) {
    ImGui::PushStyleColor(ImGuiCol_Button, theme::Vec(theme::kAccent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, theme::Vec(theme::kAccentHover));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, theme::Vec(theme::kAccentPress));
    ImGui::PushStyleColor(ImGuiCol_Text, theme::Vec(theme::kOnAccent));
    const bool pressed = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return pressed;
}

const char* kHelpText =
    "Files: drop PMX/PMD, accessories (.x / .vac), VMD, PMM and music onto the window or use File > Open.\n"
    "A model motion goes to the selected model; camera motions drive the view.\n"
    "Camera made for a taller / shorter model (close-ups show only the head)? Scene > Camera >\n"
    "Fit to model scales its height to the model.\n\n"
    "Viewport\n"
    "  Left drag             rotate view\n"
    "  Right / middle drag, Shift+left drag  pan\n"
    "  Wheel                 zoom\n"
    "  Click a bone dot      select bone\n"
    "  Click empty space     deselect bone (hides its gizmo)\n"
    "  T                     show / hide the gizmo (keeps the selection)\n"
    "  Drag a gizmo ring     rotate the selected bone (X/Y/Z, white: view)\n"
    "  Drag a gizmo arrow    move the selected bone\n"
    "  X                     gizmo local / global axes\n"
    "  Ctrl + left drag      free-rotate selected bone\n"
    "  Ctrl + right drag     move selected bone in the view plane\n\n"
    "Timeline\n"
    "  Drag the red line     change the frame (or drag on the frame ruler)\n"
    "  Click a key           select it and go to its frame\n"
    "  Drag keys             move them (Ctrl/Shift+click: add to selection)\n"
    "  Drag on empty space   box-select, click: go to frame\n"
    "  Right / middle drag   scroll, Ctrl+wheel or wheel on the ruler: zoom\n"
    "  Delete                delete selected keys\n"
    "Curve panel: drag the red / blue handles of the key at this frame.\n\n"
    "Keys\n"
    "  Space        play / pause\n"
    "  Left/Right   previous / next frame (Shift: 10)\n"
    "  Home / End   first / last frame\n"
    "  Up / Down    previous / next key of the selected bone\n"
    "  PgUp / PgDn  previous / next key of the model or camera\n"
    "  Enter        register changed bones / morphs / camera / accessories as keys\n"
    "  Ctrl+Enter   register the current view as a camera key\n"
    "  Delete       delete the selected bone's key at this frame\n"
    "  Ctrl+Z / Ctrl+Y  undo / redo key edits\n"
    "  Ctrl+C / Ctrl+V  copy / paste pose (selected bone, or whole model)\n"
    "  Ctrl+Shift+V     paste mirrored (left <-> right)\n"
    "  Ctrl+R / Ctrl+Shift+R  reset selected bone / whole pose\n"
    "  Esc          deselect\n"
    "  Ctrl+O       open (models, motions, projects, music)\n"
    "  Ctrl+S / Ctrl+Shift+S  save project (.pmm) / save as\n"
    "  Ctrl+E       export video\n"
    "  Num 1 / 3 / 7    front / right side / top view (Ctrl: opposite)\n"
    "  Ctrl+Q       quit\n"
    "  C camera, R reset view, P physics, E edges, G shadow, H grid, L loop\n"
    "  I / O        loop range start / end at this frame (again: clear)\n"
    "  F12          save the 3D view as a PNG (Pictures/FuwaFuwaDance)\n"
    "  F11          fullscreen\n\n"
    "Pose and camera changes that are not registered are dropped when the\n"
    "frame moves, just like MikuMikuDance.";

constexpr const char* kSceneWindow = "Scene";
constexpr const char* kBonesWindow = "Bones";
constexpr const char* kInspectorWindow = "Bone";
constexpr const char* kMorphsWindow = "Morphs";
constexpr const char* kTimelineWindow = "Timeline";
constexpr const char* kCurveWindow = "Curve";

enum class RowKind { Camera, Summary, Bone, Morph, Accessory };

struct TlSel {
    RowKind kind;
    int index;
    std::uint32_t frame;
    bool operator<(const TlSel& o) const {
        return std::tie(kind, index, frame) < std::tie(o.kind, o.index, o.frame);
    }
};

struct UiState {
    bool scrollToBone = false;
    // viewport drag
    int dragButton = -1;
    int dragMode = 0; // 0 orbit, 1 pan, 2 rotate bone, 3 move bone, 4 gizmo
    ImVec2 dragStart{};
    bool dragMoved = false;
    // timeline view
    float tlStart = 0;
    float tlSpan = 0;
    // timeline editing
    std::set<TlSel> tlSel;
    int tlSelModel = -1;
    std::size_t tlSelAccessories = 0;
    int tlDrag = 0; // 0 none, 1 move keys, 2 box select / click, 3 pan, 4 scrub
    float tlDragStartX = 0;
    ImVec2 tlBoxStart{};
    float tlPanStart = 0;
    int tlMoveDelta = 0;
    bool tlClickedKey = false;
    TlSel tlClickKey{};
    // rotation editing cache
    int eulerBone = -1;
    glm::vec3 euler{};
    char boneFilter[128] = "";
    char morphFilter[128] = "";
    bool onlyOperable = true;
    // gizmo
    bool gizmoLocal = true;
    int gizmoHover = -1;  // 0..2 axis rings, 3 view ring, 4..6 move arrows
    int gizmoActive = -1;
    glm::vec3 gizmoAxis{};
    ImVec2 gizmoDir{};    // screen direction for the drag
    float gizmoPxPerUnit = 1; // pixels per radian (rings) or per unit (arrows)
    // pose undo: the selected model's pose edits as they were when this
    // UI frame started, pushed when an edit gesture begins
    ModelInstance::PoseEdits poseBefore;
    int poseBeforeModel = -1;
    // accessory panel undo: one entry per gesture (drag, click, pick)
    bool accessoryGesture = false;
    // "Fit camera to model" window, and the hint's cached estimate
    bool showCameraFit = false;
    double fitHintSig = -1; // sum of the keys' aim heights and distances
    int fitHintModel = -2;
    float fitHintScale = 1.0f;
    bool fitHintDismissed = false;
    // curve editor
    bool curveCamera = false;
    int curveChannel = 0;
    bool curveLinkAll = false;
    int curveHandle = 0;
};

UiState& State() {
    static UiState s;
    return s;
}

void OpenCameraFit(App& app);

void BeginPoseEdit(App& app) {
    UiState& ui = State();
    if (ui.poseBeforeModel >= 0 && ui.poseBeforeModel == app.selectedModel)
        PushPoseUndo(app, ui.poseBeforeModel, ui.poseBefore);
}

std::string BoneLabel(const Model& m, int i) {
    const std::string& n = m.bones[static_cast<std::size_t>(i)].name;
    return n.empty() ? "(bone " + std::to_string(i) + ")" : n;
}

bool ContainsIgnoreCase(const std::string& text, const char* needle) {
    if (!needle[0])
        return true;
    std::string a = text, b = needle;
    std::transform(a.begin(), a.end(), a.begin(), ::tolower);
    std::transform(b.begin(), b.end(), b.begin(), ::tolower);
    return a.find(b) != std::string::npos;
}

bool HasKeyAt(const std::vector<std::uint32_t>& frames, std::uint32_t f) {
    return std::binary_search(frames.begin(), frames.end(), f);
}

std::uint32_t CurrentIntFrame(const App& app) {
    return static_cast<std::uint32_t>(std::lround(std::max(0.0, app.frame)));
}

void SelectBone(App& app, int bone) {
    app.selectedBone = bone;
    State().scrollToBone = true;
    State().eulerBone = -1;
}

void RegisterAll(App& app) {
    ModelInstance* m = app.SelectedModel();
    int total = 0;
    for (std::size_t i = 0; i < app.models.size(); ++i) {
        if (!app.models[i]->HasOverrides())
            continue;
        PushUndo(app, static_cast<int>(i));
        total += app.models[i]->RegisterOverrides(CurrentIntFrame(app));
    }
    (void)m;
    for (std::size_t i = 0; i < app.accessories.size(); ++i) {
        if (!app.accessories[i]->edited)
            continue;
        PushAccessoryUndo(app, static_cast<int>(i), SaveAccessoryState(*app.accessories[i]));
        RegisterAccessoryKey(*app.accessories[i], CurrentIntFrame(app));
        app.accessories[i]->appliedFrame = app.frame;
        ++total;
    }
    if (app.cameraEdited) {
        RegisterCameraKey(app);
        if (total == 0)
            return;
        ++total;
    }
    if (total > 0)
        SetStatus(app, "Registered " + std::to_string(total) + " key(s) at frame " +
                           std::to_string(CurrentIntFrame(app)));
}

void DeleteSelectedBoneKey(App& app) {
    ModelInstance* m = app.SelectedModel();
    if (!m || app.selectedBone < 0)
        return;
    const std::uint32_t f = CurrentIntFrame(app);
    if (!HasKeyAt(m->BoneKeyFrames(app.selectedBone), f))
        return;
    PushUndo(app, app.selectedModel);
    m->DeleteBoneKey(app.selectedBone, f);
    SetStatus(app, "Deleted key at frame " + std::to_string(f));
}

void JumpToKey(App& app, bool next) {
    ModelInstance* m = app.SelectedModel();
    if (!m || app.selectedBone < 0)
        return;
    const auto frames = m->BoneKeyFrames(app.selectedBone);
    const std::uint32_t f = CurrentIntFrame(app);
    if (next) {
        auto it = std::upper_bound(frames.begin(), frames.end(), f);
        if (it != frames.end())
            Seek(app, *it);
    } else {
        auto it = std::lower_bound(frames.begin(), frames.end(), f);
        if (it != frames.begin())
            Seek(app, *(it - 1));
    }
}

// ---- pose clipboard / camera presets / key navigation ----------------------

bool BonePosable(const Bone& b) { return (b.flags & (kBoneRotatable | kBoneTranslatable)) != 0; }

void CopyPose(App& app) {
    ModelInstance* m = app.SelectedModel();
    if (!m)
        return;
    const Model& model = m->GetModel();
    app.poseClipboard.clear();
    if (app.selectedBone >= 0) {
        app.poseClipboard.push_back({model.bones[static_cast<std::size_t>(app.selectedBone)].name,
                                     m->CurrentBonePose(app.selectedBone)});
    } else {
        for (std::size_t i = 0; i < model.bones.size(); ++i) {
            if (BonePosable(model.bones[i]))
                app.poseClipboard.push_back({model.bones[i].name, m->CurrentBonePose(static_cast<int>(i))});
        }
    }
    SetStatus(app, "Copied pose of " + std::to_string(app.poseClipboard.size()) + " bone(s)");
}

std::string MirrorName(const std::string& name) {
    static const std::string kLeft = "\u5DE6", kRight = "\u53F3"; // 左 右
    std::string out;
    for (std::size_t i = 0; i < name.size();) {
        if (name.compare(i, kLeft.size(), kLeft) == 0) {
            out += kRight;
            i += kLeft.size();
        } else if (name.compare(i, kRight.size(), kRight) == 0) {
            out += kLeft;
            i += kRight.size();
        } else {
            out += name[i++];
        }
    }
    return out;
}

void PastePose(App& app, bool mirror) {
    ModelInstance* m = app.SelectedModel();
    if (!m || app.poseClipboard.empty())
        return;
    BeginPoseEdit(app);
    const Model& model = m->GetModel();
    int pasted = 0;
    // a single copied bone pastes onto the selected bone (or its mirror twin)
    const bool single = app.poseClipboard.size() == 1 && app.selectedBone >= 0;
    for (const auto& [name, src] : app.poseClipboard) {
        BonePose pose = src;
        std::string target = name;
        if (mirror) {
            target = MirrorName(name);
            pose.translate.x = -pose.translate.x;
            pose.rotate = glm::quat(pose.rotate.w, pose.rotate.x, -pose.rotate.y, -pose.rotate.z);
        }
        int bone = -1;
        if (single && !mirror) {
            bone = app.selectedBone;
        } else {
            for (std::size_t i = 0; i < model.bones.size(); ++i) {
                if (model.bones[i].name == target) {
                    bone = static_cast<int>(i);
                    break;
                }
            }
        }
        if (bone < 0)
            continue;
        m->SetBoneOverride(bone, pose);
        ++pasted;
    }
    State().eulerBone = -1;
    SetStatus(app, std::string(mirror ? "Pasted mirrored pose on " : "Pasted pose on ") +
                       std::to_string(pasted) + " bone(s) - press Enter to register");
}

void ResetPose(App& app, bool all) {
    ModelInstance* m = app.SelectedModel();
    if (!m)
        return;
    BeginPoseEdit(app);
    if (!all && app.selectedBone >= 0) {
        m->SetBoneOverride(app.selectedBone, BonePose{});
    } else {
        const Model& model = m->GetModel();
        for (std::size_t i = 0; i < model.bones.size(); ++i) {
            if (BonePosable(model.bones[i]))
                m->SetBoneOverride(static_cast<int>(i), BonePose{});
        }
    }
    State().eulerBone = -1;
}

void ViewPreset(App& app, float pitch, float yaw) {
    EditCamera(app).rotation = glm::vec3(pitch, yaw, 0.0f);
}

void ResetView(App& app) {
    ViewCamera& c = EditCamera(app);
    const float fov = c.fov;
    c = ViewCamera{};
    c.fov = fov;
}

void JumpToAnyKey(App& app, bool next) {
    std::set<std::uint32_t> frames;
    for (const auto& k : app.cameraMotion.camera)
        frames.insert(k.frame);
    for (const auto& a : app.accessories)
        for (const auto& k : a->keys)
            frames.insert(k.frame);
    if (ModelInstance* m = app.SelectedModel()) {
        for (const auto& [name, keys] : m->GetMotion().bones)
            for (const auto& k : keys)
                frames.insert(k.frame);
        for (const auto& [name, keys] : m->GetMotion().morphs)
            for (const auto& k : keys)
                frames.insert(k.frame);
    }
    if (frames.empty())
        return;
    if (app.playing)
        SetPlaying(app, false);
    const std::uint32_t f = CurrentIntFrame(app);
    if (next) {
        auto it = frames.upper_bound(f);
        if (it != frames.end())
            Seek(app, *it);
    } else {
        auto it = frames.lower_bound(f);
        if (it != frames.begin())
            Seek(app, *std::prev(it));
    }
}

// ---- key editing shared by the timeline and shortcuts ----------------------

// Moves (delta) or erases the keys at `frames` in one sorted track.
template <typename K>
void EditTrack(std::vector<K>& keys, const std::set<std::uint32_t>& frames, int delta, bool erase) {
    if (frames.empty())
        return;
    std::vector<K> moved, rest;
    for (const K& k : keys) {
        if (frames.count(k.frame)) {
            if (!erase) {
                K m = k;
                m.frame = static_cast<std::uint32_t>(std::max<std::int64_t>(0, static_cast<std::int64_t>(k.frame) + delta));
                moved.push_back(m);
            }
        } else {
            rest.push_back(k);
        }
    }
    std::set<std::uint32_t> landing;
    for (const K& m : moved)
        landing.insert(m.frame);
    rest.erase(std::remove_if(rest.begin(), rest.end(), [&](const K& k) { return landing.count(k.frame) > 0; }),
               rest.end());
    rest.insert(rest.end(), moved.begin(), moved.end());
    std::stable_sort(rest.begin(), rest.end(), [](const K& a, const K& b) { return a.frame < b.frame; });
    rest.erase(std::unique(rest.begin(), rest.end(), [](const K& a, const K& b) { return a.frame == b.frame; }),
               rest.end());
    keys.swap(rest);
}

void RecomputeCameraLast(App& app) {
    app.cameraMotion.lastFrame = 0;
    for (const auto& k : app.cameraMotion.camera)
        app.cameraMotion.lastFrame = std::max(app.cameraMotion.lastFrame, k.frame);
}

// Applies a move (delta) or delete to the keys selected in the timeline.
void EditSelectedKeys(App& app, int delta, bool erase) {
    UiState& ui = State();
    if (ui.tlSel.empty())
        return;
    ModelInstance* inst = app.SelectedModel();
    std::set<std::uint32_t> camFrames, sumFrames;
    std::map<std::string, std::set<std::uint32_t>> boneFrames, morphFrames;
    std::map<int, std::set<std::uint32_t>> accFrames;
    for (const TlSel& s : ui.tlSel) {
        switch (s.kind) {
        case RowKind::Accessory:
            if (s.frame != 0) // MikuMikuDance keeps the frame-0 key
                accFrames[s.index].insert(s.frame);
            break;
        case RowKind::Camera: camFrames.insert(s.frame); break;
        case RowKind::Summary: sumFrames.insert(s.frame); break;
        case RowKind::Bone:
            if (inst)
                boneFrames[inst->BoneTrackName(s.index)].insert(s.frame);
            break;
        case RowKind::Morph:
            if (inst)
                morphFrames[inst->MorphTrackName(s.index)].insert(s.frame);
            break;
        }
    }
    int changed = 0;
    // accessories: a moved key never lands on (and replaces) the frame-0 key
    std::map<int, int> accDelta;
    for (const auto& [index, frames] : accFrames) {
        if (index < 0 || index >= static_cast<int>(app.accessories.size()))
            continue;
        Accessory& a = *app.accessories[static_cast<std::size_t>(index)];
        const int d = std::max(delta, 1 - static_cast<int>(*frames.begin()));
        accDelta[index] = d;
        if (!erase && d == 0)
            continue;
        PushAccessoryUndo(app, index, SaveAccessoryState(a));
        EditTrack(a.keys, frames, d, erase);
        a.edited = false;
        a.appliedFrame = -1;
        changed += static_cast<int>(frames.size());
    }
    if (!camFrames.empty()) {
        PushUndo(app, -1);
        EditTrack(app.cameraMotion.camera, camFrames, delta, erase);
        if (app.cameraMotion.camera.empty())
            app.motionCamera = false;
        RecomputeCameraLast(app);
        changed += static_cast<int>(camFrames.size());
    }
    if (inst && (!sumFrames.empty() || !boneFrames.empty() || !morphFrames.empty())) {
        PushUndo(app, app.selectedModel);
        Motion& mo = inst->EditMotion();
        auto apply = [&](auto& tracks, std::map<std::string, std::set<std::uint32_t>>& rows) {
            for (auto it = tracks.begin(); it != tracks.end();) {
                std::set<std::uint32_t> f = sumFrames;
                auto r = rows.find(it->first);
                if (r != rows.end())
                    f.insert(r->second.begin(), r->second.end());
                EditTrack(it->second, f, delta, erase);
                it = it->second.empty() ? tracks.erase(it) : std::next(it);
            }
        };
        apply(mo.bones, boneFrames);
        apply(mo.morphs, morphFrames);
        inst->MotionEdited();
        changed += static_cast<int>(sumFrames.size());
        for (const auto& [name, f] : boneFrames)
            changed += static_cast<int>(f.size());
        for (const auto& [name, f] : morphFrames)
            changed += static_cast<int>(f.size());
    }
    if (erase) {
        ui.tlSel.clear();
        SetStatus(app, "Deleted " + std::to_string(changed) + " selected key(s)");
    } else {
        std::set<TlSel> moved;
        for (TlSel s : ui.tlSel) {
            int d = delta;
            if (s.kind == RowKind::Accessory) {
                auto it = accDelta.find(s.index);
                d = s.frame == 0 || it == accDelta.end() ? 0 : it->second;
            }
            s.frame = static_cast<std::uint32_t>(std::max<std::int64_t>(0, static_cast<std::int64_t>(s.frame) + d));
            moved.insert(s);
        }
        ui.tlSel.swap(moved);
        SetStatus(app, "Moved " + std::to_string(changed) + " key(s) by " + std::to_string(delta) + " frame(s)");
    }
}

bool CameraKeyAtFrame(const App& app) {
    const std::uint32_t f = CurrentIntFrame(app);
    for (const auto& k : app.cameraMotion.camera) {
        if (k.frame == f)
            return true;
    }
    return false;
}

void SaveProjectOrAsk(App& app) {
    if (app.projectPath.empty())
        SaveProjectDialog(app);
    else
        SaveProject(app, app.projectPath);
}

void OpenExport(App& app) {
    if (app.exporter && app.exporter->Active())
        return;
    VideoExportSettings& s = app.exportSettings;
    if (!app.showExport) {
        s.startFrame = 0;
        s.endFrame = static_cast<int>(std::ceil(LastFrame(app)));
    }
    if (s.path.empty()) {
        // next to the project, else in ~/Videos (or home)
        if (!app.projectPath.empty()) {
            s.path = app.projectPath.substr(0, app.projectPath.size() - 4) + ".mp4";
        } else if (const char* home = std::getenv("HOME")) {
            const std::string videos = std::string(home) + "/Videos";
            std::error_code ec;
            s.path = (std::filesystem::is_directory(videos, ec) ? videos : std::string(home)) +
                     "/fuwafuwadance.mp4";
        }
    }
    app.showExport = true;
}

void ToggleFullscreen(App& app) {
    const bool full = (SDL_GetWindowFlags(app.window) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(app.window, !full);
}

// ---------------------------------------------------------------------------
// Menu bar and shortcuts
// ---------------------------------------------------------------------------

// View > Quality: presets for the interactive view, or single settings
// (which make the preset "Custom").
void DrawQualityMenu(App& app) {
    QualitySettings& q = app.quality;
    if (!ImGui::BeginMenu("Quality"))
        return;
    static const char* kPresets[] = {"Low (weak / older devices)", "Medium", "High (MikuMikuDance look)"};
    for (int p = 0; p < 3; ++p) {
        if (ImGui::MenuItem(kPresets[p], nullptr, q.preset == p)) {
            ApplyQualityPreset(q, p);
            ImGui::MarkIniSettingsDirty();
        }
    }
    if (q.preset == QualitySettings::Custom)
        ImGui::MenuItem("Custom", nullptr, true, false);
    ImGui::Separator();
    auto custom = [&q] {
        q.preset = QualitySettings::Custom;
        ImGui::MarkIniSettingsDirty();
    };
    if (ImGui::BeginMenu("Anti-aliasing")) {
        for (int s : {0, 2, 4}) {
            const std::string label = s ? std::to_string(s) + "x MSAA" : std::string("Off");
            if (ImGui::MenuItem(label.c_str(), nullptr, q.msaa == s)) {
                q.msaa = s;
                custom();
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Render scale")) {
        for (int pct : {50, 75, 100}) {
            const std::string label = std::to_string(pct) + "%";
            if (ImGui::MenuItem(label.c_str(), nullptr, std::lround(q.renderScale * 100) == pct)) {
                q.renderScale = pct / 100.0f;
                custom();
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Self-shadow resolution")) {
        for (int size : {1024, 2048, 4096}) {
            const std::string label = std::to_string(size);
            if (ImGui::MenuItem(label.c_str(), nullptr, q.shadowMapSize == size)) {
                q.shadowMapSize = size;
                custom();
            }
        }
        ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Power saving when idle", nullptr, &q.powerSaving))
        ImGui::MarkIniSettingsDirty();
    const bool gpuOk = app.renderer && app.renderer->GpuSkinningAvailable();
    if (ImGui::MenuItem("Skin models on the GPU", nullptr, &q.gpuSkinning, gpuOk))
        ImGui::MarkIniSettingsDirty();
    ImGui::SetItemTooltip(gpuOk ? "Vertex skinning in a shader (less CPU work and upload). "
                                  "Turn off if models look wrong on this driver."
                                : "The skinning shader did not compile on this driver: CPU skinning");
    ImGui::TextDisabled("Snapshots and video export always use full quality.");
    ImGui::EndMenu();
}

// F3: where the frame time goes.
void DrawPerfOverlay(App& app) {
    if (!app.showPerf)
        return;
    const perf::Report& r = perf::Last();
    ImGui::SetNextWindowPos(ImVec2(app.viewX + app.viewW - 10, app.viewY + 10), ImGuiCond_Always, ImVec2(1, 0));
    ImGui::SetNextWindowBgAlpha(0.75f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                   ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoDocking;
    if (!ImGui::Begin("##perf", nullptr, flags)) {
        ImGui::End();
        return;
    }
    ImGui::Text("%.0f fps   frame %.2f ms (worst %.1f)", r.fps, r.frameMs, r.worstMs);
    if (r.gpuMs >= 0)
        ImGui::Text("GPU (3D view) %.2f ms", r.gpuMs);
    else
        ImGui::TextDisabled("GPU time: n/a");
    ImGui::Separator();
    if (ImGui::BeginTable("##sections", 2, ImGuiTableFlags_SizingFixedFit)) {
        for (int i = 0; i < static_cast<int>(perf::Section::Count); ++i) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(perf::Name(static_cast<perf::Section>(i)));
            ImGui::TableNextColumn();
            ImGui::Text("%6.2f ms", r.sectionMs[i]);
        }
        ImGui::EndTable();
    }
    ImGui::Separator();
    ImGui::Text("draw calls %d   triangles %.1fk   culled %d", r.counters.drawCalls,
                r.counters.triangles / 1000.0, r.counters.culled);
    ImGui::Text("vertex upload %.2f MB / frame", r.counters.uploadBytes / (1024.0 * 1024.0));
    int vertices = 0;
    for (const auto& m : app.models)
        vertices += static_cast<int>(m->GetModel().vertices.size());
    std::size_t accTris = 0;
    for (const auto& a : app.accessories)
        accTris += a->mesh.indices.size() / 3;
    ImGui::Text("%zu models, %d vertices; %zu accessories, %.1fk triangles", app.models.size(), vertices,
                app.accessories.size(), static_cast<double>(accTris) / 1000.0);
    ImGui::Separator();
    static const char* kPresetNames[] = {"Low", "Medium", "High", "Custom"};
    ImGui::Text("quality %s: %dx%d, %s, shadow %d", kPresetNames[std::clamp(app.quality.preset, 0, 3)],
                r.renderW, r.renderH, r.msaa ? (std::to_string(r.msaa) + "x MSAA").c_str() : "no MSAA",
                r.shadowSize);
    ImGui::TextDisabled("power saving %s (Section times include waiting for vsync in Present)",
                        app.quality.powerSaving ? "on" : "off");
    ImGui::End();
}

void DrawMenuBar(App& app) {
    if (!ImGui::BeginMainMenuBar())
        return;
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("Open...", "Ctrl+O"))
            OpenFileDialog(app);
        if (ImGui::BeginMenu("Open recent", !app.recentFiles.empty())) {
            std::string open;
            for (const std::string& path : app.recentFiles) {
                std::error_code ec;
                const bool exists = std::filesystem::exists(path, ec);
                if (ImGui::MenuItem(FileNameOf(path).c_str(), nullptr, false, exists))
                    open = path;
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s%s", path.c_str(), exists ? "" : "\n(missing)");
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Clear list")) {
                app.recentFiles.clear();
                ImGui::MarkIniSettingsDirty();
            }
            ImGui::EndMenu();
            if (!open.empty())
                LoadFile(app, open, true); // after the loop: it reorders the list
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Save project", "Ctrl+S"))
            SaveProjectOrAsk(app);
        if (ImGui::MenuItem("Save project as...", "Ctrl+Shift+S"))
            SaveProjectDialog(app);
        ImGui::Separator();
        if (ImGui::MenuItem("Save model motion...", nullptr, false, app.SelectedModel() != nullptr))
            SaveMotionDialog(app, app.selectedModel);
        if (ImGui::MenuItem("Save camera motion...", nullptr, false, !app.cameraMotion.camera.empty()))
            SaveMotionDialog(app, -1);
        ImGui::Separator();
        if (ImGui::MenuItem("Save image", "F12", false, !app.models.empty() || !app.accessories.empty()))
            RequestViewImage(app);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Saves the 3D view as a PNG in Pictures/FuwaFuwaDance");
        if (ImGui::MenuItem("Export video...", "Ctrl+E"))
            OpenExport(app);
        ImGui::Separator();
        if (ImGui::MenuItem("Unload everything"))
            UnloadAll(app);
        ImGui::Separator();
        if (ImGui::MenuItem("Quit", "Ctrl+Q"))
            app.quit = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, !app.undo.empty()))
            Undo(app);
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, !app.redo.empty()))
            Redo(app);
        ImGui::Separator();
        bool anyOverride = false;
        for (auto& m : app.models)
            anyOverride = anyOverride || m->HasOverrides();
        for (auto& a : app.accessories)
            anyOverride = anyOverride || a->edited;
        if (ImGui::MenuItem("Register changes as keys", "Enter", false, anyOverride || app.cameraEdited))
            RegisterAll(app);
        if (ImGui::MenuItem("Discard unregistered changes", nullptr, false, anyOverride || app.cameraEdited)) {
            BeginPoseEdit(app);
            for (auto& m : app.models)
                m->ClearOverrides();
            app.cameraEdited = false;
            for (auto& a : app.accessories)
                if (a->edited)
                    RevertAccessoryEdit(*a);
        }
        if (ImGui::MenuItem("Fit camera to model...", nullptr, false,
                            !app.cameraMotion.camera.empty() && !app.models.empty()))
            OpenCameraFit(app);
        if (ImGui::MenuItem("Register camera key", "Ctrl+Enter"))
            RegisterCameraKey(app);
        if (ImGui::MenuItem("Delete camera key at frame", nullptr, false, CameraKeyAtFrame(app)))
            DeleteCameraKey(app);
        if (ImGui::MenuItem("Delete bone key at frame", "Delete", false, app.selectedBone >= 0))
            DeleteSelectedBoneKey(app);
        ImGui::Separator();
        const bool hasModel = app.SelectedModel() != nullptr;
        if (ImGui::MenuItem(app.selectedBone >= 0 ? "Copy bone pose" : "Copy model pose", "Ctrl+C", false, hasModel))
            CopyPose(app);
        if (ImGui::MenuItem("Paste pose", "Ctrl+V", false, hasModel && !app.poseClipboard.empty()))
            PastePose(app, false);
        if (ImGui::MenuItem("Paste mirrored pose (L/R)", "Ctrl+Shift+V", false,
                            hasModel && !app.poseClipboard.empty()))
            PastePose(app, true);
        if (ImGui::MenuItem("Reset selected bone", "Ctrl+R", false, app.selectedBone >= 0))
            ResetPose(app, false);
        if (ImGui::MenuItem("Reset whole pose", "Ctrl+Shift+R", false, hasModel))
            ResetPose(app, true);
        if (ImGui::MenuItem("Deselect", "Esc", false, app.selectedBone >= 0 || app.selectedMorph >= 0)) {
            app.selectedBone = -1;
            app.selectedMorph = -1;
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        if (ImGui::MenuItem("Physics", "P", app.physics)) {
            app.physics = !app.physics;
            if (app.physics)
                ResetAllPhysics(app);
        }
        if (ImGui::BeginMenu("Physics engine")) {
            for (PhysicsEngine e : {PhysicsEngine::Bullet275, PhysicsEngine::Bullet3}) {
                const bool current = CurrentPhysicsEngine() == e;
                const char* note = e == PhysicsEngine::Bullet275 ? "as MMD" : "newer";
                if (ImGui::MenuItem(PhysicsEngineName(e), note, current) && !current) {
                    SetPhysicsEngine(app, e);
                    ImGui::MarkIniSettingsDirty();
                    SetStatus(app, std::string("Physics engine: ") + PhysicsEngineName(e));
                }
            }
            ImGui::EndMenu();
        }
        ImGui::MenuItem("Edges", "E", &app.options.edges);
        ImGui::SetNextItemWidth(160);
        if (ImGui::SliderFloat("Edge thickness", &app.options.edgeScale, 0.0f, 3.0f, "%.2fx"))
            ImGui::MarkIniSettingsDirty();
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Multiplies every material's outline (also in video export).\nCtrl+click to type a value.");
        ImGui::MenuItem("Ground shadow", "G", &app.options.groundShadow);
        ImGui::MenuItem("Grid", "H", &app.options.grid);
        ImGui::MenuItem("Self shadow", nullptr, &app.options.selfShadow);
        ImGui::MenuItem("Bones", nullptr, &app.showBones);
        if (ImGui::MenuItem("Gizmo", "T", &app.showGizmo))
            ImGui::MarkIniSettingsDirty();
        ImGui::MenuItem("Motion camera", "C", &app.motionCamera, !app.cameraMotion.camera.empty());
        ImGui::MenuItem("Loop", "L", &app.loop);
        ImGui::Separator();
        DrawQualityMenu(app);
        if (ImGui::MenuItem("Performance overlay", "F3", &app.showPerf))
            ImGui::MarkIniSettingsDirty();
        ImGui::Separator();
        if (ImGui::BeginMenu("Camera angle")) {
            if (ImGui::MenuItem("Front", "Num 1"))
                ViewPreset(app, 0.0f, 0.0f);
            if (ImGui::MenuItem("Back", "Ctrl+Num 1"))
                ViewPreset(app, 0.0f, glm::pi<float>());
            if (ImGui::MenuItem("Model's right side", "Num 3"))
                ViewPreset(app, 0.0f, -glm::half_pi<float>());
            if (ImGui::MenuItem("Model's left side", "Ctrl+Num 3"))
                ViewPreset(app, 0.0f, glm::half_pi<float>());
            if (ImGui::MenuItem("Top", "Num 7"))
                ViewPreset(app, -1.55f, 0.0f);
            if (ImGui::MenuItem("Bottom", "Ctrl+Num 7"))
                ViewPreset(app, 1.55f, 0.0f);
            ImGui::EndMenu();
        }
        if (ImGui::MenuItem("Reset view", "R"))
            ResetView(app);
        if (ImGui::MenuItem("Fullscreen", "F11"))
            ToggleFullscreen(app);
        if (ImGui::MenuItem("Reset panel layout"))
            app.resetLayout = true;
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        if (ImGui::MenuItem("Controls", "F1"))
            app.showHelp = true;
        if (ImGui::MenuItem("About FuwaFuwaDance"))
            app.showAbout = true;
        ImGui::Separator();
        if (ImGui::MenuItem("Open log folder", nullptr, false, !diag::LogDirectory().empty()))
            SDL_OpenURL(("file://" + diag::LogDirectory()).c_str());
        if (diag::Active())
            ImGui::TextDisabled("Log: %s", FileNameOf(diag::LogPath()).c_str());
        ImGui::EndMenu();
    }
    char info[96];
    std::snprintf(info, sizeof info, "frame %d / %d   %.0f fps", static_cast<int>(app.frame),
                  static_cast<int>(LastFrame(app)), app.fps);
    ImGui::SameLine(ImGui::GetWindowWidth() - ImGui::CalcTextSize(info).x - 16);
    ImGui::TextDisabled("%s", info);
    ImGui::EndMainMenuBar();
}

// I / O and the timeline's In / Out buttons: the loop range.  Setting a
// point turns looping on; setting it again at the same frame clears it.
void SetLoopPoint(App& app, bool in) {
    const int f = static_cast<int>(CurrentIntFrame(app));
    int& point = in ? app.loopIn : app.loopOut;
    if (point == f) {
        point = -1;
    } else {
        point = f;
        int& other = in ? app.loopOut : app.loopIn;
        if (other >= 0 && app.loopOut >= 0 && app.loopIn >= 0 && app.loopOut <= app.loopIn)
            other = -1; // an end before the start: keep only the new point
        app.loop = true;
    }
    if (app.loopIn < 0 && app.loopOut < 0)
        SetStatus(app, "Loop range cleared");
    else
        SetStatus(app, "Loop from frame " + std::to_string(std::max(app.loopIn, 0)) + " to " +
                           (app.loopOut >= 0 ? std::to_string(app.loopOut) : std::string("the end")));
}

void HandleShortcuts(App& app) {
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_O))
        OpenFileDialog(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S))
        SaveProjectOrAsk(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_S))
        SaveProjectDialog(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_E))
        OpenExport(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Enter) ||
        ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_KeypadEnter))
        RegisterCameraKey(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Q))
        app.quit = true;
    if (io.WantTextInput)
        return;
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z))
        Undo(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
        ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z))
        Redo(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_C))
        CopyPose(app);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_V))
        PastePose(app, false);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_V))
        PastePose(app, true);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_R))
        ResetPose(app, false);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_R))
        ResetPose(app, true);
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Keypad1))
        ViewPreset(app, 0.0f, glm::pi<float>());
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Keypad3))
        ViewPreset(app, 0.0f, glm::half_pi<float>());
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Keypad7))
        ViewPreset(app, 1.55f, 0.0f);
    if (io.KeyCtrl || io.KeyAlt)
        return;
    if (ImGui::IsKeyPressed(ImGuiKey_Keypad1, false))
        ViewPreset(app, 0.0f, 0.0f);
    if (ImGui::IsKeyPressed(ImGuiKey_Keypad3, false))
        ViewPreset(app, 0.0f, -glm::half_pi<float>());
    if (ImGui::IsKeyPressed(ImGuiKey_Keypad7, false))
        ViewPreset(app, -1.55f, 0.0f);
    if (ImGui::IsKeyPressed(ImGuiKey_PageUp))
        JumpToAnyKey(app, false);
    if (ImGui::IsKeyPressed(ImGuiKey_PageDown))
        JumpToAnyKey(app, true);
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
        app.selectedBone = -1;
        app.selectedMorph = -1;
    }
    const int step = io.KeyShift ? 10 : 1;
    if (ImGui::IsKeyPressed(ImGuiKey_Space, false))
        SetPlaying(app, !app.playing);
    if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) {
        if (app.playing)
            SetPlaying(app, false);
        Seek(app, std::floor(app.frame) - step);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) {
        if (app.playing)
            SetPlaying(app, false);
        Seek(app, std::floor(app.frame) + step);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Home, false))
        Seek(app, 0);
    if (ImGui::IsKeyPressed(ImGuiKey_End, false))
        Seek(app, LastFrame(app));
    if (ImGui::IsKeyPressed(ImGuiKey_UpArrow))
        JumpToKey(app, false);
    if (ImGui::IsKeyPressed(ImGuiKey_DownArrow))
        JumpToKey(app, true);
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))
        RegisterAll(app);
    if (ImGui::IsKeyPressed(ImGuiKey_Delete, false)) {
        if (!State().tlSel.empty())
            EditSelectedKeys(app, 0, true);
        else
            DeleteSelectedBoneKey(app);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_X, false))
        State().gizmoLocal = !State().gizmoLocal;
    if (ImGui::IsKeyChordPressed(ImGuiKey_F12))
        RequestViewImage(app);
    if (ImGui::IsKeyChordPressed(ImGuiKey_I))
        SetLoopPoint(app, true);
    if (ImGui::IsKeyChordPressed(ImGuiKey_O))
        SetLoopPoint(app, false);
    if (ImGui::IsKeyChordPressed(ImGuiKey_T)) {
        app.showGizmo = !app.showGizmo;
        ImGui::MarkIniSettingsDirty();
        SetStatus(app, app.showGizmo ? "Gizmo shown" : "Gizmo hidden (T to show)");
    }
    if (ImGui::IsKeyPressed(ImGuiKey_C, false))
        app.motionCamera = !app.motionCamera;
    if (ImGui::IsKeyPressed(ImGuiKey_R, false))
        ResetView(app);
    if (ImGui::IsKeyPressed(ImGuiKey_P, false)) {
        app.physics = !app.physics;
        if (app.physics)
            ResetAllPhysics(app);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_E, false))
        app.options.edges = !app.options.edges;
    if (ImGui::IsKeyPressed(ImGuiKey_G, false))
        app.options.groundShadow = !app.options.groundShadow;
    if (ImGui::IsKeyPressed(ImGuiKey_H, false))
        app.options.grid = !app.options.grid;
    if (ImGui::IsKeyPressed(ImGuiKey_L, false))
        app.loop = !app.loop;
    if (ImGui::IsKeyPressed(ImGuiKey_F11, false))
        ToggleFullscreen(app);
    if (ImGui::IsKeyPressed(ImGuiKey_F1, false))
        app.showHelp = true;
    if (ImGui::IsKeyPressed(ImGuiKey_F3, false)) {
        app.showPerf = !app.showPerf;
        ImGui::MarkIniSettingsDirty();
    }
}

// ---------------------------------------------------------------------------
// Dock layout
// ---------------------------------------------------------------------------

void BuildLayout(ImGuiID id, const ImGuiViewport* vp) {
    ImGui::DockBuilderRemoveNode(id);
    ImGui::DockBuilderAddNode(id, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(id, vp->WorkSize);
    ImGuiID center = id;
    ImGuiID left = ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.20f, nullptr, &center);
    ImGuiID right = ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.25f, nullptr, &center);
    ImGuiID bottom = ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.24f, nullptr, &center);
    ImGuiID leftBottom = ImGui::DockBuilderSplitNode(left, ImGuiDir_Down, 0.55f, nullptr, &left);
    ImGuiID rightBottom = ImGui::DockBuilderSplitNode(right, ImGuiDir_Down, 0.45f, nullptr, &right);
    ImGui::DockBuilderDockWindow(kSceneWindow, left);
    ImGui::DockBuilderDockWindow(kMorphsWindow, leftBottom);
    ImGui::DockBuilderDockWindow(kBonesWindow, right);
    ImGui::DockBuilderDockWindow(kInspectorWindow, rightBottom);
    ImGui::DockBuilderDockWindow(kCurveWindow, rightBottom);
    ImGui::DockBuilderDockWindow(kTimelineWindow, bottom);
    ImGui::DockBuilderFinish(id);
}

// ---------------------------------------------------------------------------
// Scene panel
// ---------------------------------------------------------------------------

// Accessories (.x / .vac): list and the selected one's placement, like
// MikuMikuDance's accessory panel (X/Y/Z, Rx/Ry/Rz, Si, Tr, shadow, add,
// attached model and bone).
void DrawAccessoryList(App& app) {
    ImGui::SeparatorText("Accessories");
    if (app.accessories.empty())
        ImGui::TextDisabled("No accessory (.x) loaded");
    int remove = -1;
    for (std::size_t i = 0; i < app.accessories.size(); ++i) {
        Accessory& a = *app.accessories[i];
        ImGui::PushID(static_cast<int>(i) + 100000);
        if (ImGui::Checkbox("##visible", &a.visible)) {
            AccessoryState visibleBefore = SaveAccessoryState(a);
            visibleBefore.placement.visible = !a.visible;
            PushAccessoryUndo(app, static_cast<int>(i), visibleBefore);
            a.edited = true;
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Visible");
        ImGui::SameLine();
        const bool selected = app.selectedAccessory == static_cast<int>(i);
        if (ImGui::Selectable(a.name.c_str(), selected, ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(ImGui::GetContentRegionAvail().x - 28, 0)))
            app.selectedAccessory = static_cast<int>(i);
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Remove accessory"))
                remove = static_cast<int>(i);
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            remove = static_cast<int>(i);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Remove accessory");
        ImGui::PopID();
    }
    if (remove >= 0)
        RemoveAccessory(app, remove);
    if (app.selectedAccessory < 0 || app.selectedAccessory >= static_cast<int>(app.accessories.size()))
        return;
    const int index = app.selectedAccessory;
    Accessory& a = *app.accessories[static_cast<std::size_t>(index)];
    // placement before this frame's widgets (the keys do not change until
    // the buttons below)
    const Accessory::Key placementBefore = CurrentAccessoryKey(a, 0);
    const bool additiveBefore = a.additive, editedBefore = a.edited;
    ImGui::PushID("accessory");
    ImGui::SetNextItemWidth(-70);
    ImGui::DragFloat3("Position", &a.position.x, 0.05f, 0, 0, "%.3f");
    glm::vec3 rotDeg = glm::degrees(a.rotation);
    ImGui::SetNextItemWidth(-70);
    if (ImGui::DragFloat3("Rotation", &rotDeg.x, 0.2f, 0, 0, "%.1f"))
        a.rotation = glm::radians(rotDeg);
    ImGui::SetNextItemWidth(-70);
    ImGui::DragFloat("Scale (Si)", &a.scale, 0.005f, 0.001f, 1000.0f, "%.3f");
    ImGui::SetNextItemWidth(-70);
    ImGui::SliderFloat("Opacity", &a.opacity, 0.0f, 1.0f, "%.2f");
    ImGui::Checkbox("Shadow", &a.shadow);
    ImGui::SetItemTooltip("Ground shadow, and self shadow (cast and receive)");
    ImGui::SameLine();
    ImGui::Checkbox("Additive", &a.additive);
    ImGui::SetItemTooltip("Additive blending (lights, glows)");

    // attachment: model, then bone
    const ModelInstance* parent = a.parentModel >= 0 && a.parentModel < static_cast<int>(app.models.size())
                                      ? app.models[static_cast<std::size_t>(a.parentModel)].get()
                                      : nullptr;
    if (!parent)
        a.parentModel = -1;
    ImGui::SetNextItemWidth(-70);
    if (ImGui::BeginCombo("Attach to", parent ? parent->GetModel().name.c_str() : "(ground)")) {
        if (ImGui::Selectable("(ground)", parent == nullptr))
            a.parentModel = -1;
        for (std::size_t i = 0; i < app.models.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(app.models[i]->GetModel().name.c_str(), a.parentModel == static_cast<int>(i))) {
                a.parentModel = static_cast<int>(i);
                a.parentBone = 0;
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    if (parent) {
        const Model& m = parent->GetModel();
        const int bone = std::clamp(a.parentBone, 0, std::max(0, static_cast<int>(m.bones.size()) - 1));
        ImGui::SetNextItemWidth(-70);
        if (!m.bones.empty() && ImGui::BeginCombo("Bone", m.bones[static_cast<std::size_t>(bone)].name.c_str(),
                                                  ImGuiComboFlags_HeightLarge)) {
            for (std::size_t i = 0; i < m.bones.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                if (ImGui::Selectable(m.bones[i].name.c_str(), bone == static_cast<int>(i)))
                    a.parentBone = static_cast<int>(i);
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
    }
    if (ImGui::SmallButton("Reset placement")) {
        a.position = glm::vec3(0);
        a.rotation = glm::vec3(0);
        a.scale = 1.0f;
        a.opacity = 1.0f;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("%zu tris, %zu mats", a.mesh.indices.size() / 3, a.mesh.materials.size());

    // One undo entry per gesture; with keys driving the accessory a change
    // is unregistered until Enter / Register (a frame change drops it).
    UiState& ui = State();
    const bool placementChanged = !SamePlacement(placementBefore, CurrentAccessoryKey(a, 0));
    if (placementChanged || additiveBefore != a.additive) {
        if (!ui.accessoryGesture) {
            AccessoryState before = SaveAccessoryState(a);
            before.placement = placementBefore;
            before.additive = additiveBefore;
            before.edited = editedBefore;
            PushAccessoryUndo(app, index, before);
        }
        ui.accessoryGesture = true;
        if (placementChanged)
            a.edited = true;
    }
    if (!ImGui::IsAnyItemActive())
        ui.accessoryGesture = false;

    // keys (MikuMikuDance's accessory "register" button)
    const std::uint32_t f = CurrentIntFrame(app);
    if (ImGui::Button("Register key"))
        RegisterAccessory(app, index);
    ImGui::SetItemTooltip("Register this placement as a key at frame %u (Enter registers changed accessories)", f);
    ImGui::SameLine();
    ImGui::BeginDisabled(f == 0 || !AccessoryHasKeyAt(a, f));
    if (ImGui::Button("Delete key"))
        DeleteAccessoryKeyAtFrame(app, index);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Delete the key at the current frame (the frame-0 key stays)");
    if (a.edited) {
        ImGui::SameLine();
        if (ImGui::Button("Revert")) {
            PushAccessoryUndo(app, index, SaveAccessoryState(a));
            RevertAccessoryEdit(a);
        }
    }
    if (a.edited)
        ImGui::TextColored(theme::Vec(theme::kChanged), "Changed (Enter: register at frame %u)", f);
    else if (a.keys.size() >= 2)
        ImGui::TextDisabled("%zu keys", a.keys.size());
    else
        ImGui::TextDisabled("Static (only the frame-0 key)");
    ImGui::PopID();
}

// ---------------------------------------------------------------------------
// Fit camera to model
// ---------------------------------------------------------------------------

void OpenCameraFit(App& app) {
    UiState& ui = State();
    int model = app.selectedModel >= 0 ? app.selectedModel : 0;
    if (model >= static_cast<int>(app.models.size()))
        model = -1;
    CameraFit& fit = app.cameraFit;
    AutoCameraFit(app, fit, model);
    fit.allFrames = true;
    fit.start = 0;
    fit.end = static_cast<int>(app.cameraMotion.lastFrame);
    fit.preview = true;
    ui.showCameraFit = true;
}

// Suggests the fit when a camera seems made for a model of another height.
void DrawCameraFitHint(App& app) {
    UiState& ui = State();
    const int model = app.selectedModel >= 0 ? app.selectedModel : (app.models.empty() ? -1 : 0);
    if (model < 0 || ui.showCameraFit)
        return;
    double sig = static_cast<double>(app.cameraMotion.camera.size());
    for (const CameraKey& k : app.cameraMotion.camera)
        sig += static_cast<double>(k.target.y) + static_cast<double>(k.distance) * 1e-3;
    if (ui.fitHintSig != sig || ui.fitHintModel != model) {
        CameraFit f;
        AutoCameraFit(app, f, model);
        ui.fitHintSig = sig;
        ui.fitHintModel = model;
        ui.fitHintScale = f.scale;
        ui.fitHintDismissed = false;
    }
    if (ui.fitHintDismissed || std::fabs(ui.fitHintScale - 1.0f) < 0.08f)
        return;
    ImGui::TextColored(theme::Vec(theme::kChanged), "Camera looks made for a %s model (x%.2f)",
                       ui.fitHintScale < 1 ? "taller" : "shorter", ui.fitHintScale);
    if (ImGui::SmallButton("Fit now..."))
        OpenCameraFit(app);
    ImGui::SameLine();
    if (ImGui::SmallButton("Ignore"))
        ui.fitHintDismissed = true;
}

void DrawCameraFit(App& app) {
    UiState& ui = State();
    CameraFit& fit = app.cameraFit;
    if (!ui.showCameraFit) {
        fit.preview = false;
        return;
    }
    if (app.cameraMotion.camera.empty() || app.models.empty()) {
        ui.showCameraFit = false;
        fit.preview = false;
        return;
    }
    ImGui::SetNextWindowSize(ImVec2(430, 0), ImGuiCond_FirstUseEver);
    bool open = true;
    if (!ImGui::Begin("Fit camera to model", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        return;
    }
    ImGui::TextWrapped("Scales the camera's height (aim height and distance) so its shots frame this "
                       "model like the model it was made for. Left / right and front / back stay, so "
                       "the camera still follows the dance across the floor.");
    ImGui::Spacing();
    if (fit.model < 0 || fit.model >= static_cast<int>(app.models.size()))
        AutoCameraFit(app, fit, 0);
    ImGui::SetNextItemWidth(-150);
    if (ImGui::BeginCombo("Model", app.models[static_cast<std::size_t>(fit.model)]->GetModel().name.c_str())) {
        for (std::size_t i = 0; i < app.models.size(); ++i) {
            ImGui::PushID(static_cast<int>(i));
            if (ImGui::Selectable(app.models[i]->GetModel().name.c_str(), fit.model == static_cast<int>(i)))
                AutoCameraFit(app, fit, static_cast<int>(i));
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::Text("Model head height: %.2f", fit.modelHead);
    ImGui::SetNextItemWidth(-150);
    if (ImGui::DragFloat("Camera made for", &fit.cameraHead, 0.05f, 1.0f, 100.0f, "head height %.2f") &&
        fit.cameraHead > 1.0f && fit.modelHead > 1.0f)
        fit.scale = std::clamp(fit.modelHead / fit.cameraHead, 0.3f, 3.0f);
    ImGui::SetItemTooltip("Estimated from where the camera's close shots aim. Drag it if the guess is off.");
    ImGui::Separator();
    ImGui::SetNextItemWidth(-150);
    ImGui::SliderFloat("Height scale", &fit.scale, 0.3f, 2.0f, "x%.2f");
    ImGui::SetNextItemWidth(-150);
    ImGui::DragFloat("Extra height", &fit.offsetY, 0.05f, -50.0f, 50.0f, "%+.2f");
    ImGui::SetItemTooltip("Moves every shot up (+) or down (-) after scaling");
    if (ImGui::Button("Auto"))
        AutoCameraFit(app, fit, fit.model);
    ImGui::SameLine();
    if (ImGui::Button("No change")) {
        fit.scale = 1.0f;
        fit.offsetY = 0.0f;
    }
    ImGui::Separator();
    if (ImGui::RadioButton("All frames", fit.allFrames))
        fit.allFrames = true;
    ImGui::SameLine();
    if (ImGui::RadioButton("Frames", !fit.allFrames))
        fit.allFrames = false;
    if (!fit.allFrames) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70);
        ImGui::InputInt("##start", &fit.start, 0);
        ImGui::SameLine();
        ImGui::TextUnformatted("to");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70);
        ImGui::InputInt("##end", &fit.end, 0);
        fit.start = std::max(fit.start, 0);
        fit.end = std::max(fit.end, fit.start);
    }
    ImGui::Checkbox("Preview", &fit.preview);
    ImGui::SetItemTooltip("Shows the fitted camera in the view (play to check it); untick to compare");
    if (app.cameraEdited)
        ImGui::TextColored(theme::Vec(theme::kChanged), "The view was moved: change the frame to see the camera.");
    ImGui::Spacing();
    if (PrimaryButton("Apply", ImVec2(100, 0))) {
        ApplyCameraFit(app);
        open = false;
    }
    ImGui::SetItemTooltip("Changes the camera keys (Ctrl+Z undoes it; Save camera... keeps a copy)");
    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(100, 0)))
        open = false;
    ImGui::End();
    if (!open) {
        ui.showCameraFit = false;
        fit.preview = false;
    }
}

void DrawScene(App& app) {
    if (!ImGui::Begin(kSceneWindow)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button("Open..."))
        OpenFileDialog(app);
    ImGui::SameLine();
    ImGui::TextDisabled("or drop files");

    ImGui::SeparatorText("Models");
    if (app.models.empty())
        ImGui::TextDisabled("No model loaded");
    int remove = -1;
    for (std::size_t i = 0; i < app.models.size(); ++i) {
        ModelInstance& m = *app.models[i];
        ImGui::PushID(static_cast<int>(i));
        ImGui::Checkbox("##visible", &m.visible);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Visible");
        ImGui::SameLine();
        const bool selected = app.selectedModel == static_cast<int>(i);
        std::string label = m.GetModel().name;
        if (m.HasMotion())
            label += "  [" + std::to_string(m.LastFrame()) + "f]";
        if (ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_AllowOverlap,
                              ImVec2(ImGui::GetContentRegionAvail().x - 28, 0))) {
            if (!selected) {
                app.selectedModel = static_cast<int>(i);
                app.selectedBone = app.selectedMorph = -1;
            }
        }
        if (ImGui::BeginPopupContextItem()) {
            if (ImGui::MenuItem("Save motion..."))
                SaveMotionDialog(app, static_cast<int>(i));
            if (ImGui::MenuItem("Clear motion", nullptr, false, m.HasMotion())) {
                PushUndo(app, static_cast<int>(i));
                m.ClearMotion();
            }
            if (ImGui::MenuItem("Remove model"))
                remove = static_cast<int>(i);
            ImGui::EndPopup();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("x"))
            remove = static_cast<int>(i);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Remove model");
        ImGui::PopID();
    }
    if (remove >= 0)
        RemoveModel(app, remove);
    if (ModelInstance* m = app.SelectedModel()) {
        if (ImGui::Button("Save motion..."))
            SaveMotionDialog(app, app.selectedModel);
        ImGui::SameLine();
        if (ImGui::Button("Clear motion") && m->HasMotion()) {
            PushUndo(app, app.selectedModel);
            m->ClearMotion();
        }
        if (const Retarget* r = m->GetRetarget()) {
            int mapped = 0;
            for (int k : r->source)
                mapped += k >= 0 ? 1 : 0;
            ImGui::TextColored(theme::Vec(theme::kText2), "Bone map: %s (%d bones)", r->mapName.c_str(), mapped);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("This model has no standard MMD bones. Motions are played on it\n"
                                  "through a bone map; its keys use the MMD names.");
            if (ImGui::Button("Use pose as rest")) {
                m->SetRetargetRestFromPose();
                SetStatus(app, "Rest pose for motions set from the current pose");
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Pose the model like a standard MMD model at rest (arms lowered)\n"
                                  "with no motion keys here, then press this: motions are then played\n"
                                  "relative to that pose. Like mmd_tools' \"Treat Current Pose as Rest Pose\".");
            ImGui::SameLine();
            if (ImGui::Button("Automatic rest")) {
                m->ResetRetargetRest();
                SetStatus(app, "Rest pose for motions: automatic");
            }
        }
    }
    if (!app.pendingMotions.empty())
        ImGui::TextColored(theme::Vec(theme::kChanged), "%zu motion(s) wait for a model",
                           app.pendingMotions.size());

    DrawAccessoryList(app);

    ImGui::SeparatorText("Camera");
    if (app.cameraMotion.camera.empty()) {
        ImGui::TextDisabled("No camera keys");
    } else {
        ImGui::Checkbox("Use camera motion", &app.motionCamera);
        ImGui::SameLine();
        ImGui::TextDisabled("(%zu keys)", app.cameraMotion.camera.size());
        if (ImGui::SmallButton("Save camera..."))
            SaveMotionDialog(app, -1);
        ImGui::SameLine();
        if (ImGui::SmallButton("Remove camera")) {
            PushUndo(app, -1);
            app.freeCamera = CurrentCamera(app);
            app.cameraMotion = Motion{};
            app.motionCamera = false;
            app.cameraEdited = false;
        }
        ImGui::SameLine();
        ImGui::BeginDisabled(app.models.empty());
        if (ImGui::SmallButton("Fit to model..."))
            OpenCameraFit(app);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Scale the camera's height to the model, for a camera made for a taller "
                              "or shorter model (close-ups that only show the top of the head)");
        DrawCameraFitHint(app);
    }
    {
        // the view: editing it is an unregistered camera change
        const ViewCamera cur = CurrentCamera(app);
        glm::vec3 target = cur.target;
        glm::vec3 rotDeg = glm::degrees(cur.rotation);
        float distance = cur.distance;
        float fov = cur.fov;
        ImGui::SetNextItemWidth(-70);
        if (ImGui::DragFloat3("Position", &target.x, 0.05f, 0, 0, "%.2f"))
            EditCamera(app).target = target;
        ImGui::SetNextItemWidth(-70);
        if (ImGui::DragFloat3("Rotation", &rotDeg.x, 0.2f, 0, 0, "%.1f"))
            EditCamera(app).rotation = glm::radians(rotDeg);
        ImGui::SetNextItemWidth(-70);
        if (ImGui::DragFloat("Distance", &distance, 0.1f, -10000.0f, 10000.0f, "%.2f"))
            EditCamera(app).distance = distance;
        ImGui::SetNextItemWidth(-70);
        if (ImGui::SliderFloat("FOV", &fov, 1.0f, 125.0f, "%.0f deg"))
            EditCamera(app).fov = fov;
    }
    if (ImGui::SmallButton("Register key"))
        RegisterCameraKey(app);
    ImGui::SetItemTooltip("Register the current view as a camera key at this frame (Ctrl+Enter)");
    ImGui::SameLine();
    ImGui::BeginDisabled(!CameraKeyAtFrame(app));
    if (ImGui::SmallButton("Delete key"))
        DeleteCameraKey(app);
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::SmallButton("Reset view"))
        ResetView(app);
    if (app.cameraEdited) {
        ImGui::TextColored(theme::Vec(theme::kChanged), "View changed (Enter: register)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Revert##cam"))
            app.cameraEdited = false;
    }

    ImGui::SeparatorText("Music");
    if (app.audio.Loaded()) {
        ImGui::TextUnformatted(FileNameOf(app.audio.Path()).c_str());
        ImGui::TextDisabled("%.1f s", app.audio.Duration());
        if (ImGui::SmallButton("Remove music"))
            app.audio.Unload();
    } else {
        ImGui::TextDisabled("No music");
    }

    ImGui::SeparatorText("Display");
    if (ImGui::Checkbox("Physics", &app.physics) && app.physics)
        ResetAllPhysics(app);
    ImGui::SameLine();
    ImGui::Checkbox("Bones", &app.showBones);
    ImGui::Checkbox("Edges", &app.options.edges);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1);
    ImGui::BeginDisabled(!app.options.edges);
    if (ImGui::SliderFloat("##edgescale", &app.options.edgeScale, 0.0f, 3.0f, "thickness %.2fx"))
        ImGui::MarkIniSettingsDirty();
    ImGui::EndDisabled();
    ImGui::Checkbox("Shadow", &app.options.groundShadow);
    ImGui::SameLine();
    ImGui::Checkbox("Grid", &app.options.grid);
    ImGui::Checkbox("Self shadow", &app.options.selfShadow);
    ImGui::ColorEdit3("Light", &app.options.lightColor.x, ImGuiColorEditFlags_NoInputs);
    ImGui::SameLine();
    if (ImGui::ColorEdit3("Background", &app.options.background.x, ImGuiColorEditFlags_NoInputs))
        ImGui::MarkIniSettingsDirty();
    ImGui::SameLine();
    if (ImGui::SmallButton("White")) {
        app.options.background = glm::vec3(1.0f);
        ImGui::MarkIniSettingsDirty();
    }
    ImGui::SetNextItemWidth(-90);
    ImGui::DragFloat3("Light dir", &app.options.lightDirection.x, 0.01f, -1.0f, 1.0f, "%.2f");
    if (ImGui::SmallButton("Default light")) {
        const RenderOptions d;
        app.options.lightColor = d.lightColor;
        app.options.lightDirection = d.lightDirection;
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Bones panel (tree) and bone inspector
// ---------------------------------------------------------------------------

bool BoneShown(const Bone& b, bool onlyOperable) {
    if (!onlyOperable)
        return true;
    return (b.flags & kBoneVisible) && (b.flags & (kBoneOperable | kBoneRotatable | kBoneTranslatable));
}

void BoneTreeNode(App& app, ModelInstance& inst, int bone, const std::set<int>& keyed,
                  const std::vector<bool>& openPath, int depth) {
    UiState& ui = State();
    const Model& m = inst.GetModel();
    const Bone& b = m.bones[static_cast<std::size_t>(bone)];
    const auto& children = inst.Nodes()[static_cast<std::size_t>(bone)].children;
    const bool shown = BoneShown(b, ui.onlyOperable);
    if (!shown) {
        // hidden helper bone: still show its visible descendants
        for (int c : children)
            BoneTreeNode(app, inst, c, keyed, openPath, depth);
        return;
    }
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children.empty())
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    if (app.selectedBone == bone)
        flags |= ImGuiTreeNodeFlags_Selected;
    if (depth < 6)
        ImGui::SetNextItemOpen(true, ImGuiCond_Once);
    if (ui.scrollToBone && openPath[static_cast<std::size_t>(bone)])
        ImGui::SetNextItemOpen(true);

    std::string label = BoneLabel(m, bone);
    if (keyed.count(bone))
        label = "◆ " + label;
    if (inst.HasBoneOverride(bone))
        label += " *";
    const bool overridden = inst.HasBoneOverride(bone);
    if (overridden)
        ImGui::PushStyleColor(ImGuiCol_Text, theme::Vec(theme::kChanged));
    const bool open = ImGui::TreeNodeEx(reinterpret_cast<void*>(static_cast<intptr_t>(bone + 1)),
                                        flags, "%s", label.c_str());
    if (overridden)
        ImGui::PopStyleColor();
    if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) {
        app.selectedBone = bone;
        ui.eulerBone = -1;
    }
    if (ui.scrollToBone && app.selectedBone == bone) {
        ImGui::SetScrollHereY(0.4f);
        ui.scrollToBone = false;
    }
    if (open && !children.empty()) {
        for (int c : children)
            BoneTreeNode(app, inst, c, keyed, openPath, depth + 1);
        ImGui::TreePop();
    }
}

void DrawBones(App& app) {
    UiState& ui = State();
    if (!ImGui::Begin(kBonesWindow)) {
        ImGui::End();
        return;
    }
    ModelInstance* inst = app.SelectedModel();
    if (!inst) {
        ImGui::TextDisabled("Select a model");
        ImGui::End();
        return;
    }
    const Model& m = inst->GetModel();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##bonefilter", "Search bones", ui.boneFilter, sizeof ui.boneFilter);
    ImGui::Checkbox("Only posable bones", &ui.onlyOperable);

    const std::uint32_t f = CurrentIntFrame(app);
    std::set<int> keyed;
    for (std::size_t i = 0; i < m.bones.size(); ++i) {
        if (HasKeyAt(inst->BoneKeyFrames(static_cast<int>(i)), f))
            keyed.insert(static_cast<int>(i));
    }

    ImGui::BeginChild("##bonelist", ImVec2(0, 0), ImGuiChildFlags_Borders);
    if (ui.boneFilter[0]) {
        for (std::size_t i = 0; i < m.bones.size(); ++i) {
            const int b = static_cast<int>(i);
            if (!BoneShown(m.bones[i], ui.onlyOperable) || !ContainsIgnoreCase(m.bones[i].name, ui.boneFilter))
                continue;
            std::string label = (keyed.count(b) ? "◆ " : "") + BoneLabel(m, b);
            ImGui::PushID(b);
            if (ImGui::Selectable(label.c_str(), app.selectedBone == b)) {
                app.selectedBone = b;
                ui.eulerBone = -1;
            }
            ImGui::PopID();
        }
        ui.scrollToBone = false;
    } else {
        std::vector<bool> openPath(m.bones.size(), false);
        if (ui.scrollToBone && app.selectedBone >= 0) {
            int p = m.bones[static_cast<std::size_t>(app.selectedBone)].parent;
            int guard = 0;
            while (p >= 0 && guard++ < 1024) {
                openPath[static_cast<std::size_t>(p)] = true;
                p = m.bones[static_cast<std::size_t>(p)].parent;
            }
        }
        for (std::size_t i = 0; i < m.bones.size(); ++i) {
            const int parent = m.bones[i].parent;
            if (parent < 0 || parent == static_cast<int>(i))
                BoneTreeNode(app, *inst, static_cast<int>(i), keyed, openPath, 0);
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

void DrawInspector(App& app) {
    UiState& ui = State();
    if (!ImGui::Begin(kInspectorWindow)) {
        ImGui::End();
        return;
    }
    ModelInstance* inst = app.SelectedModel();
    if (!inst || app.selectedBone < 0 ||
        app.selectedBone >= static_cast<int>(inst->GetModel().bones.size())) {
        ImGui::TextDisabled("Select a bone (list or click a dot in the view)");
        ImGui::End();
        return;
    }
    const int bone = app.selectedBone;
    const Model& m = inst->GetModel();
    const Bone& b = m.bones[static_cast<std::size_t>(bone)];
    ImGui::TextUnformatted(BoneLabel(m, bone).c_str());
    std::string tags;
    if (b.flags & kBoneRotatable) tags += "rotate ";
    if (b.flags & kBoneTranslatable) tags += "move ";
    if (b.flags & kBoneIK) tags += "IK ";
    if (b.appendParent >= 0) tags += "append ";
    for (const auto& rb : m.rigidBodies) {
        if (rb.bone == bone && rb.mode != 0) {
            tags += "physics ";
            break;
        }
    }
    ImGui::TextDisabled("#%d  %s", bone, tags.c_str());

    const std::uint32_t f = CurrentIntFrame(app);
    const auto frames = inst->BoneKeyFrames(bone);
    const bool keyHere = HasKeyAt(frames, f);
    const bool overridden = inst->HasBoneOverride(bone);
    if (overridden)
        ImGui::TextColored(theme::Vec(theme::kChanged), "Changed (not registered)");
    else if (keyHere)
        ImGui::TextColored(theme::Vec(theme::kText2), "Key at frame %u", f);
    else
        ImGui::TextDisabled("%zu key(s) on this bone", frames.size());

    BonePose pose = inst->CurrentBonePose(bone);
    bool changed = false;

    ImGui::BeginDisabled(!(b.flags & kBoneTranslatable));
    ImGui::SetNextItemWidth(-70);
    if (ImGui::DragFloat3("Move", &pose.translate.x, 0.02f, 0, 0, "%.3f"))
        changed = true;
    if (ImGui::IsItemActivated())
        BeginPoseEdit(app);
    ImGui::EndDisabled();

    // Euler angles (degrees); cached while dragging so they don't flip.
    bool rotationActive = false;
    ImGui::BeginDisabled(!(b.flags & kBoneRotatable));
    if (ui.eulerBone != bone)
        ui.euler = glm::degrees(glm::eulerAngles(pose.rotate));
    ImGui::SetNextItemWidth(-70);
    if (ImGui::DragFloat3("Rotate", &ui.euler.x, 0.5f, -360.0f, 360.0f, "%.1f")) {
        pose.rotate = glm::normalize(glm::quat(glm::radians(ui.euler)));
        changed = true;
    }
    if (ImGui::IsItemActivated())
        BeginPoseEdit(app);
    rotationActive = ImGui::IsItemActive();
    ImGui::EndDisabled();
    ui.eulerBone = rotationActive ? bone : -1;

    if (changed)
        inst->SetBoneOverride(bone, pose);

    if (ImGui::Button("Register key")) {
        PushUndo(app, app.selectedModel);
        inst->SetBoneKey(bone, f, inst->CurrentBonePose(bone));
        inst->ClearBoneOverride(bone);
        SetStatus(app, "Registered " + BoneLabel(m, bone) + " at frame " + std::to_string(f));
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!keyHere);
    if (ImGui::Button("Delete key"))
        DeleteSelectedBoneKey(app);
    ImGui::EndDisabled();
    if (ImGui::Button("Reset pose")) {
        BeginPoseEdit(app);
        inst->SetBoneOverride(bone, BonePose{});
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!overridden);
    if (ImGui::Button("Revert")) {
        BeginPoseEdit(app);
        inst->ClearBoneOverride(bone);
    }
    ImGui::EndDisabled();
    ImGui::Checkbox("Gizmo local axes (X)", &ui.gizmoLocal);
    if (ImGui::ArrowButton("##prevkey", ImGuiDir_Left))
        JumpToKey(app, false);
    ImGui::SameLine();
    ImGui::TextUnformatted("key");
    ImGui::SameLine();
    if (ImGui::ArrowButton("##nextkey", ImGuiDir_Right))
        JumpToKey(app, true);
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Morph panel
// ---------------------------------------------------------------------------

void DrawMorphs(App& app) {
    UiState& ui = State();
    if (!ImGui::Begin(kMorphsWindow)) {
        ImGui::End();
        return;
    }
    ModelInstance* inst = app.SelectedModel();
    if (!inst) {
        ImGui::TextDisabled("Select a model");
        ImGui::End();
        return;
    }
    const Model& m = inst->GetModel();
    ImGui::SetNextItemWidth(-1);
    ImGui::InputTextWithHint("##morphfilter", "Search morphs", ui.morphFilter, sizeof ui.morphFilter);
    const std::uint32_t f = CurrentIntFrame(app);
    static const char* kPanels[] = {"System", "Eyebrow", "Eye", "Mouth", "Other"};
    ImGui::BeginChild("##morphlist", ImVec2(0, 0), ImGuiChildFlags_Borders);
    for (int panel = 1; panel <= 5; ++panel) {
        const int p = panel % 5; // order: eyebrow, eye, mouth, other, system
        bool any = false;
        for (const auto& mo : m.morphs)
            any = any || ((mo.panel > 4 ? 4 : mo.panel) == p && ContainsIgnoreCase(mo.name, ui.morphFilter));
        if (!any)
            continue;
        if (!ImGui::CollapsingHeader(kPanels[p], p == 0 ? 0 : ImGuiTreeNodeFlags_DefaultOpen))
            continue;
        for (std::size_t i = 0; i < m.morphs.size(); ++i) {
            const Morph& mo = m.morphs[i];
            if ((mo.panel > 4 ? 4 : mo.panel) != p || !ContainsIgnoreCase(mo.name, ui.morphFilter))
                continue;
            const int idx = static_cast<int>(i);
            ImGui::PushID(idx);
            float w = inst->CurrentMorphWeight(idx);
            const bool over = inst->HasMorphOverride(idx);
            const bool keyHere = HasKeyAt(inst->MorphKeyFrames(idx), f);
            if (over)
                ImGui::PushStyleColor(ImGuiCol_Text, theme::Vec(theme::kChanged));
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
            if (ImGui::SliderFloat("##w", &w, 0.0f, 1.0f, "%.2f"))
                inst->SetMorphOverride(idx, w);
            if (ImGui::IsItemActivated()) {
                app.selectedMorph = idx;
                BeginPoseEdit(app);
            }
            ImGui::SameLine();
            std::string label = (keyHere ? "◆ " : "") + mo.name;
            if (ImGui::Selectable(label.c_str(), app.selectedMorph == idx))
                app.selectedMorph = idx;
            if (over)
                ImGui::PopStyleColor();
            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Register key")) {
                    PushUndo(app, app.selectedModel);
                    inst->SetMorphKey(idx, f, inst->CurrentMorphWeight(idx));
                    inst->ClearMorphOverride(idx);
                }
                if (ImGui::MenuItem("Delete key at frame", nullptr, false, keyHere)) {
                    PushUndo(app, app.selectedModel);
                    inst->DeleteMorphKey(idx, f);
                }
                if (ImGui::MenuItem("Revert", nullptr, false, over)) {
                    BeginPoseEdit(app);
                    inst->ClearMorphOverride(idx);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Timeline
// ---------------------------------------------------------------------------

void DrawDiamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col, bool filled) {
    const ImVec2 a(c.x, c.y - r), b(c.x + r, c.y), d(c.x, c.y + r), e(c.x - r, c.y);
    if (filled)
        dl->AddQuadFilled(a, b, d, e, col);
    else
        dl->AddQuad(a, b, d, e, col, 1.5f);
}

struct TlRow {
    RowKind kind;
    int index;
    std::string label;
    std::vector<std::uint32_t> frames;
    ImU32 color;
};

std::vector<TlRow> BuildTimelineRows(App& app) {
    std::vector<TlRow> rows;
    {
        TlRow cam{RowKind::Camera, -1, "Camera", {}, theme::kText2};
        for (const auto& k : app.cameraMotion.camera)
            cam.frames.push_back(k.frame);
        rows.push_back(std::move(cam));
    }
    for (std::size_t i = 0; i < app.accessories.size(); ++i) {
        const Accessory& a = *app.accessories[i];
        TlRow r{RowKind::Accessory, static_cast<int>(i), a.name, {}, theme::kText2};
        for (const auto& k : a.keys)
            r.frames.push_back(k.frame);
        rows.push_back(std::move(r));
    }
    ModelInstance* inst = app.SelectedModel();
    if (!inst)
        return rows;
    const Model& m = inst->GetModel();
    const Motion& mo = inst->GetMotion();
    TlRow sum{RowKind::Summary, -1, m.name, {}, theme::kText2};
    for (const auto& [name, keys] : mo.bones)
        for (const auto& k : keys)
            sum.frames.push_back(k.frame);
    for (const auto& [name, keys] : mo.morphs)
        for (const auto& k : keys)
            sum.frames.push_back(k.frame);
    std::sort(sum.frames.begin(), sum.frames.end());
    sum.frames.erase(std::unique(sum.frames.begin(), sum.frames.end()), sum.frames.end());
    rows.push_back(std::move(sum));
    for (std::size_t i = 0; i < m.bones.size(); ++i) {
        const int b = static_cast<int>(i);
        auto it = mo.bones.find(inst->BoneTrackName(b));
        const bool keyed = it != mo.bones.end() && !it->second.empty();
        if (!keyed && b != app.selectedBone)
            continue;
        TlRow r{RowKind::Bone, b, BoneLabel(m, b), {}, theme::kText2};
        if (keyed)
            for (const auto& k : it->second)
                r.frames.push_back(k.frame);
        rows.push_back(std::move(r));
    }
    for (std::size_t i = 0; i < m.morphs.size(); ++i) {
        const int mi = static_cast<int>(i);
        auto it = mo.morphs.find(inst->MorphTrackName(mi));
        const bool keyed = it != mo.morphs.end() && !it->second.empty();
        if (!keyed && mi != app.selectedMorph)
            continue;
        TlRow r{RowKind::Morph, mi, m.morphs[i].name, {}, theme::kText2};
        if (keyed)
            for (const auto& k : it->second)
                r.frames.push_back(k.frame);
        rows.push_back(std::move(r));
    }
    return rows;
}

void DrawTimeline(App& app) {
    UiState& ui = State();
    if (!ImGui::Begin(kTimelineWindow)) {
        ImGui::End();
        return;
    }
    ImGuiIO& io = ImGui::GetIO();
    // ---- transport ---------------------------------------------------------
    if (ImGui::Button("|<"))
        Seek(app, 0);
    ImGui::SameLine();
    if (ImGui::Button("<")) {
        if (app.playing)
            SetPlaying(app, false);
        Seek(app, std::floor(app.frame) - 1);
    }
    ImGui::SameLine();
    if (PrimaryButton(app.playing ? "Pause" : "Play", ImVec2(64, 0)))
        SetPlaying(app, !app.playing);
    ImGui::SameLine();
    if (ImGui::Button(">")) {
        if (app.playing)
            SetPlaying(app, false);
        Seek(app, std::floor(app.frame) + 1);
    }
    ImGui::SameLine();
    if (ImGui::Button(">|"))
        Seek(app, LastFrame(app));
    ImGui::SameLine();
    int frameInt = static_cast<int>(CurrentIntFrame(app));
    ImGui::SetNextItemWidth(80);
    if (ImGui::InputInt("##frame", &frameInt, 0, 0, ImGuiInputTextFlags_EnterReturnsTrue)) {
        if (app.playing)
            SetPlaying(app, false);
        Seek(app, frameInt);
    }
    ImGui::SameLine();
    ImGui::Text("/ %d", static_cast<int>(LastFrame(app)));
    ImGui::SameLine();
    ImGui::Checkbox("Loop", &app.loop);
    ImGui::SameLine();
    if (ImGui::Button(app.loopIn >= 0 ? "In*" : "In"))
        SetLoopPoint(app, true);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(app.loopIn >= 0 ? "Loop starts at frame %d (I; again at that frame: clear)"
                                          : "Start the loop at this frame (I)",
                          app.loopIn);
    ImGui::SameLine(0, 4);
    if (ImGui::Button(app.loopOut >= 0 ? "Out*" : "Out"))
        SetLoopPoint(app, false);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip(app.loopOut >= 0 ? "Loop ends at frame %d (O; again at that frame: clear)"
                                           : "End the loop at this frame (O)",
                          app.loopOut);
    ImGui::SameLine();
    bool anyOverride = false;
    for (auto& m : app.models)
        anyOverride = anyOverride || m->HasOverrides();
    for (auto& a : app.accessories)
        anyOverride = anyOverride || a->edited;
    anyOverride = anyOverride || app.cameraEdited;
    ImGui::BeginDisabled(!anyOverride);
    if (anyOverride ? PrimaryButton("Register (Enter)") : ImGui::Button("Register (Enter)"))
        RegisterAll(app);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(ui.tlSel.empty());
    if (ImGui::Button("Delete keys"))
        EditSelectedKeys(app, 0, true);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(app.undo.empty());
    if (ImGui::Button("Undo"))
        Undo(app);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::BeginDisabled(app.redo.empty());
    if (ImGui::Button("Redo"))
        Redo(app);
    ImGui::EndDisabled();
    if (!app.status.empty() && NowSeconds() - app.statusTime < 8.0) {
        ImGui::SameLine(0, 16);
        ImGui::AlignTextToFramePadding();
        theme::MetaText(theme::kText2, app.status.c_str());
    }

    if (ui.tlSelModel != app.selectedModel || ui.tlSelAccessories != app.accessories.size()) {
        ui.tlSel.clear();
        ui.tlSelModel = app.selectedModel;
        ui.tlSelAccessories = app.accessories.size();
    }
    const std::vector<TlRow> rows = BuildTimelineRows(app);

    // ---- geometry ----------------------------------------------------------
    const float last = static_cast<float>(std::max(LastFrame(app), 30.0));
    if (ui.tlSpan <= 0)
        ui.tlSpan = std::min(last + 30.0f, 600.0f);
    const float labelW = 172.0f, rulerH = 24.0f, rowH = 20.0f, scrollH = 16.0f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos();
    const float width = std::max(ImGui::GetContentRegionAvail().x, labelW + 60);
    const float x0 = p0.x + labelW, x1 = p0.x + width;
    const float pxPerFrame = (x1 - x0) / ui.tlSpan;
    auto toX = [&](float frame) { return x0 + (frame - ui.tlStart) * pxPerFrame; };
    auto toFrame = [&](float x) { return ui.tlStart + (x - x0) / pxPerFrame; };
    auto zoomAt = [&](float mx, float wheel) {
        const float at = toFrame(mx);
        ui.tlSpan = std::clamp(ui.tlSpan * std::pow(0.85f, wheel), 20.0f, 100000.0f);
        ui.tlStart = at - (mx - x0) / ((x1 - x0) / ui.tlSpan);
    };
    if (app.playing && (app.frame < ui.tlStart || app.frame > ui.tlStart + ui.tlSpan * 0.95f))
        ui.tlStart = static_cast<float>(app.frame) - ui.tlSpan * 0.05f;

    // ---- ruler (click / drag to scrub, wheel to zoom) -----------------------
    ImGui::InvisibleButton("##ruler", ImVec2(width, rulerH));
    const bool rulerHovered = ImGui::IsItemHovered();
    if (ImGui::IsItemActive() && io.MousePos.x >= x0 - 2) {
        const double target = std::max(0.0, std::round(static_cast<double>(toFrame(io.MousePos.x))));
        if (app.playing)
            SetPlaying(app, false);
        if (target != std::round(app.frame))
            Seek(app, target);
    }
    if (rulerHovered && io.MousePos.x >= x0 - 2)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (rulerHovered && io.MouseWheel != 0)
        zoomAt(io.MousePos.x, io.MouseWheel);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(x1, p0.y + rulerH), theme::kDeep);
    static const int kSteps[] = {1, 2, 5, 10, 15, 30, 60, 150, 300, 600, 1500, 3000, 6000};
    int step = kSteps[0];
    for (int s : kSteps) {
        step = s;
        if (static_cast<float>(s) * pxPerFrame >= 60.0f)
            break;
    }
    dl->PushClipRect(ImVec2(x0, p0.y), ImVec2(x1, p0.y + rulerH), true);
    // loop range: a quiet band with accent brackets at its ends
    if (app.loopIn >= 0 || app.loopOut >= 0) {
        const float a = toX(static_cast<float>(std::max(app.loopIn, 0)));
        const float b = app.loopOut >= 0 ? toX(static_cast<float>(app.loopOut)) : toX(last);
        dl->AddRectFilled(ImVec2(a, p0.y), ImVec2(b, p0.y + rulerH), theme::Rgb(255, 111, 145, app.loop ? 40 : 16));
        if (app.loopIn >= 0)
            dl->AddLine(ImVec2(a, p0.y), ImVec2(a, p0.y + rulerH), theme::kAccent, 2.0f);
        if (app.loopOut >= 0)
            dl->AddLine(ImVec2(b, p0.y), ImVec2(b, p0.y + rulerH), theme::kAccent, 2.0f);
    }
    ImGui::PushFont(nullptr, theme::kFontMeta);
    const float metaY = p0.y + (rulerH - 6 - ImGui::GetFontSize()) * 0.5f;
    for (int t = std::max(0, static_cast<int>(std::floor(ui.tlStart / step)) * step);
         t <= ui.tlStart + ui.tlSpan; t += step) {
        const float x = toX(static_cast<float>(t));
        dl->AddLine(ImVec2(x, p0.y + rulerH - 6), ImVec2(x, p0.y + rulerH), theme::kMuted);
        char buf[16];
        std::snprintf(buf, sizeof buf, "%d", t);
        dl->AddText(ImVec2(x + 4, metaY), theme::kMuted, buf);
    }
    const float phx = toX(static_cast<float>(app.frame));
    DrawDiamond(dl, ImVec2(phx, p0.y + rulerH - 8), 6, theme::kAccent, true);
    dl->PopClipRect();
    dl->AddText(ImVec2(p0.x + 8, metaY), theme::kMuted, "frame");
    ImGui::PopFont();

    // ---- key rows (scrolls vertically) --------------------------------------
    const float rowsAvail = std::max(ImGui::GetContentRegionAvail().y - scrollH - 4, rowH * 2);
    ImGui::BeginChild("##tlrows", ImVec2(width, rowsAvail), ImGuiChildFlags_None,
                      io.KeyCtrl ? ImGuiWindowFlags_NoScrollWithMouse : 0);
    const ImVec2 r0 = ImGui::GetCursorScreenPos();
    const float contentH = std::max(rowH * static_cast<float>(rows.size()), rowsAvail);
    ImGui::InvisibleButton("##keys", ImVec2(width, contentH),
                           ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                               ImGuiButtonFlags_MouseButtonMiddle);
    const bool keysHovered = ImGui::IsItemHovered();
    ImDrawList* kl = ImGui::GetWindowDrawList();
    const ImVec2 clipMin = ImGui::GetWindowPos();
    const ImVec2 clipMax(clipMin.x + ImGui::GetWindowSize().x, clipMin.y + ImGui::GetWindowSize().y);
    const ImVec2 mp = io.MousePos;

    auto rowAt = [&](float y) -> int {
        const int r = static_cast<int>(std::floor((y - r0.y) / rowH));
        return r >= 0 && r < static_cast<int>(rows.size()) ? r : -1;
    };
    auto keyAt = [&](ImVec2 p, TlSel& out) -> bool {
        const int r = rowAt(p.y);
        if (r < 0 || p.x < x0 - 6)
            return false;
        float best = 6.0f;
        bool found = false;
        for (std::uint32_t f : rows[static_cast<std::size_t>(r)].frames) {
            const float d = std::fabs(toX(static_cast<float>(f)) - p.x);
            if (d <= best) {
                best = d;
                out = {rows[static_cast<std::size_t>(r)].kind, rows[static_cast<std::size_t>(r)].index, f};
                found = true;
            }
        }
        return found;
    };

    // ---- mouse --------------------------------------------------------------
    const bool nearPlayhead = keysHovered && mp.x >= x0 - 2 && std::fabs(mp.x - phx) <= 5.0f;
    if (nearPlayhead || ui.tlDrag == 4)
        ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
    if (keysHovered && ui.tlDrag == 0) {
        if (ImGui::IsMouseClicked(0) && nearPlayhead) {
            ui.tlDrag = 4; // grab the red frame line
        } else if (ImGui::IsMouseClicked(0)) {
            TlSel hit{};
            const int r = rowAt(mp.y);
            if (mp.x < x0 && r >= 0) {
                // row label: select that bone / morph
                const TlRow& row = rows[static_cast<std::size_t>(r)];
                if (row.kind == RowKind::Bone)
                    SelectBone(app, row.index);
                else if (row.kind == RowKind::Morph)
                    app.selectedMorph = row.index;
                else if (row.kind == RowKind::Accessory)
                    app.selectedAccessory = row.index;
            } else if (keyAt(mp, hit)) {
                if (io.KeyCtrl) {
                    if (!ui.tlSel.erase(hit))
                        ui.tlSel.insert(hit);
                } else if (!ui.tlSel.count(hit)) {
                    if (!io.KeyShift)
                        ui.tlSel.clear();
                    ui.tlSel.insert(hit);
                }
                ui.tlDrag = 1;
                ui.tlDragStartX = mp.x;
                ui.tlMoveDelta = 0;
                ui.tlClickedKey = true;
                ui.tlClickKey = hit;
            } else {
                if (!io.KeyCtrl && !io.KeyShift)
                    ui.tlSel.clear();
                ui.tlDrag = 2;
                ui.tlBoxStart = mp;
            }
        } else if (ImGui::IsMouseClicked(1) || ImGui::IsMouseClicked(2)) {
            ui.tlDrag = 3;
            ui.tlDragStartX = mp.x;
            ui.tlPanStart = ui.tlStart;
        }
    }
    if (keysHovered && io.KeyCtrl && io.MouseWheel != 0)
        zoomAt(mp.x, io.MouseWheel);
    if (keysHovered && io.MouseWheelH != 0)
        ui.tlStart += io.MouseWheelH * ui.tlSpan * 0.1f;

    const bool anyDown = ImGui::IsMouseDown(0) || ImGui::IsMouseDown(1) || ImGui::IsMouseDown(2);
    if (ui.tlDrag == 1) {
        ui.tlMoveDelta = static_cast<int>(std::lround((mp.x - ui.tlDragStartX) / pxPerFrame));
        if (!ImGui::IsMouseDown(0)) {
            if (ui.tlMoveDelta != 0) {
                EditSelectedKeys(app, ui.tlMoveDelta, false);
            } else if (ui.tlClickedKey && !io.KeyCtrl) {
                // plain click on a key: go to it (and its bone / morph)
                if (app.playing)
                    SetPlaying(app, false);
                Seek(app, ui.tlClickKey.frame);
                if (ui.tlClickKey.kind == RowKind::Bone && app.selectedBone != ui.tlClickKey.index)
                    SelectBone(app, ui.tlClickKey.index);
                if (ui.tlClickKey.kind == RowKind::Morph)
                    app.selectedMorph = ui.tlClickKey.index;
                if (ui.tlClickKey.kind == RowKind::Accessory)
                    app.selectedAccessory = ui.tlClickKey.index;
                ui.curveCamera = ui.tlClickKey.kind == RowKind::Camera;
            }
            ui.tlDrag = 0;
            ui.tlMoveDelta = 0;
            ui.tlClickedKey = false;
        }
    } else if (ui.tlDrag == 2) {
        const bool moved = std::fabs(mp.x - ui.tlBoxStart.x) + std::fabs(mp.y - ui.tlBoxStart.y) > 4;
        if (!ImGui::IsMouseDown(0)) {
            if (moved) {
                const float bx0 = std::min(mp.x, ui.tlBoxStart.x), bx1 = std::max(mp.x, ui.tlBoxStart.x);
                const float by0 = std::min(mp.y, ui.tlBoxStart.y), by1 = std::max(mp.y, ui.tlBoxStart.y);
                for (std::size_t r = 0; r < rows.size(); ++r) {
                    const float cy = r0.y + rowH * (static_cast<float>(r) + 0.5f);
                    if (cy < by0 || cy > by1)
                        continue;
                    for (std::uint32_t f : rows[r].frames) {
                        const float x = toX(static_cast<float>(f));
                        if (x >= bx0 && x <= bx1)
                            ui.tlSel.insert({rows[r].kind, rows[r].index, f});
                    }
                }
            } else if (ui.tlBoxStart.x >= x0) {
                if (app.playing)
                    SetPlaying(app, false);
                Seek(app, std::max(0.0, std::round(static_cast<double>(toFrame(ui.tlBoxStart.x)))));
            }
            ui.tlDrag = 0;
        }
    } else if (ui.tlDrag == 4) {
        const double target = std::max(0.0, std::round(static_cast<double>(toFrame(mp.x))));
        if (app.playing)
            SetPlaying(app, false);
        if (target != std::round(app.frame))
            Seek(app, target);
        // keep the line in view while dragging past the edges
        if (mp.x > x1 - 10)
            ui.tlStart += ui.tlSpan * 0.01f;
        else if (mp.x < x0 + 10 && ui.tlStart > 0)
            ui.tlStart -= ui.tlSpan * 0.01f;
        if (!ImGui::IsMouseDown(0))
            ui.tlDrag = 0;
    } else if (ui.tlDrag == 3) {
        ui.tlStart = ui.tlPanStart - (mp.x - ui.tlDragStartX) / pxPerFrame;
        if (!anyDown)
            ui.tlDrag = 0;
    }
    ui.tlStart = std::max(ui.tlStart, -5.0f);

    // ---- draw rows ----------------------------------------------------------
    const std::uint32_t cur = CurrentIntFrame(app);
    for (std::size_t r = 0; r < rows.size(); ++r) {
        const float y = r0.y + rowH * static_cast<float>(r);
        if (y + rowH < clipMin.y || y > clipMax.y)
            continue;
        const TlRow& row = rows[r];
        const bool selRow = (row.kind == RowKind::Bone && row.index == app.selectedBone) ||
                            (row.kind == RowKind::Morph && row.index == app.selectedMorph) ||
                            (row.kind == RowKind::Accessory && row.index == app.selectedAccessory);
        ImU32 bg = r % 2 ? theme::kPanel : theme::kField;
        if (selRow)
            bg = theme::kRaised;
        kl->AddRectFilled(ImVec2(p0.x, y), ImVec2(x1, y + rowH - 1), bg);
        kl->PushClipRect(ImVec2(p0.x, y), ImVec2(x0 - 4, y + rowH), true);
        const float indent = row.kind == RowKind::Bone || row.kind == RowKind::Morph ? 16.0f : 6.0f;
        const ImU32 textCol = row.kind == RowKind::Morph       ? theme::kText2
                              : row.kind == RowKind::Accessory ? theme::kText
                                                               : theme::kText;
        kl->AddText(ImVec2(p0.x + indent, y + (rowH - ImGui::GetFontSize()) * 0.5f), textCol, row.label.c_str());
        kl->PopClipRect();
        kl->PushClipRect(ImVec2(x0, y), ImVec2(x1, y + rowH), true);
        // frame grid every `step`
        for (int t = std::max(0, static_cast<int>(std::floor(ui.tlStart / step)) * step);
             t <= ui.tlStart + ui.tlSpan; t += step) {
            const float x = toX(static_cast<float>(t));
            kl->AddLine(ImVec2(x, y), ImVec2(x, y + rowH), theme::kGrid);
        }
        for (std::uint32_t f : row.frames) {
            const float x = toX(static_cast<float>(f));
            if (x < x0 - 6 || x > x1 + 6)
                continue;
            const bool sel = ui.tlSel.count({row.kind, row.index, f}) > 0;
            const ImVec2 c(x, y + rowH * 0.5f);
            if (sel) {
                DrawDiamond(kl, c, 5.5f, theme::kAccent, true);
                if (ui.tlDrag == 1 && ui.tlMoveDelta != 0) {
                    const float gx = toX(static_cast<float>(std::max<std::int64_t>(0, static_cast<std::int64_t>(f) + ui.tlMoveDelta)));
                    DrawDiamond(kl, ImVec2(gx, c.y), 5.5f, theme::kAccent, false);
                }
            } else {
                // small when keys sit close together, so a key per frame stays a row of
                // diamonds instead of becoming a solid bar
                DrawDiamond(kl, c, std::clamp(pxPerFrame * 0.42f, 2.5f, 4.5f), row.color, f == cur);
            }
        }
        kl->PopClipRect();
    }
    // playhead and end-of-motion shade
    kl->PushClipRect(ImVec2(x0, clipMin.y), ImVec2(x1, clipMax.y), true);
    const float endX = toX(last);
    kl->AddRectFilled(ImVec2(endX, clipMin.y), ImVec2(x1, clipMax.y), IM_COL32(0, 0, 0, 50));
    const bool hotLine = nearPlayhead || ui.tlDrag == 4;
    kl->AddLine(ImVec2(phx, clipMin.y), ImVec2(phx, clipMax.y), theme::kAccent, hotLine ? 3.5f : 2.0f);
    if (ui.tlDrag == 2) {
        const bool moved = std::fabs(mp.x - ui.tlBoxStart.x) + std::fabs(mp.y - ui.tlBoxStart.y) > 4;
        if (moved) {
            kl->AddRectFilled(ui.tlBoxStart, mp, theme::Rgb(236, 236, 240, 16));
            kl->AddRect(ui.tlBoxStart, mp, theme::Rgb(236, 236, 240, 90));
        }
    }
    if (ui.tlDrag == 1 && ui.tlMoveDelta != 0) {
        char buf[32];
        std::snprintf(buf, sizeof buf, "%+d", ui.tlMoveDelta);
        kl->AddText(ImVec2(mp.x + 12, mp.y - 18), theme::kAccent, buf);
    }
    kl->PopClipRect();
    kl->AddLine(ImVec2(x0, clipMin.y), ImVec2(x0, clipMax.y), theme::kLine);
    ImGui::EndChild();

    // ---- horizontal scroll bar ----------------------------------------------
    ImGui::SetNextItemWidth(width - 70);
    float start = ui.tlStart;
    const float maxStart = std::max(last + 30.0f - ui.tlSpan, 0.0f);
    if (ImGui::SliderFloat("##tlscroll", &start, -5.0f, std::max(maxStart, start), ""))
        ui.tlStart = start;
    ImGui::SameLine();
    if (ImGui::SmallButton("-"))
        ui.tlSpan = std::min(ui.tlSpan * 1.25f, 100000.0f);
    ImGui::SameLine();
    if (ImGui::SmallButton("+"))
        ui.tlSpan = std::max(ui.tlSpan * 0.8f, 20.0f);
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Interpolation curve editor
// ---------------------------------------------------------------------------

void DrawCurveEditor(App& app) {
    UiState& ui = State();
    if (!ImGui::Begin(kCurveWindow)) {
        ImGui::End();
        return;
    }
    const std::uint32_t f = CurrentIntFrame(app);
    ModelInstance* inst = app.SelectedModel();

    // the key at this frame owns the curve of the segment that ends here
    BoneKey* boneKey = nullptr;
    std::uint32_t bonePrev = 0;
    if (inst && app.selectedBone >= 0) {
        auto it = inst->EditMotion().bones.find(inst->BoneTrackName(app.selectedBone));
        if (it != inst->EditMotion().bones.end()) {
            for (std::size_t i = 0; i < it->second.size(); ++i) {
                if (it->second[i].frame == f) {
                    boneKey = &it->second[i];
                    bonePrev = i > 0 ? it->second[i - 1].frame : f;
                }
            }
        }
    }
    CameraKey* camKey = nullptr;
    std::uint32_t camPrev = 0;
    for (std::size_t i = 0; i < app.cameraMotion.camera.size(); ++i) {
        if (app.cameraMotion.camera[i].frame == f) {
            camKey = &app.cameraMotion.camera[i];
            camPrev = i > 0 ? app.cameraMotion.camera[i - 1].frame : f;
        }
    }

    if (ImGui::RadioButton("Bone", !ui.curveCamera))
        ui.curveCamera = false;
    ImGui::SameLine();
    if (ImGui::RadioButton("Camera", ui.curveCamera))
        ui.curveCamera = true;
    if (ui.curveCamera && ui.curveChannel > 5)
        ui.curveChannel = 0;
    if (!ui.curveCamera && ui.curveChannel > 3)
        ui.curveChannel = 0;

    std::vector<Bezier*> channels;
    std::vector<const char*> names;
    std::uint32_t prevFrame = 0;
    if (!ui.curveCamera) {
        if (!inst || app.selectedBone < 0) {
            ImGui::TextDisabled("Select a bone.");
        } else if (!boneKey) {
            ImGui::TextWrapped("%s has no key at frame %u. Click a key in the timeline (or press Up / Down) to edit "
                               "the curve that leads into it.",
                               BoneLabel(inst->GetModel(), app.selectedBone).c_str(), f);
        } else {
            channels = {&boneKey->tx, &boneKey->ty, &boneKey->tz, &boneKey->rot};
            names = {"X move", "Y move", "Z move", "Rotation"};
            prevFrame = bonePrev;
        }
    } else {
        if (!camKey) {
            ImGui::TextWrapped("No camera key at frame %u. Click a camera key in the timeline.", f);
        } else {
            channels = {&camKey->x, &camKey->y, &camKey->z, &camKey->rot, &camKey->dist, &camKey->view};
            names = {"X", "Y", "Z", "Rotation", "Distance", "FOV"};
            prevFrame = camPrev;
        }
    }
    if (channels.empty()) {
        ImGui::End();
        return;
    }
    const int undoTarget = ui.curveCamera ? -1 : app.selectedModel;
    if (prevFrame != f)
        ImGui::TextDisabled("Frames %u -> %u", prevFrame, f);
    else
        ImGui::TextDisabled("First key (frame %u): curve is unused", f);

    for (std::size_t i = 0; i < names.size(); ++i) {
        if (i > 0)
            ImGui::SameLine();
        if (ImGui::RadioButton(names[i], ui.curveChannel == static_cast<int>(i)))
            ui.curveChannel = static_cast<int>(i);
    }
    ImGui::Checkbox("Edit all channels together", &ui.curveLinkAll);

    Bezier& c = *channels[static_cast<std::size_t>(ui.curveChannel)];
    auto applyAll = [&](const Bezier& v) {
        if (ui.curveLinkAll) {
            for (Bezier* b : channels)
                *b = v;
        } else {
            c = v;
        }
    };

    // ---- canvas -------------------------------------------------------------
    const float size = std::clamp(std::min(ImGui::GetContentRegionAvail().x, ImGui::GetContentRegionAvail().y - 90), 120.0f, 320.0f);
    const float pad = 10.0f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##curve", ImVec2(size + 2 * pad, size + 2 * pad));
    const ImVec2 o(p.x + pad, p.y + pad + size); // (0,0) bottom-left
    auto toScreen = [&](float x, float y) { return ImVec2(o.x + x / 127.0f * size, o.y - y / 127.0f * size); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(ImVec2(o.x, o.y - size), ImVec2(o.x + size, o.y), theme::kDeep);
    for (int i = 1; i < 4; ++i) {
        const float t = size * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(o.x + t, o.y - size), ImVec2(o.x + t, o.y), theme::kGrid);
        dl->AddLine(ImVec2(o.x, o.y - t), ImVec2(o.x + size, o.y - t), theme::kGrid);
    }
    dl->AddRect(ImVec2(o.x, o.y - size), ImVec2(o.x + size, o.y), theme::kLine);
    dl->AddLine(toScreen(0, 0), toScreen(127, 127), theme::kGrid);
    const ImVec2 h1 = toScreen(c.x1, c.y1), h2 = toScreen(c.x2, c.y2);
    dl->AddLine(toScreen(0, 0), h1, theme::kAccent, 1.5f);
    dl->AddLine(toScreen(127, 127), h2, theme::kText2, 1.5f);
    dl->AddBezierCubic(toScreen(0, 0), h1, h2, toScreen(127, 127), theme::kText, 2.5f);
    // playhead position on the curve
    if (prevFrame < f && app.frame > prevFrame && app.frame < f) {
        const float t = static_cast<float>((app.frame - prevFrame) / (f - prevFrame));
        dl->AddCircleFilled(toScreen(t * 127.0f, c.Evaluate(t) * 127.0f), 4, theme::kAccent);
    }

    const ImVec2 mp = ImGui::GetIO().MousePos;
    if (ImGui::IsItemActivated()) {
        const float d1 = std::hypot(mp.x - h1.x, mp.y - h1.y), d2 = std::hypot(mp.x - h2.x, mp.y - h2.y);
        ui.curveHandle = std::min(d1, d2) < 14.0f ? (d1 <= d2 ? 1 : 2) : 0;
        if (ui.curveHandle)
            PushUndo(app, undoTarget);
    }
    if (ImGui::IsItemActive() && ui.curveHandle) {
        Bezier v = c;
        const auto cx = static_cast<std::uint8_t>(std::clamp(std::lround((mp.x - o.x) / size * 127.0f), 0L, 127L));
        const auto cy = static_cast<std::uint8_t>(std::clamp(std::lround((o.y - mp.y) / size * 127.0f), 0L, 127L));
        if (ui.curveHandle == 1) {
            v.x1 = cx;
            v.y1 = cy;
        } else {
            v.x2 = cx;
            v.y2 = cy;
        }
        applyAll(v);
    } else if (!ImGui::IsItemActive()) {
        ui.curveHandle = 0;
    }
    const float hr1 = ui.curveHandle == 1 ? 7.0f : 5.5f, hr2 = ui.curveHandle == 2 ? 7.0f : 5.5f;
    dl->AddCircleFilled(h1, hr1, theme::kAccent);
    dl->AddCircleFilled(h2, hr2, theme::kText2);

    // ---- numeric values and presets ----------------------------------------
    int v[4] = {c.x1, c.y1, c.x2, c.y2};
    ImGui::SetNextItemWidth(std::max(size, 200.0f));
    if (ImGui::DragInt4("##cv", v, 0.5f, 0, 127)) {
        Bezier b;
        b.x1 = static_cast<std::uint8_t>(v[0]);
        b.y1 = static_cast<std::uint8_t>(v[1]);
        b.x2 = static_cast<std::uint8_t>(v[2]);
        b.y2 = static_cast<std::uint8_t>(v[3]);
        applyAll(b);
    }
    if (ImGui::IsItemActivated())
        PushUndo(app, undoTarget);
    struct Preset {
        const char* name;
        std::uint8_t x1, y1, x2, y2;
    };
    static const Preset kPresets[] = {
        {"Linear", 20, 20, 107, 107},
        {"Smooth", 64, 0, 64, 127},
        {"Ease in", 64, 0, 107, 107},
        {"Ease out", 20, 20, 64, 127},
        {"Sharp", 100, 0, 27, 127},
    };
    for (std::size_t i = 0; i < std::size(kPresets); ++i) {
        if (i > 0)
            ImGui::SameLine();
        if (ImGui::SmallButton(kPresets[i].name)) {
            PushUndo(app, undoTarget);
            Bezier b;
            b.x1 = kPresets[i].x1;
            b.y1 = kPresets[i].y1;
            b.x2 = kPresets[i].x2;
            b.y2 = kPresets[i].y2;
            applyAll(b);
        }
    }
    ImGui::End();
}

// ---------------------------------------------------------------------------
// Viewport: bone overlay, picking, camera and bone dragging
// ---------------------------------------------------------------------------

bool Project(const glm::mat4& vp, const glm::vec3& p, const App& app, ImVec2& out) {
    const glm::vec4 c = vp * glm::vec4(p, 1.0f);
    if (c.w <= 0.01f)
        return false;
    const glm::vec3 ndc = glm::vec3(c) / c.w;
    out.x = app.viewX + (ndc.x * 0.5f + 0.5f) * app.viewW;
    out.y = app.viewY + (1.0f - (ndc.y * 0.5f + 0.5f)) * app.viewH;
    return true;
}

glm::quat ParentRotation(const ModelInstance& inst, int bone) {
    const int parent = inst.GetModel().bones[static_cast<std::size_t>(bone)].parent;
    if (parent < 0)
        return glm::quat(1, 0, 0, 0);
    glm::mat3 r(inst.Nodes()[static_cast<std::size_t>(parent)].global);
    r[0] = glm::normalize(r[0]);
    r[1] = glm::normalize(r[1]);
    r[2] = glm::normalize(r[2]);
    return glm::normalize(glm::quat_cast(r));
}

void DrawViewport(App& app) {
    UiState& ui = State();
    ImGuiIO& io = ImGui::GetIO();
    const ViewCamera cam = CurrentCamera(app);
    const glm::mat4 view = Renderer::ViewMatrix(cam);
    const glm::mat4 vp = Renderer::ProjectionMatrix(cam, app.viewW / std::max(app.viewH, 1.0f)) * view;
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    dl->PushClipRect(ImVec2(app.viewX, app.viewY), ImVec2(app.viewX + app.viewW, app.viewY + app.viewH));

    // ---- bone overlay ------------------------------------------------------
    ModelInstance* inst = app.SelectedModel();
    std::vector<std::pair<int, ImVec2>> dots;
    if (inst && app.showBones && inst->visible) {
        const Model& m = inst->GetModel();
        const auto& nodes = inst->Nodes();
        // bones moved by physics cannot be posed while physics runs
        std::vector<bool> simulated(m.bones.size(), false);
        if (app.physics) {
            for (const auto& rb : m.rigidBodies) {
                if (rb.mode != 0 && rb.bone >= 0 && rb.bone < static_cast<int>(m.bones.size()))
                    simulated[static_cast<std::size_t>(rb.bone)] = true;
            }
        }
        for (std::size_t i = 0; i < m.bones.size(); ++i) {
            const Bone& b = m.bones[i];
            if (!BoneShown(b, true) || (simulated[i] && static_cast<int>(i) != app.selectedBone))
                continue;
            ImVec2 p;
            if (!Project(vp, glm::vec3(nodes[i].global[3]), app, p))
                continue;
            int parent = b.parent;
            int guard = 0;
            while (parent >= 0 && guard++ < 1024 &&
                   (!BoneShown(m.bones[static_cast<std::size_t>(parent)], true) ||
                    simulated[static_cast<std::size_t>(parent)]))
                parent = m.bones[static_cast<std::size_t>(parent)].parent;
            ImVec2 pp;
            if (parent >= 0 && Project(vp, glm::vec3(nodes[static_cast<std::size_t>(parent)].global[3]), app, pp))
                dl->AddLine(pp, p, theme::Rgb(76, 141, 255, 140), 1.5f);
            dots.push_back({static_cast<int>(i), p});
        }
        for (const auto& [bone, p] : dots) {
            const Bone& b = m.bones[static_cast<std::size_t>(bone)];
            ImU32 col = (b.flags & kBoneIK) ? theme::kChanged
                        : (b.flags & kBoneTranslatable) ? theme::kGood
                                                        : theme::kAxisZ;
            const bool sel = bone == app.selectedBone;
            dl->AddCircleFilled(p, sel ? 6.0f : 3.5f, sel ? theme::kAccent : col);
            if (sel)
                dl->AddText(ImVec2(p.x + 8, p.y - 8), theme::kAccent, b.name.c_str());
        }
    }

    // ---- gizmo: rotation rings (X / Y / Z, view) and move arrows -------------
    struct Shape {
        int id;
        glm::vec3 axis;
        std::vector<glm::vec3> world;
        std::vector<ImVec2> screen;
        std::vector<bool> front;
        ImU32 color;
    };
    std::vector<Shape> shapes;
    glm::vec3 gc{};
    float worldR = 1;
    ImVec2 gcs{};
    const int gbone = app.selectedBone;
    bool gizmoOn = inst && gbone >= 0 && gbone < static_cast<int>(inst->GetModel().bones.size()) &&
                   inst->visible && !app.playing && app.showGizmo;
    if (gizmoOn) {
        const Bone& b = inst->GetModel().bones[static_cast<std::size_t>(gbone)];
        const bool canRotate = (b.flags & kBoneRotatable) != 0;
        const bool canMove = (b.flags & kBoneTranslatable) != 0;
        const glm::mat4& g = inst->Nodes()[static_cast<std::size_t>(gbone)].global;
        gc = glm::vec3(g[3]);
        const float depth = (view * glm::vec4(gc, 1.0f)).z;
        gizmoOn = (canRotate || canMove) && depth > 0.1f && Project(vp, gc, app, gcs);
        if (gizmoOn) {
            worldR = 70.0f * depth * 2.0f * std::tan(glm::radians(std::clamp(cam.fov, 1.0f, 170.0f)) * 0.5f) /
                     std::max(app.viewH, 1.0f);
            glm::vec3 axes[3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
            if (ui.gizmoLocal) {
                for (int i = 0; i < 3; ++i)
                    axes[i] = glm::normalize(glm::vec3(g[i]));
            }
            const glm::vec3 viewAxis = glm::normalize(glm::vec3(view[0][2], view[1][2], view[2][2]));
            const float cz = depth;
            static const ImU32 kAxisColor[3] = {theme::kAxisX, theme::kAxisY,
                                                theme::kAxisZ};
            auto ring = [&](int id, glm::vec3 axis, float radius, ImU32 color) {
                Shape s{id, axis, {}, {}, {}, color};
                const glm::vec3 ref = std::fabs(axis.y) < 0.9f ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
                const glm::vec3 u = glm::normalize(glm::cross(axis, ref));
                const glm::vec3 v = glm::cross(axis, u);
                for (int i = 0; i <= 64; ++i) {
                    const float a = static_cast<float>(i) / 64.0f * glm::two_pi<float>();
                    const glm::vec3 p = gc + radius * (u * std::cos(a) + v * std::sin(a));
                    ImVec2 sp = gcs;
                    Project(vp, p, app, sp);
                    s.world.push_back(p);
                    s.screen.push_back(sp);
                    s.front.push_back((view * glm::vec4(p, 1.0f)).z <= cz + 1e-4f);
                }
                shapes.push_back(std::move(s));
            };
            if (canRotate) {
                for (int i = 0; i < 3; ++i)
                    ring(i, axes[i], worldR, kAxisColor[i]);
                ring(3, viewAxis, worldR * 1.18f, theme::Rgb(200, 200, 206));
            }
            if (canMove) {
                for (int i = 0; i < 3; ++i) {
                    Shape s{4 + i, axes[i], {}, {}, {}, kAxisColor[i]};
                    const glm::vec3 a = gc + axes[i] * worldR * (canRotate ? 0.35f : 0.15f);
                    const glm::vec3 t = gc + axes[i] * worldR * (canRotate ? 1.55f : 1.2f);
                    ImVec2 sa, st;
                    if (Project(vp, a, app, sa) && Project(vp, t, app, st)) {
                        s.world = {a, t};
                        s.screen = {sa, st};
                        s.front = {true, true};
                        shapes.push_back(std::move(s));
                    }
                }
            }
        }
    }

    const ImVec2 mp = io.MousePos;
    const bool inView = mp.x >= app.viewX && mp.y >= app.viewY && mp.x < app.viewX + app.viewW &&
                        mp.y < app.viewY + app.viewH;
    const bool overUi = ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow) || ImGui::IsAnyItemActive();
    const bool hoverView = inView && !overUi;

    auto segDist = [](ImVec2 p, ImVec2 a, ImVec2 b) {
        const float vx = b.x - a.x, vy = b.y - a.y;
        const float len2 = vx * vx + vy * vy;
        float t = len2 > 1e-6f ? ((p.x - a.x) * vx + (p.y - a.y) * vy) / len2 : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        return std::hypot(p.x - (a.x + vx * t), p.y - (a.y + vy * t));
    };
    if (ui.dragButton < 0) {
        ui.gizmoHover = -1;
        if (gizmoOn && hoverView && !io.KeyCtrl) {
            float best = 8.0f;
            for (const Shape& s : shapes) {
                const bool arrow = s.id >= 4;
                for (std::size_t i = 0; i + 1 < s.screen.size(); ++i) {
                    if (!arrow && s.id != 3 && !s.front[i] && !s.front[i + 1])
                        continue; // back half of an axis ring
                    const float d = segDist(mp, s.screen[i], s.screen[i + 1]) - (arrow ? 1.5f : 0.0f);
                    if (d < best) {
                        best = d;
                        ui.gizmoHover = s.id;
                    }
                }
            }
        }
    }

    // draw the gizmo (back halves first, dim)
    if (gizmoOn) {
        for (int pass = 0; pass < 2; ++pass) {
            for (const Shape& s : shapes) {
                const bool hot = s.id == (ui.dragButton >= 0 && ui.dragMode == 4 ? ui.gizmoActive : ui.gizmoHover);
                const ImU32 col = hot ? theme::kAccent : s.color;
                if (s.id >= 4) {
                    if (pass == 0)
                        continue;
                    const ImVec2 a = s.screen[0], t = s.screen[1];
                    dl->AddLine(a, t, col, hot ? 4.0f : 3.0f);
                    const float dx = t.x - a.x, dy = t.y - a.y, len = std::max(std::hypot(dx, dy), 1e-3f);
                    const ImVec2 n(dx / len, dy / len), pn(-n.y, n.x);
                    const float hl = 13.0f, hw = 6.0f;
                    dl->AddTriangleFilled(ImVec2(t.x + n.x * hl, t.y + n.y * hl), ImVec2(t.x + pn.x * hw, t.y + pn.y * hw),
                                          ImVec2(t.x - pn.x * hw, t.y - pn.y * hw), col);
                    continue;
                }
                for (std::size_t i = 0; i + 1 < s.screen.size(); ++i) {
                    const bool front = s.id == 3 || (s.front[i] && s.front[i + 1]);
                    if (front != (pass == 1))
                        continue;
                    const ImU32 c = front ? col : (col & 0x00FFFFFFu) | (70u << 24);
                    dl->AddLine(s.screen[i], s.screen[i + 1], c, front ? (hot ? 3.5f : 2.2f) : 1.2f);
                }
            }
        }
        dl->AddCircleFilled(gcs, 3.0f, IM_COL32(255, 255, 255, 220));
        const char* mode = ui.gizmoLocal ? "Local axes (X to switch)" : "Global axes (X to switch)";
        dl->AddText(ImVec2(app.viewX + 10, app.viewY + app.viewH - 24), theme::kMuted, mode);
    }

    // ---- status overlay ----------------------------------------------------
    if (app.models.empty()) {
        const char* hint = "Drop a PMX / PMD model, .x accessory, VMD motion, PMM project or music here";
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        dl->AddText(ImVec2(app.viewX + (app.viewW - ts.x) * 0.5f, app.viewY + app.viewH * 0.45f),
                    theme::kMuted, hint);
    }
    dl->PopClipRect();

    // ---- mouse -------------------------------------------------------------
    if (ui.dragButton < 0 && hoverView) {
        for (int b = 0; b < 3; ++b) {
            if (!ImGui::IsMouseClicked(b))
                continue;
            ui.dragButton = b;
            ui.dragStart = mp;
            ui.dragMoved = false;
            const bool boneSel = inst && app.selectedBone >= 0;
            if (b == 0 && ui.gizmoHover >= 0 && gizmoOn) {
                BeginPoseEdit(app);
                ui.dragMode = 4;
                ui.gizmoActive = ui.gizmoHover;
                for (const Shape& s : shapes) {
                    if (s.id != ui.gizmoActive)
                        continue;
                    ui.gizmoAxis = s.axis;
                    if (s.id >= 4) {
                        const ImVec2 d(s.screen[1].x - s.screen[0].x, s.screen[1].y - s.screen[0].y);
                        const float worldLen = glm::length(s.world[1] - s.world[0]);
                        const float len = std::max(std::hypot(d.x, d.y), 1e-3f);
                        ui.gizmoDir = ImVec2(d.x / len, d.y / len);
                        ui.gizmoPxPerUnit = std::max(len / std::max(worldLen, 1e-4f), 1e-3f);
                    } else {
                        // tangent of the ring at the grabbed point, in screen space
                        std::size_t k = 0;
                        float best = 1e30f;
                        for (std::size_t i = 0; i < s.screen.size(); ++i) {
                            const float d = std::hypot(s.screen[i].x - mp.x, s.screen[i].y - mp.y);
                            if (d < best) {
                                best = d;
                                k = i;
                            }
                        }
                        const glm::vec3 P = s.world[k];
                        const glm::vec3 t = glm::normalize(glm::cross(s.axis, P - gc));
                        const float step = 0.05f; // radians
                        ImVec2 a, c;
                        Project(vp, P, app, a);
                        Project(vp, P + t * glm::length(P - gc) * step, app, c);
                        const ImVec2 d(c.x - a.x, c.y - a.y);
                        const float len = std::max(std::hypot(d.x, d.y), 1e-3f);
                        ui.gizmoDir = ImVec2(d.x / len, d.y / len);
                        ui.gizmoPxPerUnit = std::max(len / step, 40.0f);
                    }
                }
            } else if (io.KeyCtrl && boneSel && b == 0) {
                BeginPoseEdit(app);
                ui.dragMode = 2;
            } else if (io.KeyCtrl && boneSel && b == 1) {
                BeginPoseEdit(app);
                ui.dragMode = 3;
            } else if (b == 1 || b == 2 || (b == 0 && io.KeyShift)) {
                ui.dragMode = 1;
            } else {
                ui.dragMode = 0;
            }
            break;
        }
    }
    if (ui.dragButton >= 0) {
        if (ImGui::IsMouseDown(ui.dragButton)) {
            const ImVec2 d = io.MouseDelta;
            if (std::fabs(mp.x - ui.dragStart.x) + std::fabs(mp.y - ui.dragStart.y) > 3)
                ui.dragMoved = true;
            if ((ui.dragMoved || ui.dragMode == 4) && (d.x != 0 || d.y != 0)) {
                if (ui.dragMode == 0) {
                    Orbit(app, d.x, d.y);
                } else if (ui.dragMode == 1) {
                    Pan(app, d.x, d.y);
                } else if (inst && app.selectedBone >= 0) {
                    const int bone = app.selectedBone;
                    const glm::vec3 right(view[0][0], view[1][0], view[2][0]);
                    const glm::vec3 up(view[0][1], view[1][1], view[2][1]);
                    const glm::quat parent = ParentRotation(*inst, bone);
                    BonePose pose = inst->CurrentBonePose(bone);
                    const Bone& b = inst->GetModel().bones[static_cast<std::size_t>(bone)];
                    if (ui.dragMode == 4) {
                        const float amount = (d.x * ui.gizmoDir.x + d.y * ui.gizmoDir.y) / ui.gizmoPxPerUnit;
                        if (ui.gizmoActive < 4 && (b.flags & kBoneRotatable)) {
                            const glm::quat w = glm::angleAxis(amount, ui.gizmoAxis);
                            pose.rotate = glm::normalize(glm::inverse(parent) * w * parent * pose.rotate);
                            inst->SetBoneOverride(bone, pose);
                        } else if (ui.gizmoActive >= 4 && (b.flags & kBoneTranslatable)) {
                            pose.translate += glm::inverse(parent) * (ui.gizmoAxis * amount);
                            inst->SetBoneOverride(bone, pose);
                        }
                        ui.eulerBone = -1;
                    } else if (ui.dragMode == 2 && (b.flags & kBoneRotatable)) {
                        const glm::quat w = glm::angleAxis(-d.x * 0.01f, up) * glm::angleAxis(-d.y * 0.01f, right);
                        pose.rotate = glm::normalize(glm::inverse(parent) * w * parent * pose.rotate);
                        inst->SetBoneOverride(bone, pose);
                    } else if (ui.dragMode == 3 && (b.flags & kBoneTranslatable)) {
                        const float k = std::max(std::fabs(cam.distance), 5.0f) * 0.0015f;
                        const glm::vec3 world = (right * d.x - up * d.y) * k;
                        pose.translate += glm::inverse(parent) * world;
                        inst->SetBoneOverride(bone, pose);
                    }
                }
            }
        } else {
            if (!ui.dragMoved && ui.dragButton == 0 && ui.dragMode != 4) {
                int best = -1;
                float bestD = 12.0f * 12.0f;
                for (const auto& [bone, p] : dots) {
                    const float dx = p.x - mp.x, dy = p.y - mp.y;
                    if (dx * dx + dy * dy < bestD) {
                        bestD = dx * dx + dy * dy;
                        best = bone;
                    }
                }
                if (best >= 0)
                    SelectBone(app, best);
                else if (!io.KeyCtrl && !io.KeyShift)
                    app.selectedBone = -1; // a click on empty space deselects
            }
            ui.dragButton = -1;
            ui.gizmoActive = -1;
        }
    }
    if (hoverView && io.MouseWheel != 0)
        Zoom(app, io.MouseWheel);
}

void StartExport(App& app) {
    auto exporter = std::make_unique<VideoExporter>();
    std::string error;
    if (!exporter->Start(app, app.exportSettings, &error)) {
        ShowError(app, "Cannot export video: " + error);
        return;
    }
    app.exportSettings.path = exporter->Settings().path;
    app.exporter = std::move(exporter);
    app.showExport = false;
}

void DrawExport(App& app) {
    if (app.exporter && app.exporter->Active()) {
        if (!ImGui::IsPopupOpen("Exporting video"))
            ImGui::OpenPopup("Exporting video");
        ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(440, 0));
        if (ImGui::BeginPopupModal("Exporting video", nullptr, ImGuiWindowFlags_NoResize)) {
            const VideoExporter& e = *app.exporter;
            ImGui::TextUnformatted(FileNameOf(e.Settings().path).c_str());
            const float frac =
                e.FrameCount() > 0 ? static_cast<float>(e.FramesDone()) / static_cast<float>(e.FrameCount()) : 0.0f;
            char buf[64];
            std::snprintf(buf, sizeof buf, "%d / %d", e.FramesDone(), e.FrameCount());
            ImGui::ProgressBar(frac, ImVec2(-1, 0), buf);
            ImGui::TextDisabled("motion frame %.0f", e.CurrentMotionFrame());
            if (ImGui::Button("Cancel", ImVec2(100, 0)))
                app.exporter->Cancel();
            ImGui::EndPopup();
        }
        return;
    }
    if (app.exporter) { // finished: report once
        const VideoExporter& e = *app.exporter;
        if (e.Succeeded())
            SetStatus(app, "Exported " + e.Settings().path);
        else if (e.Error() == "cancelled")
            SetStatus(app, "Video export cancelled");
        else
            ShowError(app, "Video export failed: " + e.Error());
        const double back = e.ReturnFrame();
        app.exporter.reset();
        Seek(app, back);
    }
    if (!app.showExport)
        return;

    VideoExportSettings& s = app.exportSettings;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(480, 0), ImGuiCond_Appearing);
    if (ImGui::Begin("Export video", &app.showExport, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse)) {
        char path[2048];
        std::snprintf(path, sizeof path, "%s", s.path.c_str());
        ImGui::SetNextItemWidth(-90);
        if (ImGui::InputTextWithHint("##path", "output file (.mp4, .mkv, .webm)", path, sizeof path))
            s.path = path;
        ImGui::SameLine();
        if (ImGui::Button("Browse...", ImVec2(-1, 0)))
            ExportPathDialog(app);

        struct SizePreset {
            const char* name;
            int w, h;
        };
        static const SizePreset kSizes[] = {
            {"1280 x 720 (HD)", 1280, 720},       {"1920 x 1080 (Full HD)", 1920, 1080},
            {"2560 x 1440 (QHD)", 2560, 1440},    {"3840 x 2160 (4K)", 3840, 2160},
            {"1080 x 1920 (vertical)", 1080, 1920}, {"1080 x 1080 (square)", 1080, 1080},
        };
        char current[48];
        std::snprintf(current, sizeof current, "%d x %d", s.width, s.height);
        ImGui::SetNextItemWidth(200);
        if (ImGui::BeginCombo("##sizepreset", current)) {
            for (const auto& p : kSizes) {
                if (ImGui::Selectable(p.name, p.w == s.width && p.h == s.height)) {
                    s.width = p.w;
                    s.height = p.h;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        int size[2] = {s.width, s.height};
        ImGui::SetNextItemWidth(-60);
        if (ImGui::InputInt2("Size", size)) {
            s.width = std::clamp(size[0], 16, 7680);
            s.height = std::clamp(size[1], 16, 4320);
        }
        ImGui::TextUnformatted("Frame rate");
        ImGui::SameLine();
        ImGui::RadioButton("30 fps", &s.fps, 30);
        ImGui::SameLine();
        ImGui::RadioButton("60 fps", &s.fps, 60);

        int range[2] = {s.startFrame, s.endFrame};
        ImGui::SetNextItemWidth(200);
        if (ImGui::InputInt2("Frames", range)) {
            s.startFrame = std::max(0, range[0]);
            s.endFrame = std::max(s.startFrame, range[1]);
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Whole motion")) {
            s.startFrame = 0;
            s.endFrame = static_cast<int>(std::ceil(LastFrame(app)));
        }
        const double seconds = (s.endFrame - s.startFrame + 1) / kFps;
        ImGui::TextDisabled("%.1f s, %d frames at %d fps", seconds,
                            static_cast<int>((s.endFrame - s.startFrame) * s.fps / kFps) + 1, s.fps);

        ImGui::BeginDisabled(!app.audio.Loaded());
        bool audio = s.audio && app.audio.Loaded();
        if (ImGui::Checkbox("Include music", &audio))
            s.audio = audio;
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(200);
        ImGui::SliderInt("Quality", &s.quality, 12, 32, "CRF %d");
        ImGui::SetItemTooltip("Lower is better quality and a bigger file (18 is visually lossless)");
        ImGui::TextDisabled("Uses the current camera (camera motion or the free view) and display options.");

        ImGui::Separator();
        ImGui::BeginDisabled(s.path.empty());
        if (PrimaryButton("Export", ImVec2(120, 0)))
            StartExport(app);
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Close", ImVec2(120, 0)))
            app.showExport = false;
    }
    ImGui::End();
}

void DrawHelp(App& app) {
    if (!app.showHelp)
        return;
    ImGui::SetNextWindowSize(ImVec2(560, 0), ImGuiCond_Appearing);
    if (ImGui::Begin("Controls", &app.showHelp, ImGuiWindowFlags_NoDocking))
        ImGui::TextUnformatted(kHelpText);
    ImGui::End();
}

constexpr const char* kRepoUrl = "https://github.com/ZeonPlay/FuwaFuwaDance";

// The app icon (data/fuwafuwadance.svg) drawn with ImGui: a coral ribbon path
// with three keyframe diamonds cut into it, on the ink tile.
void DrawLogo(ImDrawList* dl, ImVec2 at, float size) {
    const float k = size / 256.0f;
    auto p = [&](float x, float y) { return ImVec2(at.x + x * k, at.y + y * k); };
    const ImU32 ink = theme::Rgb(29, 25, 48);
    dl->AddRectFilled(p(8, 8), p(248, 248), ink, 56 * k);
    const float w = 24 * k;
    dl->PathLineTo(p(46, 198));
    dl->PathBezierCubicCurveTo(p(86, 192), p(116, 176), p(126, 148));
    dl->PathBezierCubicCurveTo(p(136, 118), p(118, 88), p(94, 92));
    dl->PathBezierCubicCurveTo(p(66, 97), p(64, 140), p(102, 150));
    dl->PathBezierCubicCurveTo(p(146, 161), p(182, 118), p(212, 58));
    dl->PathStroke(theme::kAccent, ImDrawFlags_None, w);
    dl->AddCircleFilled(p(46, 198), w * 0.5f, theme::kAccent); // round caps
    dl->AddCircleFilled(p(212, 58), w * 0.5f, theme::kAccent);
    for (const ImVec2 c : {ImVec2(93.0f, 183.6f), ImVec2(85.1f, 95.3f), ImVec2(175.1f, 117.0f)})
        DrawDiamond(dl, p(c.x, c.y), 7 * k, ink, true);
}

void DrawAbout(App& app) {
    if (!app.showAbout)
        return;
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + vp->WorkSize.x * 0.5f, vp->WorkPos.y + vp->WorkSize.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(420, 0), ImGuiCond_Appearing);
    if (ImGui::Begin("About", &app.showAbout,
                     ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize)) {
        const float logo = 72.0f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        DrawLogo(ImGui::GetWindowDrawList(), at, logo);
        ImGui::Dummy(ImVec2(logo, logo));
        ImGui::SameLine(0, 16);
        ImGui::BeginGroup();
        ImGui::Dummy(ImVec2(0, 8));
        ImGui::PushFont(nullptr, 22.0f);
        ImGui::TextUnformatted("FuwaFuwaDance");
        ImGui::PopFont();
        theme::MetaText(theme::kText2, (std::string("Version ") + FFD_VERSION).c_str());
        theme::MetaText(theme::kMuted, "by ZeonPlay");
        ImGui::EndGroup();

        ImGui::Dummy(ImVec2(0, 4));
        ImGui::PushTextWrapPos(0.0f);
        ImGui::TextUnformatted("A native Linux player and editor for MikuMikuDance models, motions and projects.");
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 4));
        theme::MetaText(theme::kMuted, "Free software. Third-party licenses: THIRD-PARTY-NOTICES.md");
        ImGui::Dummy(ImVec2(0, 8));

        if (PrimaryButton("Open on GitHub"))
            SDL_OpenURL(kRepoUrl);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", kRepoUrl);
        ImGui::SameLine();
        if (ImGui::Button("Report an issue"))
            SDL_OpenURL((std::string(kRepoUrl) + "/issues").c_str());
        ImGui::SameLine();
        if (ImGui::Button("Close"))
            app.showAbout = false;
    }
    ImGui::End();
}

} // namespace

void DrawUI(App& app) {
    {
        UiState& ui = State();
        ModelInstance* m = app.SelectedModel();
        ui.poseBeforeModel = m ? app.selectedModel : -1;
        if (m)
            ui.poseBefore = m->GetPoseEdits();
    }
    const bool exporting = app.exporter && app.exporter->Active();
    DrawMenuBar(app);
    if (!exporting)
        HandleShortcuts(app);

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    const ImGuiID dockId = ImGui::GetID("MainDockSpace2");
    if (app.resetLayout || ImGui::DockBuilderGetNode(dockId) == nullptr) {
        BuildLayout(dockId, vp);
        app.resetLayout = false;
    }
    ImGui::DockSpaceOverViewport(dockId, vp, ImGuiDockNodeFlags_PassthruCentralNode);

    DrawScene(app);
    DrawBones(app);
    DrawInspector(app);
    DrawMorphs(app);
    DrawTimeline(app);
    DrawCurveEditor(app);
    DrawCameraFit(app);
    DrawHelp(app);
    DrawAbout(app);

    if (ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dockId)) {
        app.viewX = central->Pos.x;
        app.viewY = central->Pos.y;
        app.viewW = std::max(central->Size.x, 1.0f);
        app.viewH = std::max(central->Size.y, 1.0f);
    } else {
        app.viewX = vp->WorkPos.x;
        app.viewY = vp->WorkPos.y;
        app.viewW = vp->WorkSize.x;
        app.viewH = vp->WorkSize.y;
    }
    DrawViewport(app);
    DrawPerfOverlay(app);
    DrawExport(app); // a modal while exporting: blocks the other windows
}

void RegisterSettings(App& app) {
    ImGuiSettingsHandler h;
    h.TypeName = "FuwaFuwaDance";
    h.TypeHash = ImHashStr("FuwaFuwaDance");
    h.UserData = &app;
    h.ReadOpenFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, const char* name) -> void* {
        return std::strcmp(name, "Settings") == 0 ? handler->UserData : nullptr;
    };
    h.ReadLineFn = [](ImGuiContext*, ImGuiSettingsHandler*, void* entry, const char* line) {
        App& a = *static_cast<App*>(entry);
        QualitySettings& q = a.quality;
        int i = 0;
        float f = 0;
        if (std::sscanf(line, "Preset=%d", &i) == 1)
            q.preset = std::clamp(i, 0, static_cast<int>(QualitySettings::Custom));
        else if (std::sscanf(line, "Msaa=%d", &i) == 1)
            q.msaa = i <= 0 ? 0 : i <= 2 ? 2 : 4;
        else if (std::sscanf(line, "RenderScale=%f", &f) == 1)
            q.renderScale = std::clamp(f, 0.25f, 1.0f);
        else if (std::sscanf(line, "ShadowMap=%d", &i) == 1)
            q.shadowMapSize = i <= 1024 ? 1024 : i <= 2048 ? 2048 : 4096;
        else if (std::sscanf(line, "PowerSaving=%d", &i) == 1)
            q.powerSaving = i != 0;
        else if (std::sscanf(line, "GpuSkinning=%d", &i) == 1)
            q.gpuSkinning = i != 0;
        else if (std::sscanf(line, "PerfOverlay=%d", &i) == 1)
            a.showPerf = i != 0;
        else if (std::sscanf(line, "Gizmo=%d", &i) == 1)
            a.showGizmo = i != 0;
        else if (std::sscanf(line, "EdgeScale=%f", &f) == 1)
            a.options.edgeScale = std::clamp(f, 0.0f, 3.0f);
        else if (float r = 0, g = 0, b = 0; std::sscanf(line, "Background=%f,%f,%f", &r, &g, &b) == 3)
            a.options.background = glm::clamp(glm::vec3(r, g, b), 0.0f, 1.0f);
        else if (std::strncmp(line, "Recent=", 7) == 0 && line[7] && a.recentFiles.size() < kMaxRecent &&
                 std::find(a.recentFiles.begin(), a.recentFiles.end(), line + 7) == a.recentFiles.end())
            a.recentFiles.emplace_back(line + 7); // after the files opened on the command line
        else if (std::sscanf(line, "PhysicsEngine=%d", &i) == 1 && !a.physicsEngineFromCli)
            a.savedPhysicsEngine = i == 3 ? PhysicsEngine::Bullet3 : PhysicsEngine::Bullet275;
    };
    h.ApplyAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler) {
        App& a = *static_cast<App*>(handler->UserData);
        SetPhysicsEngine(a, a.savedPhysicsEngine);
    };
    h.WriteAllFn = [](ImGuiContext*, ImGuiSettingsHandler* handler, ImGuiTextBuffer* buf) {
        const App& a = *static_cast<const App*>(handler->UserData);
        const QualitySettings& q = a.quality;
        buf->appendf("[%s][Settings]\n", handler->TypeName);
        buf->appendf("Preset=%d\nMsaa=%d\nRenderScale=%.2f\nShadowMap=%d\nPowerSaving=%d\nGpuSkinning=%d\nPerfOverlay=%d\n",
                     q.preset, q.msaa, q.renderScale, q.shadowMapSize, q.powerSaving ? 1 : 0,
                     q.gpuSkinning ? 1 : 0, a.showPerf ? 1 : 0);
        buf->appendf("Gizmo=%d\n", a.showGizmo ? 1 : 0);
        buf->appendf("EdgeScale=%.2f\nBackground=%.3f,%.3f,%.3f\n", a.options.edgeScale, a.options.background.r,
                     a.options.background.g, a.options.background.b);
        for (const std::string& path : a.recentFiles)
            buf->appendf("Recent=%s\n", path.c_str());
        buf->appendf("PhysicsEngine=%d\n\n", a.savedPhysicsEngine == PhysicsEngine::Bullet3 ? 3 : 275);
    };
    ImGui::AddSettingsHandler(&h);
}

} // namespace mds
