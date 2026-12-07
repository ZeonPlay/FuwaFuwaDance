#include "app.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>

#include <glm/gtc/matrix_transform.hpp>
#include <imgui.h>
#include <imgui_internal.h>

#include "diag.hpp"
#include "fs.hpp"
#include "pmm.hpp"
#include "vmd.hpp"
#include "text.hpp"

namespace mds {

double NowSeconds() { return static_cast<double>(SDL_GetTicksNS()) * 1e-9; }

double LastFrame(const App& app) {
    double last = app.cameraMotion.lastFrame;
    for (const auto& m : app.models)
        last = std::max(last, static_cast<double>(m->LastFrame()));
    for (const auto& a : app.accessories)
        if (!a->keys.empty())
            last = std::max(last, static_cast<double>(a->keys.back().frame));
    if (app.audio.Loaded())
        last = std::max(last, app.audio.Duration() * kFps);
    return last;
}

void SetStatus(App& app, const std::string& text) {
    if (diag::Active())
        diag::Write("status: %s", text.c_str());
    else
        std::printf("%s\n", text.c_str());
    app.status = text;
    app.statusTime = NowSeconds();
}

void ShowError(App& app, const std::string& message) {
    diag::Write("ERROR: %s", message.c_str());
    app.status = message;
    app.statusTime = NowSeconds();
    const diag::Activity dialog("error dialog open", true); // modal: not a hang
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "FuwaFuwaDance", message.c_str(), app.window);
}

void ResetAllPhysics(App& app) {
    for (auto& m : app.models)
        m->ResetPhysics(static_cast<float>(app.frame));
}

void SetPhysicsEngine(App& app, PhysicsEngine engine) {
    app.savedPhysicsEngine = engine;
    if (engine == CurrentPhysicsEngine())
        return;
    SetCurrentPhysicsEngine(engine);
    for (auto& m : app.models)
        m->RebuildPhysics(static_cast<float>(app.frame));
    diag::Write("physics engine: %s", PhysicsEngineName(engine));
}

void AddRecentFile(App& app, const std::string& path) {
    std::error_code ec;
    std::string full = std::filesystem::absolute(path, ec).lexically_normal().string();
    if (ec)
        full = path;
    auto& list = app.recentFiles;
    list.erase(std::remove(list.begin(), list.end(), full), list.end());
    list.insert(list.begin(), full);
    if (list.size() > kMaxRecent)
        list.resize(kMaxRecent);
    if (ImGui::GetCurrentContext()) // files given on the command line load before the UI exists
        ImGui::MarkIniSettingsDirty();
}

void RequestViewImage(App& app) {
    std::filesystem::path dir;
    if (const char* pictures = SDL_GetUserFolder(SDL_FOLDER_PICTURES))
        dir = pictures;
    else if (const char* home = std::getenv("HOME"))
        dir = home;
    dir /= "FuwaFuwaDance";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    char name[64];
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    std::strftime(name, sizeof name, "fuwafuwadance-%Y%m%d-%H%M%S", &tm);
    std::filesystem::path file = dir / (std::string(name) + ".png");
    for (int n = 2; std::filesystem::exists(file, ec); ++n) // two in one second
        file = dir / (std::string(name) + "-" + std::to_string(n) + ".png");
    app.saveImagePath = file.string();
}

void Seek(App& app, double frame) {
    // Like MikuMikuDance, moving the frame drops unregistered pose changes.
    for (auto& m : app.models)
        m->ClearOverrides();
    app.cameraEdited = false;
    for (auto& a : app.accessories) {
        if (a->edited && a->keys.size() >= 2) // keys apply again on the next draw
            RevertAccessoryEdit(*a);
    }
    // MMD lets the frame cursor go past the last key (and with no keys at all).
    app.frame = std::clamp(frame, 0.0, kMaxFrame);
    app.playStartWall = NowSeconds();
    app.playStartFrame = app.frame;
    if (app.audio.Loaded())
        app.audio.Seek(app.frame / kFps);
    ResetAllPhysics(app);
}

