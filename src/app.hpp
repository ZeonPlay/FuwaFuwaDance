// Application state shared by the main loop and the editor UI.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "physics.hpp"
#include "accessory.hpp"
#include "animation.hpp"
#include "audio.hpp"
#include "export.hpp"
#include "renderer.hpp"
#include "vmd.hpp"

struct SDL_Window;

namespace mds {

constexpr double kFps = 30.0;
constexpr double kMaxFrame = 1000000.0; // cursor limit, far past any real motion

// Viewport quality (the interactive view only; snapshots and video export
// always render at full quality).
struct QualitySettings {
    enum Preset { Low, Medium, High, Custom };
    int preset = High;
    int msaa = 4;             // samples: 0, 2, 4
    float renderScale = 1.0f; // render resolution / window resolution
    int shadowMapSize = 4096; // self-shadow map
    bool powerSaving = true;  // no redraw while nothing changes
    bool gpuSkinning = true;  // skin in a shader (also used by snapshots / export)
};
void ApplyQualityPreset(QualitySettings& q, int preset);

// "Fit camera to model": a camera motion made for a taller (or shorter)
// model is scaled in height: target Y * scale + offsetY and distance *
// scale, X / Z kept (dance moves across the floor are not scaled).  While
// `preview` is on CurrentCamera() shows it; ApplyCameraFit bakes the keys.
struct CameraFit {
    bool preview = false;
    int model = -1;
    float modelHead = 0;  // the model's head bone height
    float cameraHead = 0; // head height the camera seems made for
    float scale = 1.0f;
    float offsetY = 0.0f;
    bool allFrames = true;
    int start = 0, end = 0; // frame range when !allFrames
};
float ModelHeadHeight(const ModelInstance& m);
// Estimates the head height a camera motion was made for from where its
// close shots aim (0 without keys).
float CameraHeadHeight(const Motion& camera);
// Fills model / modelHead / cameraHead / scale (offset 0) for a model.
void AutoCameraFit(const App& app, CameraFit& fit, int model);
void ApplyCameraFit(App& app); // bakes app.cameraFit into the camera keys (undoable)

struct App {
    SDL_Window* window = nullptr; // not owned (main() owns the window)
    std::unique_ptr<Renderer> renderer; // GL: the App dies before the GL context
    std::vector<std::unique_ptr<ModelInstance>> models;
    std::vector<std::unique_ptr<Accessory>> accessories; // drawn in this order
    std::vector<Motion> pendingMotions; // loaded before any model
    Motion cameraMotion;
    Audio audio;
    ViewCamera freeCamera;
    RenderOptions options;

    double frame = 0;
    bool playing = false;
    bool loop = false;
    bool physics = true;
    // Saved engine choice (imgui.ini), applied with SetPhysicsEngine once
    // the settings are read; a --physics flag wins over it for that run.
    PhysicsEngine savedPhysicsEngine = PhysicsEngine::Bullet275;
    bool physicsEngineFromCli = false;
    bool motionCamera = true;
    // The view was moved away from the camera motion and not registered yet
    // (freeCamera holds it).  Like a pose edit, a seek or play drops it.
    bool cameraEdited = false;
    CameraFit cameraFit;
    std::string projectPath; // the .pmm this scene was loaded from / saved to
    double playStartWall = 0;
    double playStartFrame = 0;

    // editor selection
    int selectedModel = -1;
    int selectedBone = -1;
    int selectedMorph = -1;
    int selectedAccessory = -1;
    bool showBones = true;
    bool showGizmo = true; // rings / arrows on the selected bone (T)
    std::vector<std::string> recentFiles; // newest first, at most kMaxRecent
    std::string saveImagePath;            // set: the next frame saves the view as PNG
    // Loop range (frames); -1 = not set: the loop runs from 0 / to the end.
    int loopIn = -1, loopOut = -1;
    bool quit = false;
    bool showHelp = false;
    bool showAbout = false;
    bool showPerf = false; // performance overlay (F3)
    QualitySettings quality;
    bool resetLayout = false;
    double fps = 0;

    // 3D viewport rectangle in window pixels (top-left origin)
    float viewX = 0, viewY = 0, viewW = 1, viewH = 1;

