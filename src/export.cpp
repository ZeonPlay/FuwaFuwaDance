#include "export.hpp"

#include <epoxy/gl.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <unistd.h>

#include "app.hpp"
#include "diag.hpp"
#include "fs.hpp"
#include "gl.hpp"
#include "process.hpp"

namespace mds {
namespace {

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
    return s;
}

// Last few lines of ffmpeg's log, for the error message.
std::string LogTail(const std::string& path) {
    std::ifstream f(path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(f, line)) {
        if (!line.empty())
            lines.push_back(line);
    }
    std::string out;
    for (std::size_t i = lines.size() > 6 ? lines.size() - 6 : 0; i < lines.size(); ++i)
        out += "\n" + lines[i];
    return out;
}

} // namespace

struct VideoExporter::GpuTargets {
    gl::Framebuffer fbo;        // multisampled scene
    gl::Renderbuffer color, depth;
    gl::Framebuffer resolveFbo; // single sample, read back
    gl::Renderbuffer resolveColor;
};

// An unfinished export is cancelled: ffmpeg is stopped and the partial file
// removed.  The pipe, the process and the GL objects free themselves.
VideoExporter::VideoExporter() = default;
VideoExporter::~VideoExporter() { Cancel(); }

double VideoExporter::CurrentMotionFrame() const {
    return settings_.startFrame + static_cast<double>(done_) * kFps / settings_.fps;
}

bool VideoExporter::Start(App& app, const VideoExportSettings& in, std::string* error) {
    settings_ = in;
    settings_.width = std::max(16, settings_.width & ~1); // yuv420p needs even sizes
    settings_.height = std::max(16, settings_.height & ~1);
    settings_.fps = std::clamp(settings_.fps, 1, 240);
    settings_.startFrame = std::max(0, settings_.startFrame);
    if (settings_.endFrame < settings_.startFrame) {
        *error = "the end frame is before the start frame";
        return false;
    }
    if (settings_.path.empty()) {
        *error = "no output file";
        return false;
    }
    const std::string ext = LowerExtension(settings_.path);
    if (ext != ".mp4" && ext != ".mkv" && ext != ".mov" && ext != ".webm" && ext != ".avi") {
        settings_.path += ".mp4";
    }
    const bool webm = Lower(LowerExtension(settings_.path)) == ".webm";
    // frames at the output rate covering [start, end] motion frames
    count_ = static_cast<int>((settings_.endFrame - settings_.startFrame) * settings_.fps / kFps) + 1;
    done_ = 0;
    error_.clear();
    finished_ = false;

    // ---- framebuffers --------------------------------------------------------
    const int w = settings_.width, h = settings_.height;
    GLint maxSamples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &maxSamples);
    const int samples = std::min(4, static_cast<int>(maxSamples));
    auto gpu = std::make_unique<GpuTargets>();
    gpu->fbo = gl::Framebuffer::Create();
    glBindFramebuffer(GL_FRAMEBUFFER, gpu->fbo);
    gpu->color = gl::Renderbuffer::Create();
    glBindRenderbuffer(GL_RENDERBUFFER, gpu->color);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, gpu->color);
    gpu->depth = gl::Renderbuffer::Create();
    glBindRenderbuffer(GL_RENDERBUFFER, gpu->depth);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, gpu->depth);
    bool ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    gpu->resolveFbo = gl::Framebuffer::Create();
    glBindFramebuffer(GL_FRAMEBUFFER, gpu->resolveFbo);
    gpu->resolveColor = gl::Renderbuffer::Create();
    glBindRenderbuffer(GL_RENDERBUFFER, gpu->resolveColor);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, gpu->resolveColor);
    ok = ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!ok) {
        *error = "cannot create a " + std::to_string(w) + "x" + std::to_string(h) + " render target";
        return false; // gpu frees the objects
    }
    pixels_.resize(static_cast<std::size_t>(w) * h * 4);

    // ---- ffmpeg ---------------------------------------------------------------
    char size[32], rate[16], crf[16], start[32], duration[32];
    std::snprintf(size, sizeof size, "%dx%d", w, h);
    std::snprintf(rate, sizeof rate, "%d", settings_.fps);
    std::snprintf(crf, sizeof crf, "%d", std::clamp(settings_.quality, 0, 51));
    std::snprintf(start, sizeof start, "%.6f", settings_.startFrame / kFps);
    std::snprintf(duration, sizeof duration, "%.6f", static_cast<double>(count_) / settings_.fps);
    std::vector<std::string> args = {"ffmpeg", "-nostdin", "-hide_banner", "-loglevel", "error", "-y",
                                     "-f", "rawvideo", "-pix_fmt", "rgba", "-s", size, "-r", rate,
                                     "-i", "pipe:0"};
    const bool withAudio = settings_.audio && app.audio.Loaded() &&
                           settings_.startFrame / kFps < app.audio.Duration();
    if (withAudio) {
        args.insert(args.end(), {"-ss", start, "-i", app.audio.Path()});
        args.insert(args.end(), {"-map", "0:v", "-map", "1:a"});
    }
    args.insert(args.end(), {"-vf", "vflip"});
    if (webm) {
        args.insert(args.end(), {"-c:v", "libvpx-vp9", "-crf", crf, "-b:v", "0", "-row-mt", "1",
                                 "-pix_fmt", "yuv420p"});
        if (withAudio)
            args.insert(args.end(), {"-c:a", "libopus", "-b:a", "192k"});
    } else {
        args.insert(args.end(), {"-c:v", "libx264", "-preset", "medium", "-crf", crf, "-pix_fmt", "yuv420p"});
        if (withAudio)
            args.insert(args.end(), {"-c:a", "aac", "-b:a", "256k"});
        if (LowerExtension(settings_.path) == ".mp4" || LowerExtension(settings_.path) == ".mov")
            args.insert(args.end(), {"-movflags", "+faststart"});
    }
    args.insert(args.end(), {"-t", duration, settings_.path});

    logPath_ = settings_.path + ".ffmpeg.log";
    Pipe pipe;
    if (!MakePipe(pipe, error))
        return false;
    const UniqueFd log = OpenForWrite(logPath_); // closed here once the child has it
    std::signal(SIGPIPE, SIG_IGN); // ffmpeg exiting must not kill us
    ChildProcess ffmpeg = Spawn(args, pipe.read.get(), log.get(), log.get(), error);
    if (!ffmpeg.Running()) {
        std::error_code ec;
        std::filesystem::remove(logPath_, ec);
        return false;
    }
    // pipe.read closes at the end of this scope: only ffmpeg keeps it open,
    // so it sees end of input when we close our write end
    pipe_ = std::move(pipe.write);
    ffmpeg_ = std::move(ffmpeg);
    gpu_ = std::move(gpu);

    savedFrame_ = app.frame;
    if (app.playing)
        SetPlaying(app, false);
    Seek(app, settings_.startFrame); // also re-seats physics
    active_ = true;
    diag::Write("export started: %s, %dx%d, %d fps, frames %d-%d (%d video frames)", settings_.path.c_str(),
                settings_.width, settings_.height, settings_.fps, settings_.startFrame, settings_.endFrame, count_);
    return true;
}