void ApplySkinningMode(const App& app) {
    SetGpuSkinning(app.quality.gpuSkinning && app.renderer && app.renderer->GpuSkinningAvailable());
}

void SetPlaying(App& app, bool playing) {
    if (playing && app.frame >= LastFrame(app) - 0.5)
        Seek(app, 0);
    if (playing) {
        for (auto& m : app.models)
            m->ClearOverrides();
    }
    app.cameraEdited = false;
    app.playing = playing;
    app.playStartWall = NowSeconds();
    app.playStartFrame = app.frame;
    if (app.audio.Loaded()) {
        if (playing) {
            app.audio.Seek(app.frame / kFps);
            app.audio.Play();
        } else {
            app.audio.Pause();
        }
    }
}

void Tick(App& app, double dt) {
    if (app.playing) {
        double target;
        if (app.audio.Loaded() && app.audio.Playing() && !app.audio.AtEnd()) {
            target = app.audio.Position() * kFps;
            // Keep the wall clock in step so playback carries on smoothly once
            // the music runs out before the motion does.
            app.playStartWall = NowSeconds();
            app.playStartFrame = target;
        } else {
            target = app.playStartFrame + (NowSeconds() - app.playStartWall) * kFps;
        }
        double last = LastFrame(app);
        const double loopIn = app.loopIn >= 0 ? app.loopIn : 0.0;
        if (app.loop && app.loopOut > loopIn)
            last = app.loopOut;
        if (target >= last) {
            if (app.loop && last > loopIn) {
                Seek(app, loopIn);
                SetPlaying(app, true);
                target = loopIn;
            } else {
                target = last;
                SetPlaying(app, false);
            }
        }
        app.frame = target;
    }
    ApplySkinningMode(app);
    const float stepDt = static_cast<float>(std::clamp(dt, 0.0, 0.1));
    for (auto& m : app.models)
        m->Update(static_cast<float>(app.frame), stepDt, app.physics);
}

namespace {

bool IsAudio(const std::string& ext) {
    static const char* kExts[] = {".wav", ".mp3", ".ogg", ".flac", ".m4a", ".aac", ".opus", ".wma"};
    for (const char* e : kExts) {
        if (ext == e)
            return true;
    }
    return false;
}

void AddCameraMotion(App& app, const std::vector<CameraKey>& keys) {
    Motion cam;
    cam.camera = keys;
    for (const auto& k : cam.camera)
        cam.lastFrame = std::max(cam.lastFrame, k.frame);
    app.cameraMotion.Merge(std::move(cam));
    app.motionCamera = true;
}

} // namespace