    struct UndoEntry {
        int model;              // -1: camera motion (ignored when accessory >= 0)
        bool hasMotion = true;  // false: only the pose changes
        Motion motion;
        ModelInstance::PoseEdits pose;
        int accessory = -1;     // >= 0: an accessory's keys and placement
        AccessoryState accessoryState;
    };
    std::vector<UndoEntry> undo, redo;

    // pose clipboard: UTF-8 bone name -> pose
    std::vector<std::pair<std::string, BonePose>> poseClipboard;

    std::string status;
    double statusTime = 0;

    // files picked in dialogs / dropped, handled on the main thread
    std::mutex queueMutex;
    std::vector<std::string> openQueue;
    enum class SaveKind { Motion, Project, ExportPath };
    struct SaveRequest {
        std::string path;
        int model; // Motion: model index, -1: camera motion
        SaveKind kind = SaveKind::Motion;
    };
    std::vector<SaveRequest> saveQueue;

    // video export
    VideoExportSettings exportSettings;
    std::unique_ptr<VideoExporter> exporter;
    bool showExport = false;

    ModelInstance* SelectedModel() {
        return selectedModel >= 0 && selectedModel < static_cast<int>(models.size())
                   ? models[static_cast<std::size_t>(selectedModel)].get()
                   : nullptr;
    }
};

double NowSeconds();
double LastFrame(const App& app);
void SetStatus(App& app, const std::string& text);
void ShowError(App& app, const std::string& message);

void Seek(App& app, double frame);
void SetPlaying(App& app, bool playing);
void ResetAllPhysics(App& app);
constexpr std::size_t kMaxRecent = 10;
void AddRecentFile(App& app, const std::string& path);
// Asks for the view to be saved as a PNG in the pictures folder.
void RequestViewImage(App& app);
// Switches every model (and later loads) to `engine`, re-seated at the
// current frame.
void SetPhysicsEngine(App& app, PhysicsEngine engine);
void Tick(App& app, double dt);
// Skins on the GPU when the setting asks for it and the renderer can.
void ApplySkinningMode(const App& app);

void LoadFile(App& app, const std::string& path, bool interactive);
void RemoveModel(App& app, int index);
void RemoveAccessory(App& app, int index);
std::vector<AccessoryDraw> VisibleAccessories(const App& app);
void UnloadAll(App& app);
void ProcessQueues(App& app);
void OpenFileDialog(App& app);
void SaveMotionDialog(App& app, int model); // model -1: camera motion
void SaveProject(App& app, const std::string& path);
void SaveProjectDialog(App& app);
void ExportPathDialog(App& app);
void UpdateWindowTitle(App& app);

// Snapshot a model's motion (model -1: the camera motion) before an edit;
// Undo / Redo swap snapshots.
void PushUndo(App& app, int model);
// Records unregistered pose changes of a model (cheap: no motion copy).
void PushPoseUndo(App& app, int model, const ModelInstance::PoseEdits& before);
// Records an accessory's state from before an edit (keys or placement).
void PushAccessoryUndo(App& app, int accessory, const AccessoryState& before);
// Registers the accessory's placement as a key at the current frame.
void RegisterAccessory(App& app, int accessory);
bool DeleteAccessoryKeyAtFrame(App& app, int accessory); // at the current frame
void Undo(App& app);
void Redo(App& app);

ViewCamera CurrentCamera(const App& app);
// Starts an unregistered camera edit (copies the current view to
// freeCamera) and returns the camera to change.
ViewCamera& EditCamera(App& app);
void TakeOverCamera(App& app);
// Registers the current view as a camera key at the current frame.
void RegisterCameraKey(App& app);
bool DeleteCameraKey(App& app); // at the current frame
void Orbit(App& app, float dx, float dy);
void Pan(App& app, float dx, float dy);
void Zoom(App& app, float wheel);

// Draws the 3D scene into (x, y, w, h), GL window coordinates.
// pixelScale: render resolution / displayed resolution (render scale).
// shadowMapSize 0: the full-quality default from app.options.
void RenderScene(App& app, int x, int y, int w, int h, float pixelScale = 1.0f, int shadowMapSize = 0);
// Wakes the main loop when it sleeps in power saving (any thread).
void WakeMainLoop();

} // namespace mds
