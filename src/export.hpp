// Video export: renders the scene frame by frame offscreen and pipes the
// pixels to the ffmpeg command line tool (like MikuMikuDance's AVI output).
#pragma once

#include <memory>
#include <string>
#include <vector>

#include "process.hpp"
#include "raii.hpp"

namespace mds {

struct App;

struct VideoExportSettings {
    std::string path;      // .mp4 / .mkv / .mov (H.264 + AAC), .webm (VP9 + Opus)
    int width = 1920;
    int height = 1080;
    int fps = 30;          // output frames per second (motion runs at 30)
    int startFrame = 0;    // motion frames, inclusive
    int endFrame = 0;
    bool audio = true;     // mux the loaded music
    int quality = 18;      // x264 CRF / VP9 CRF-like (lower: better)
};

class VideoExporter {
public:
    VideoExporter();
    ~VideoExporter();
    VideoExporter(const VideoExporter&) = delete;
    VideoExporter& operator=(const VideoExporter&) = delete;

    // Starts ffmpeg and seeks the scene to the start frame.  Needs a current
    // OpenGL context.  On failure returns false with *error set.
    bool Start(App& app, const VideoExportSettings& settings, std::string* error);
    // Renders frames for about `budget` seconds.  Returns false once the
    // export has finished (successfully or not); see Result().
    bool Step(App& app, double budget);
    void Cancel();

    bool Active() const { return active_; }
    int FramesDone() const { return done_; }
    int FrameCount() const { return count_; }
    double CurrentMotionFrame() const;
    const VideoExportSettings& Settings() const { return settings_; }
    // After the export: empty on success, else what went wrong.
    const std::string& Error() const { return error_; }
    bool Succeeded() const { return finished_ && error_.empty(); }
    double ReturnFrame() const { return savedFrame_; }

private:
    void Finish(bool cancelled);
    struct GpuTargets; // GL render targets (gl.hpp owners), only while exporting

    VideoExportSettings settings_;
    bool active_ = false;
    bool finished_ = false;
    int done_ = 0;
    int count_ = 0;
    std::string error_;
    std::string logPath_;
    UniqueFd pipe_;       // our end of ffmpeg's stdin
    ChildProcess ffmpeg_; // stopped and reaped if still running when destroyed
    std::unique_ptr<GpuTargets> gpu_;
    std::vector<unsigned char> pixels_;
    double savedFrame_ = 0; // where the cursor was before the export
};

} // namespace mds