void LoadFile(App& app, const std::string& path, bool interactive) {
    const std::string ext = LowerExtension(path);
    const diag::Activity activity("loading " + path);
    try {
        if (ext == ".pmx" || ext == ".pmd") {
            auto instance = std::make_unique<ModelInstance>(LoadModel(path));
            for (auto& motion : app.pendingMotions)
                instance->AddMotion(std::move(motion));
            app.pendingMotions.clear();
            const auto& m = instance->GetModel();
            app.models.push_back(std::move(instance));
            app.selectedModel = static_cast<int>(app.models.size()) - 1;
            app.selectedBone = -1;
            app.selectedMorph = -1;
            SetStatus(app, "Loaded model " + m.name + " (" + std::to_string(m.vertices.size()) +
                               " vertices, " + std::to_string(m.bones.size()) + " bones, " +
                               std::to_string(m.rigidBodies.size()) + " rigid bodies)");
            Seek(app, app.frame);
        } else if (ext == ".x" || ext == ".vac") {
            auto accessory = std::make_unique<Accessory>(LoadAccessory(path));
            accessory->keys = {CurrentAccessoryKey(*accessory, 0)}; // MMD's frame-0 key
            const Accessory& a = *accessory;
            SetStatus(app, "Loaded accessory " + a.name + " (" + std::to_string(a.mesh.positions.size()) +
                               " vertices, " + std::to_string(a.mesh.indices.size() / 3) + " triangles, " +
                               std::to_string(a.mesh.materials.size()) + " materials)");
            app.accessories.push_back(std::move(accessory));
            app.selectedAccessory = static_cast<int>(app.accessories.size()) - 1;
        } else if (ext == ".vmd") {
            Motion motion = LoadVMD(path);
            if (!motion.camera.empty())
                AddCameraMotion(app, motion.camera);
            std::string target = "camera";
            if (motion.HasModelData()) {
                motion.camera.clear();
                if (ModelInstance* model = app.SelectedModel()) {
                    model->AddMotion(std::move(motion));
                    target = model->GetModel().name;
                } else {
                    app.pendingMotions.push_back(std::move(motion));
                    target = "the next model";
                }
            }
            SetStatus(app, "Loaded motion " + FileNameOf(path) + " -> " + target);
            Seek(app, app.frame);
        } else if (ext == ".pmm") {
            LoadPMM(app, path);
            Seek(app, app.frame);
        } else if (IsAudio(ext)) {
            std::string error;
            if (!app.audio.Load(path, &error))
                throw std::runtime_error(error);
            char buf[64];
            std::snprintf(buf, sizeof buf, " (%.1f s)", app.audio.Duration());
            SetStatus(app, "Loaded music " + FileNameOf(path) + buf);
            if (app.playing)
                SetPlaying(app, true);
        } else {
            throw std::runtime_error("unsupported file type " + ext);
        }
        AddRecentFile(app, path);
    } catch (const std::exception& e) {
        const std::string msg = FileNameOf(path) + ": " + e.what();
        if (interactive)
            ShowError(app, msg);
        else
            diag::Write("%s", msg.c_str());
    }
}

void RemoveModel(App& app, int index) {
    if (index < 0 || index >= static_cast<int>(app.models.size()))
        return;
    app.renderer->ReleaseModel(app.models[static_cast<std::size_t>(index)].get());
    app.models.erase(app.models.begin() + index);
    const auto remap = [index](int& parent) { // attachments follow the model list
        if (parent == index)
            parent = -1;
        else if (parent > index)
            --parent;
    };
    for (auto& a : app.accessories) {
        remap(a->parentModel);
        for (Accessory::Key& k : a->keys)
            remap(k.parentModel);
    }
    app.undo.clear();
    app.redo.clear();
    if (app.selectedModel >= static_cast<int>(app.models.size()))
        app.selectedModel = static_cast<int>(app.models.size()) - 1;
    app.selectedBone = -1;
    app.selectedMorph = -1;
}

void UnloadAll(App& app) {
    for (auto& m : app.models)
        app.renderer->ReleaseModel(m.get());
    app.models.clear();
    for (auto& a : app.accessories)
        app.renderer->ReleaseAccessory(a.get());
    app.accessories.clear();
    app.selectedAccessory = -1;
    app.pendingMotions.clear();
    app.cameraMotion = Motion{};
    app.audio.Unload();
    app.playing = false;
    app.frame = 0;
    app.selectedModel = app.selectedBone = app.selectedMorph = -1;
    app.undo.clear();
    app.redo.clear();
    app.cameraEdited = false;
    app.projectPath.clear();
    UpdateWindowTitle(app);
}