bool VideoExporter::Step(App& app, double budget) {
    if (!active_)
        return false;
    const double until = NowSeconds() + budget;
    const int w = settings_.width, h = settings_.height;
    const float dt = 1.0f / static_cast<float>(settings_.fps);
    do {
        if (done_ >= count_) {
            Finish(false);
            return false;
        }
        const double frame = CurrentMotionFrame();
        app.frame = frame;
        for (auto& m : app.models)
            m->Update(static_cast<float>(frame), dt, app.physics);

        GLint prev = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev);
        glBindFramebuffer(GL_FRAMEBUFFER, gpu_->fbo);
        glViewport(0, 0, w, h);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
        RenderScene(app, 0, 0, w, h);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, gpu_->fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, gpu_->resolveFbo);
        glDisable(GL_SCISSOR_TEST);
        glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, gpu_->resolveFbo);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, pixels_.data());
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev));
        // force opaque output (the scene is opaque; the alpha channel may not be)
        for (std::size_t i = 3; i < pixels_.size(); i += 4)
            pixels_[i] = 255;

        const unsigned char* p = pixels_.data();
        std::size_t left = pixels_.size();
        while (left > 0) {
            const ssize_t n = write(pipe_.get(), p, left);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                error_ = "ffmpeg stopped accepting frames";
                Finish(true);
                return false;
            }
            p += n;
            left -= static_cast<std::size_t>(n);
        }
        ++done_;
    } while (NowSeconds() < until);
    return true;
}

void VideoExporter::Cancel() {
    if (!active_)
        return;
    error_ = "cancelled";
    Finish(true);
}

void VideoExporter::Finish(bool cancelled) {
    pipe_.reset(); // end of input for ffmpeg
    if (ffmpeg_.Running()) {
        if (cancelled) {
            const int status = ffmpeg_.Terminate();
            if (error_ != "cancelled" && ExitedWith(status, 127))
                error_ = "ffmpeg is not installed";
            else if (error_ != "cancelled" && !error_.empty())
                error_ += ":" + LogTail(logPath_);
        } else {
            const int status = ffmpeg_.Wait();
            if (ExitedWith(status, 127))
                error_ = "ffmpeg is not installed";
            else if (!ExitedWith(status, 0))
                error_ = "ffmpeg failed:" + LogTail(logPath_);
        }
    }
    std::error_code ec;
    std::filesystem::remove(logPath_, ec); // its tail is in error_ when it matters
    if (!error_.empty())
        std::filesystem::remove(settings_.path, ec); // no half-written videos
    gpu_.reset();
    active_ = false;
    finished_ = true;
    if (error_.empty())
        diag::Write("export finished: %s (%d frames)", settings_.path.c_str(), done_);
    else
        diag::Write("export stopped after %d / %d frames: %s", done_, count_, error_.c_str());
    pixels_.clear();
    pixels_.shrink_to_fit();
}

} // namespace mds
