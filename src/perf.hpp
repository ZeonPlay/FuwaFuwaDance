// Lightweight per-frame profiling for the performance overlay (F3): CPU time
// per section of the frame, GPU time of the scene and renderer counters.
// Always on: a section costs two clock reads.  Main thread only.
#pragma once

#include <cstdint>

namespace mds::perf {

enum class Section {
    Events,    // input, file/save queue
    Ui,        // building the ImGui panels
    Animation, // keys, morphs, IK, bone matrices
    Physics,   // Bullet step
    Skinning,  // vertex skinning (CPU)
    Upload,    // vertex data to the GPU
    Shadow,    // self-shadow map pass (CPU side)
    Draw,      // scene draw calls (CPU side)
    Present,   // ImGui draw + blit + swap (waits for vsync)
    Count
};

const char* Name(Section s);

void Add(Section s, double seconds);

class Scope {
public:
    explicit Scope(Section s);
    ~Scope();
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    Section section_;
    double start_;
};

struct Counters {
    int drawCalls = 0;
    std::int64_t triangles = 0;
    std::int64_t uploadBytes = 0;
    int shadowPasses = 0;
    int culled = 0; // models / accessory parts skipped by frustum culling
};
Counters& FrameCounters(); // add to these while drawing

// Averages over the last half second.
struct Report {
    double sectionMs[static_cast<int>(Section::Count)] = {};
    double frameMs = 0;    // whole loop iteration
    double worstMs = 0;    // slowest frame in the window
    double gpuMs = -1;     // scene on the GPU (-1: unknown)
    double fps = 0;
    Counters counters;     // per frame
    int renderW = 0, renderH = 0; // scene resolution
    int msaa = 0;
    int shadowSize = 0;
    bool idle = false;     // power saving: not redrawing
};

// Called once per loop iteration with its duration; folds the frame into
// the running window.  gpuMs < 0 when no GPU time is available yet.
void EndFrame(double frameSeconds, double gpuMs);
const Report& Last();
Report& Info(); // renderW/H, msaa, shadowSize, idle: set by the owner

double Now();

} // namespace mds::perf