void ProcessQueues(App& app) {
    std::vector<std::string> opens;
    std::vector<App::SaveRequest> saves;
    {
        std::lock_guard<std::mutex> lock(app.queueMutex);
        opens.swap(app.openQueue);
        saves.swap(app.saveQueue);
    }
    for (const auto& f : opens)
        LoadFile(app, f, true);
    for (const auto& s : saves) {
        const diag::Activity activity("saving " + s.path);
        if (s.kind == App::SaveKind::Project) {
            SaveProject(app, s.path);
            continue;
        }
        if (s.kind == App::SaveKind::ExportPath) {
            app.exportSettings.path = s.path;
            continue;
        }
        std::string path = s.path;
        if (LowerExtension(path) != ".vmd")
            path += ".vmd";
        try {
            if (s.model < 0) {
                Motion cam;
                cam.camera = app.cameraMotion.camera;
                SaveVMD(cam, path, Utf8ToSjis("カメラ・照明"));
            } else if (s.model < static_cast<int>(app.models.size())) {
                const ModelInstance& m = *app.models[static_cast<std::size_t>(s.model)];
                SaveVMD(m.GetMotion(), path, Utf8ToSjis(m.GetModel().name));
            }
            SetStatus(app, "Saved " + path);
        } catch (const std::exception& e) {
            ShowError(app, e.what());
        }
    }
}

void PushUndo(App& app, int model) {
    if (model < -1 || model >= static_cast<int>(app.models.size()))
        return;
    App::UndoEntry e;
    e.model = model;
    if (model < 0) {
        e.motion = app.cameraMotion;
    } else {
        const ModelInstance& m = *app.models[static_cast<std::size_t>(model)];
        e.motion = m.GetMotion();
        e.pose = m.GetPoseEdits();
    }
    app.undo.push_back(std::move(e));
    if (app.undo.size() > 100)
        app.undo.erase(app.undo.begin());
    app.redo.clear();
}

void PushAccessoryUndo(App& app, int accessory, const AccessoryState& before) {
    if (accessory < 0 || accessory >= static_cast<int>(app.accessories.size()))
        return;
    App::UndoEntry e;
    e.model = -1;
    e.hasMotion = false;
    e.accessory = accessory;
    e.accessoryState = before;
    app.undo.push_back(std::move(e));
    if (app.undo.size() > 200)
        app.undo.erase(app.undo.begin());
    app.redo.clear();
}

void RegisterAccessory(App& app, int accessory) {
    if (accessory < 0 || accessory >= static_cast<int>(app.accessories.size()))
        return;
    Accessory& a = *app.accessories[static_cast<std::size_t>(accessory)];
    PushAccessoryUndo(app, accessory, SaveAccessoryState(a));
    const std::uint32_t frame = static_cast<std::uint32_t>(std::lround(std::max(0.0, app.frame)));
    RegisterAccessoryKey(a, frame);
    a.appliedFrame = app.frame;
    SetStatus(app, "Registered accessory key " + a.name + " at frame " + std::to_string(frame));
}

bool DeleteAccessoryKeyAtFrame(App& app, int accessory) {
    if (accessory < 0 || accessory >= static_cast<int>(app.accessories.size()))
        return false;
    Accessory& a = *app.accessories[static_cast<std::size_t>(accessory)];
    const std::uint32_t frame = static_cast<std::uint32_t>(std::lround(std::max(0.0, app.frame)));
    if (frame == 0 || !AccessoryHasKeyAt(a, frame))
        return false;
    PushAccessoryUndo(app, accessory, SaveAccessoryState(a));
    DeleteAccessoryKey(a, frame);
    SetStatus(app, "Deleted accessory key " + a.name + " at frame " + std::to_string(frame));
    return true;
}

void PushPoseUndo(App& app, int model, const ModelInstance::PoseEdits& before) {
    if (model < 0 || model >= static_cast<int>(app.models.size()))
        return;
    App::UndoEntry e;
    e.model = model;
    e.hasMotion = false;
    e.pose = before;
    app.undo.push_back(std::move(e));
    if (app.undo.size() > 200)
        app.undo.erase(app.undo.begin());
    app.redo.clear();
}

