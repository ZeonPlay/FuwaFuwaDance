#include "perf.hpp"

#include <algorithm>
#include <ctime>

namespace mds::perf {
namespace {

constexpr int kCount = static_cast<int>(Section::Count);
constexpr double kWindow = 0.5; // seconds averaged per report

double g_section[kCount] = {}; // this frame
Counters g_counters;           // this frame

// running window
double g_sumSection[kCount] = {};
double g_sumFrame = 0, g_worst = 0, g_sumGpu = 0, g_windowStart = -1;
int g_frames = 0, g_gpuFrames = 0;
Counters g_sumCounters;

Report g_last; // published
Report g_info; // owner-provided fields

} // namespace

const char* Name(Section s) {
    switch (s) {
    case Section::Events: return "Events";
    case Section::Ui: return "UI";
    case Section::Animation: return "Animation";
    case Section::Physics: return "Physics";
    case Section::Skinning: return "Skinning";
    case Section::Upload: return "Upload";
    case Section::Shadow: return "Shadow map";
    case Section::Draw: return "Draw";
    case Section::Present: return "Present";
    case Section::Count: break;
    }
    return "?";
}

double Now() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) * 1e-9;
}

void Add(Section s, double seconds) { g_section[static_cast<int>(s)] += seconds; }

Scope::Scope(Section s) : section_(s), start_(Now()) {}
Scope::~Scope() { Add(section_, Now() - start_); }

Counters& FrameCounters() { return g_counters; }

Report& Info() { return g_info; }

void EndFrame(double frameSeconds, double gpuMs) {
    const double now = Now();
    if (g_windowStart < 0)
        g_windowStart = now;
    for (int i = 0; i < kCount; ++i) {
        g_sumSection[i] += g_section[i];
        g_section[i] = 0;
    }
    g_sumFrame += frameSeconds;
    g_worst = std::max(g_worst, frameSeconds);
    if (gpuMs >= 0) {
        g_sumGpu += gpuMs;
        ++g_gpuFrames;
    }
    g_sumCounters.drawCalls += g_counters.drawCalls;
    g_sumCounters.triangles += g_counters.triangles;
    g_sumCounters.uploadBytes += g_counters.uploadBytes;
    g_sumCounters.shadowPasses += g_counters.shadowPasses;
    g_sumCounters.culled += g_counters.culled;
    g_counters = Counters{};
    ++g_frames;

    const double span = now - g_windowStart;
    if (span < kWindow)
        return;
    Report r = g_info;
    const double n = g_frames;
    for (int i = 0; i < kCount; ++i)
        r.sectionMs[i] = g_sumSection[i] / n * 1000.0;
    r.frameMs = g_sumFrame / n * 1000.0;
    r.worstMs = g_worst * 1000.0;
    r.gpuMs = g_gpuFrames ? g_sumGpu / g_gpuFrames : -1;
    r.fps = n / span;
    r.counters.drawCalls = static_cast<int>(g_sumCounters.drawCalls / g_frames);
    r.counters.triangles = g_sumCounters.triangles / g_frames;
    r.counters.uploadBytes = g_sumCounters.uploadBytes / g_frames;
    r.counters.shadowPasses = g_sumCounters.shadowPasses;
    r.counters.culled = g_sumCounters.culled / g_frames;
    g_last = r;

    for (double& v : g_sumSection)
        v = 0;
    g_sumFrame = g_worst = g_sumGpu = 0;
    g_frames = g_gpuFrames = 0;
    g_sumCounters = Counters{};
    g_windowStart = now;
}

const Report& Last() { return g_last; }

} // namespace mds::perf