namespace {

void SwapHistory(App& app, std::vector<App::UndoEntry>& from, std::vector<App::UndoEntry>& to,
                 const char* what) {
    while (!from.empty()) {
        App::UndoEntry e = std::move(from.back());
        from.pop_back();
        if (e.accessory >= 0) {
            if (e.accessory >= static_cast<int>(app.accessories.size()))
                continue;
            Accessory& a = *app.accessories[static_cast<std::size_t>(e.accessory)];
            App::UndoEntry back;
            back.model = -1;
            back.hasMotion = false;
            back.accessory = e.accessory;
            back.accessoryState = SaveAccessoryState(a);
            RestoreAccessoryState(a, e.accessoryState);
            app.selectedAccessory = e.accessory;
            to.push_back(std::move(back));
            SetStatus(app, what);
            return;
        }
        if (e.model < -1 || e.model >= static_cast<int>(app.models.size()))
            continue;
        App::UndoEntry back;
        back.model = e.model;
        back.hasMotion = e.hasMotion;
        if (e.model < 0) {
            back.motion = app.cameraMotion;
            app.cameraMotion = std::move(e.motion);
        } else {
            ModelInstance& m = *app.models[static_cast<std::size_t>(e.model)];
            back.pose = m.GetPoseEdits();
            if (e.hasMotion) {
                back.motion = m.GetMotion();
                m.SetMotion(std::move(e.motion));
            }
            m.SetPoseEdits(e.pose);
        }
        to.push_back(std::move(back));
        SetStatus(app, what);
        return;
    }
}

} // namespace

void Undo(App& app) { SwapHistory(app, app.undo, app.redo, "Undo"); }
void Redo(App& app) { SwapHistory(app, app.redo, app.undo, "Redo"); }

void OpenFileDialog(App& app) {
    static const SDL_DialogFileFilter filters[] = {
        {"MMD files", "pmx;pmd;x;vac;vmd;pmm;wav;mp3;ogg;flac;m4a;aac;opus"},
        {"Models", "pmx;pmd"},
        {"Accessories", "x;vac"},
        {"Motions", "vmd"},
        {"Projects", "pmm"},
        {"Music", "wav;mp3;ogg;flac;m4a;aac;opus"},
    };
    SDL_ShowOpenFileDialog(
        [](void* user, const char* const* files, int) {
            if (!files)
                return;
            auto* a = static_cast<App*>(user);
            std::lock_guard<std::mutex> lock(a->queueMutex);
            for (; *files; ++files)
                a->openQueue.emplace_back(*files);
            WakeMainLoop();
        },
        &app, app.window, filters, 6, nullptr, true);
}

void SaveMotionDialog(App& app, int model) {
    static const SDL_DialogFileFilter filters[] = {{"VMD motion", "vmd"}};
    struct Ctx {
        App* app;
        int model;
    };
    // SDL calls the callback exactly once; it takes the context back over.
    auto ctx = std::make_unique<Ctx>(Ctx{&app, model});
    SDL_ShowSaveFileDialog(
        [](void* user, const char* const* files, int) {
            const std::unique_ptr<Ctx> c(static_cast<Ctx*>(user));
            if (files && files[0]) {
                std::lock_guard<std::mutex> lock(c->app->queueMutex);
                c->app->saveQueue.push_back({files[0], c->model});
                WakeMainLoop();
            }
        },
        ctx.release(), app.window, filters, 1, nullptr);
}

void SaveProject(App& app, const std::string& requested) {
    std::string path = requested;
    if (LowerExtension(path) != ".pmm")
        path += ".pmm";
    try {
        std::vector<std::string> warnings;
        SavePMM(app, path, &warnings);
        app.projectPath = path;
        UpdateWindowTitle(app);
        SetStatus(app, "Saved project " + path);
        if (!warnings.empty()) {
            std::string msg = "The project was saved, but:\n";
            for (const auto& w : warnings)
                msg += "\n" + w;
            ShowError(app, msg);
        }
    } catch (const std::exception& e) {
        ShowError(app, "Cannot save " + path + ": " + e.what());
    }
}

namespace {

void SaveDialog(App& app, const SDL_DialogFileFilter* filters, int count, App::SaveKind kind,
                const std::string& suggestion) {
    struct Ctx {
        App* app;
        App::SaveKind kind;
    };
    auto ctx = std::make_unique<Ctx>(Ctx{&app, kind});
    SDL_ShowSaveFileDialog(
        [](void* user, const char* const* files, int) {
            const std::unique_ptr<Ctx> c(static_cast<Ctx*>(user)); // called exactly once
            if (files && files[0]) {
                std::lock_guard<std::mutex> lock(c->app->queueMutex);
                c->app->saveQueue.push_back({files[0], 0, c->kind});
                WakeMainLoop();
            }
        },
        ctx.release(), app.window, filters, count, suggestion.empty() ? nullptr : suggestion.c_str());
}

} // namespace

void SaveProjectDialog(App& app) {
    static const SDL_DialogFileFilter filters[] = {{"MikuMikuDance project", "pmm"}};
    SaveDialog(app, filters, 1, App::SaveKind::Project, app.projectPath);
}

void ExportPathDialog(App& app) {
    static const SDL_DialogFileFilter filters[] = {{"Video", "mp4;mkv;mov;webm"}};
    std::string suggestion = app.exportSettings.path;
    if (suggestion.empty() && !app.projectPath.empty()) {
        suggestion = app.projectPath;
        suggestion.replace(suggestion.size() - 4, 4, ".mp4");
    }
    SaveDialog(app, filters, 1, App::SaveKind::ExportPath, suggestion);
}

void UpdateWindowTitle(App& app) {
    if (!app.window)
        return;
    const std::string title =
        app.projectPath.empty() ? "FuwaFuwaDance" : "FuwaFuwaDance [" + app.projectPath + "]";
    SDL_SetWindowTitle(app.window, title.c_str());
}

namespace {

bool InFitRange(const CameraFit& fit, double frame) {
    return fit.allFrames || (frame >= fit.start && frame <= fit.end);
}

} // namespace

float ModelHeadHeight(const ModelInstance& inst) {
    const Model& m = inst.GetModel();
    for (const char* name : {"頭", "head", "Head", "HEAD", "首", "neck", "Neck"}) {
        for (const Bone& b : m.bones)
            if (b.name == name)
                return b.position.y;
    }
    // no head bone: about 87 % of the model's height
    float top = 0;
    for (const Vertex& v : m.vertices)
        top = std::max(top, v.position.y);
    return top * 0.87f;
}

float CameraHeadHeight(const Motion& camera) {
    const auto& keys = camera.camera;
    if (keys.empty())
        return 0;
    // Close shots (the nearest 30 % of keys) mostly aim at the face, which
    // sits about one unit above the head bone.
    std::vector<const CameraKey*> sorted;
    for (const CameraKey& k : keys)
        sorted.push_back(&k);
    std::sort(sorted.begin(), sorted.end(),
              [](const CameraKey* a, const CameraKey* b) { return std::fabs(a->distance) < std::fabs(b->distance); });
    const std::size_t n = std::max<std::size_t>(1, sorted.size() * 3 / 10);
    std::vector<float> ys;
    for (std::size_t i = 0; i < n; ++i)
        ys.push_back(sorted[i]->target.y);
    std::nth_element(ys.begin(), ys.begin() + static_cast<std::ptrdiff_t>(ys.size() / 2), ys.end());
    return ys[ys.size() / 2] - 1.0f;
}

void AutoCameraFit(const App& app, CameraFit& fit, int model) {
    fit.model = model;
    fit.offsetY = 0;
    fit.modelHead = model >= 0 && model < static_cast<int>(app.models.size())
                        ? ModelHeadHeight(*app.models[static_cast<std::size_t>(model)])
                        : 0;
    fit.cameraHead = CameraHeadHeight(app.cameraMotion);
    fit.scale = fit.modelHead > 1 && fit.cameraHead > 1
                    ? std::clamp(std::round(fit.modelHead / fit.cameraHead * 100.0f) / 100.0f, 0.3f, 3.0f)
                    : 1.0f;
}

void ApplyCameraFit(App& app) {
    CameraFit& fit = app.cameraFit;
    fit.preview = false;
    if (app.cameraMotion.camera.empty() || (fit.scale == 1.0f && fit.offsetY == 0.0f))
        return;
    PushUndo(app, -1);
    int changed = 0;
    for (CameraKey& k : app.cameraMotion.camera) {
        if (!InFitRange(fit, k.frame))
            continue;
        k.target.y = k.target.y * fit.scale + fit.offsetY;
        k.distance *= fit.scale;
        ++changed;
    }
    char buf[128];
    std::snprintf(buf, sizeof buf, "Camera fitted: %d key(s), height x%.2f, %+.2f", changed, fit.scale, fit.offsetY);
    SetStatus(app, buf);
}

ViewCamera CurrentCamera(const App& app) {
    if (app.motionCamera && !app.cameraMotion.camera.empty() && !app.cameraEdited) {
        const CameraKey k = SampleCamera(app.cameraMotion.camera, static_cast<float>(app.frame));
        ViewCamera c;
        c.target = k.target;
        c.rotation = k.rotation;
        c.distance = k.distance;
        c.fov = k.fov;
        const CameraFit& fit = app.cameraFit;
        if (fit.preview && InFitRange(fit, app.frame)) {
            c.target.y = c.target.y * fit.scale + fit.offsetY;
            c.distance *= fit.scale;
        }
        return c;
    }
    return app.freeCamera;
}

ViewCamera& EditCamera(App& app) {
    if (app.motionCamera && !app.cameraMotion.camera.empty() && !app.cameraEdited) {
        app.freeCamera = CurrentCamera(app);
        app.cameraEdited = true;
    }
    return app.freeCamera;
}

void TakeOverCamera(App& app) { EditCamera(app); }

void RegisterCameraKey(App& app) {
    const ViewCamera v = CurrentCamera(app);
    const auto frame = static_cast<std::uint32_t>(std::max(0.0, std::floor(app.frame + 1e-6)));
    PushUndo(app, -1);
    auto& keys = app.cameraMotion.camera;
    auto it = std::lower_bound(keys.begin(), keys.end(), frame,
                               [](const CameraKey& k, std::uint32_t f) { return k.frame < f; });
    if (it == keys.end() || it->frame != frame) {
        CameraKey k; // linear interpolation, perspective
        k.frame = frame;
        it = keys.insert(it, k);
    }
    it->target = v.target;
    it->rotation = v.rotation;
    it->distance = v.distance;
    it->fov = v.fov;
    app.cameraMotion.lastFrame = keys.empty() ? 0 : keys.back().frame;
    app.motionCamera = true;
    app.cameraEdited = false;
    SetStatus(app, "Registered camera key at frame " + std::to_string(frame));
}

bool DeleteCameraKey(App& app) {
    const auto frame = static_cast<std::uint32_t>(std::max(0.0, std::floor(app.frame + 1e-6)));
    auto& keys = app.cameraMotion.camera;
    auto it = std::find_if(keys.begin(), keys.end(), [&](const CameraKey& k) { return k.frame == frame; });
    if (it == keys.end())
        return false;
    PushUndo(app, -1);
    // keep the view where it is when the key goes away
    const ViewCamera v = CurrentCamera(app);
    keys.erase(it);
    app.cameraMotion.lastFrame = keys.empty() ? 0 : keys.back().frame;
    if (keys.empty()) {
        app.freeCamera = v;
        app.motionCamera = false;
    }
    app.cameraEdited = false;
    SetStatus(app, "Deleted camera key at frame " + std::to_string(frame));
    return true;
}

void Orbit(App& app, float dx, float dy) {
    TakeOverCamera(app);
    app.freeCamera.rotation.y -= dx * 0.006f;
    app.freeCamera.rotation.x -= dy * 0.006f;
    app.freeCamera.rotation.x = std::clamp(app.freeCamera.rotation.x, -1.55f, 1.55f);
}

void Pan(App& app, float dx, float dy) {
    TakeOverCamera(app);
    ViewCamera& c = app.freeCamera;
    const glm::mat4 v = Renderer::ViewMatrix(c);
    const glm::vec3 right(v[0][0], v[1][0], v[2][0]);
    const glm::vec3 up(v[0][1], v[1][1], v[2][1]);
    const float k = std::max(std::fabs(c.distance), 5.0f) * 0.0015f;
    c.target += (-right * dx + up * dy) * k;
}

void Zoom(App& app, float wheel) {
    TakeOverCamera(app);
    app.freeCamera.distance *= std::pow(0.9f, wheel);
    if (std::fabs(app.freeCamera.distance) < 1.0f)
        app.freeCamera.distance = app.freeCamera.distance < 0 ? -1.0f : 1.0f;
}

void ApplyQualityPreset(QualitySettings& q, int preset) {
    q.preset = preset;
    switch (preset) {
    case QualitySettings::Low:
        q.msaa = 0;
        q.renderScale = 0.75f;
        q.shadowMapSize = 1024;
        break;
    case QualitySettings::Medium:
        q.msaa = 2;
        q.renderScale = 1.0f;
        q.shadowMapSize = 2048;
        break;
    case QualitySettings::High:
        q.msaa = 4;
        q.renderScale = 1.0f;
        q.shadowMapSize = 4096;
        break;
    default:
        break;
    }
}

void WakeMainLoop() {
    SDL_Event e{};
    e.type = SDL_EVENT_USER;
    SDL_PushEvent(&e); // thread safe
}

std::vector<AccessoryDraw> VisibleAccessories(const App& app) {
    std::vector<AccessoryDraw> out;
    for (const auto& a : app.accessories) {
        if (!a->visible || a->opacity <= 0.0f)
            continue;
        const ModelInstance* parent = a->parentModel >= 0 && a->parentModel < static_cast<int>(app.models.size())
                                          ? app.models[static_cast<std::size_t>(a->parentModel)].get()
                                          : nullptr;
        out.push_back({a.get(), AccessoryWorld(*a, parent)});
    }
    return out;
}

void RemoveAccessory(App& app, int index) {
    if (index < 0 || index >= static_cast<int>(app.accessories.size()))
        return;
    app.renderer->ReleaseAccessory(app.accessories[static_cast<std::size_t>(index)].get());
    app.accessories.erase(app.accessories.begin() + index);
    // undo entries name accessories by index
    for (auto* history : {&app.undo, &app.redo}) {
        history->erase(std::remove_if(history->begin(), history->end(),
                                      [index](const App::UndoEntry& e) { return e.accessory == index; }),
                       history->end());
        for (App::UndoEntry& e : *history)
            if (e.accessory > index)
                --e.accessory;
    }
    if (app.selectedAccessory >= static_cast<int>(app.accessories.size()))
        app.selectedAccessory = static_cast<int>(app.accessories.size()) - 1;
}

void RenderScene(App& app, int x, int y, int w, int h, float pixelScale, int shadowMapSize) {
    RenderOptions options = app.options;
    options.pixelScale = pixelScale;
    if (shadowMapSize > 0)
        options.shadowMapSize = shadowMapSize;
    app.renderer->BeginFrame(x, y, w, h, CurrentCamera(app), options);
    std::vector<const ModelInstance*> visible;
    for (auto& m : app.models) {
        if (m->visible)
            visible.push_back(m.get());
    }
    for (auto& a : app.accessories)
        ApplyAccessoryKeys(*a, app.frame);
    const std::vector<AccessoryDraw> accessories = VisibleAccessories(app);
    app.renderer->RenderShadowMap(visible, accessories);
    app.renderer->DrawGrid();
    app.renderer->DrawAccessories(accessories);
    for (auto& m : app.models) {
        if (m->visible)
            app.renderer->DrawModel(*m);
    }
    app.renderer->EndFrame();
}

} // namespace mds
