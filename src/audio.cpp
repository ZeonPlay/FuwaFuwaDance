#include "audio.hpp"

#include "process.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdio>
#include <cerrno>
#include <unistd.h>

namespace mds {

namespace {
// Lock order: SDL's stream lock, then Audio::mutex_.  SDL holds the stream
// lock while it runs Audio::Callback, which takes mutex_; taking them the
// other way round (mutex_, then an SDL call on the stream) deadlocked the
// main thread against the audio thread ("Not Responding" while playing).
class StreamLock {
public:
    StreamLock(SDL_AudioStream* stream, std::mutex& mutex) : stream_(stream) {
        if (stream_)
            SDL_LockAudioStream(stream_); // recursive: SDL calls inside are fine
        mutex.lock();
        mutex_ = &mutex;
    }
    ~StreamLock() {
        mutex_->unlock();
        if (stream_)
            SDL_UnlockAudioStream(stream_);
    }
    StreamLock(const StreamLock&) = delete;
    StreamLock& operator=(const StreamLock&) = delete;

private:
    SDL_AudioStream* stream_;
    std::mutex* mutex_ = nullptr;
};
} // namespace

Audio::Audio() {
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_F32;
    spec.channels = kChannels;
    spec.freq = kRate;
    stream_.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &Audio::Callback, this));
    if (!stream_)
        std::fprintf(stderr, "audio device unavailable: %s\n", SDL_GetError());
}

Audio::~Audio() = default; // stream_ is closed first (declared last)

void Audio::StreamDeleter::operator()(SDL_AudioStream* s) const noexcept { SDL_DestroyAudioStream(s); }

bool Audio::Load(const std::string& path, std::string* error) {
    // Run ffmpeg directly (no shell) and read raw PCM from its stdout.
    std::string err;
    Pipe pipe;
    if (!MakePipe(pipe, &err)) {
        if (error)
            *error = err;
        return false;
    }
    const UniqueFd devNull = OpenForWrite("/dev/null");
    ChildProcess ffmpeg = Spawn({"ffmpeg", "-nostdin", "-v", "error", "-i", path, "-vn", "-f", "f32le", "-acodec",
                                 "pcm_f32le", "-ac", std::to_string(kChannels), "-ar", std::to_string(kRate), "-"},
                                -1, pipe.write.get(), devNull.get(), &err);
    if (!ffmpeg.Running()) {
        if (error)
            *error = err;
        return false;
    }
    pipe.write.reset(); // only ffmpeg writes now: we see EOF when it exits
    std::vector<float> pcm;
    std::vector<char> buffer(1 << 16);
    std::vector<char> bytes;
    ssize_t n;
    while ((n = read(pipe.read.get(), buffer.data(), buffer.size())) > 0 || (n < 0 && errno == EINTR)) {
        if (n > 0)
            bytes.insert(bytes.end(), buffer.begin(), buffer.begin() + n);
    }
    const int status = ffmpeg.Wait();
    if (!ExitedWith(status, 0) || bytes.empty()) {
        if (error)
            *error = ExitedWith(status, 127) ? "ffmpeg is not installed" : "ffmpeg could not decode the file";
        return false;
    }
    pcm.resize(bytes.size() / sizeof(float));
    std::copy(bytes.data(), bytes.data() + pcm.size() * sizeof(float),
              reinterpret_cast<char*>(pcm.data()));

    Pause();
    const StreamLock lock(stream_.get(), mutex_);
    samples_ = std::move(pcm);
    path_ = path;
    cursor_ = 0;
    if (stream_)
        SDL_ClearAudioStream(stream_.get());
    return true;
}

void Audio::Unload() {
    Pause();
    const StreamLock lock(stream_.get(), mutex_);
    samples_.clear();
    path_.clear();
    cursor_ = 0;
}

double Audio::Duration() const {
    return static_cast<double>(samples_.size()) / kChannels / kRate;
}

void Audio::Callback(void* user, SDL_AudioStream* stream, int additional, int /*total*/) {
    auto* self = static_cast<Audio*>(user);
    std::lock_guard<std::mutex> lock(self->mutex_);
    if (additional <= 0)
        return;
    const std::size_t frames = static_cast<std::size_t>(additional) / (sizeof(float) * kChannels);
    const std::size_t total = self->samples_.size() / kChannels;
    std::vector<float> out(frames * kChannels, 0.0f);
    if (self->playing_ && self->cursor_ < total) {
        const std::size_t n = std::min(frames, total - self->cursor_);
        std::copy_n(self->samples_.data() + self->cursor_ * kChannels, n * kChannels, out.data());
        self->cursor_ += n;
    }
    SDL_PutAudioStreamData(stream, out.data(), static_cast<int>(out.size() * sizeof(float)));
}

void Audio::Play() {
    if (!stream_)
        return;
    {
        const StreamLock lock(stream_.get(), mutex_);
        playing_ = true;
    }
    SDL_ResumeAudioStreamDevice(stream_.get());
}

void Audio::Pause() {
    {
        const StreamLock lock(stream_.get(), mutex_);
        playing_ = false;
    }
    if (stream_) {
        SDL_PauseAudioStreamDevice(stream_.get());
        SDL_ClearAudioStream(stream_.get());
    }
}

void Audio::Seek(double seconds) {
    const StreamLock lock(stream_.get(), mutex_);
    const std::size_t total = samples_.size() / kChannels;
    const double clamped = std::max(0.0, seconds);
    cursor_ = std::min(total, static_cast<std::size_t>(clamped * kRate));
    if (stream_)
        SDL_ClearAudioStream(stream_.get());
}

bool Audio::AtEnd() const {
    const StreamLock lock(stream_.get(), mutex_);
    return cursor_ >= samples_.size() / kChannels;
}

double Audio::Position() const {
    const StreamLock lock(stream_.get(), mutex_);
    // Subtract what is still queued in SDL so the clock matches the speakers.
    std::size_t queued = 0;
    if (stream_ && playing_) {
        const int bytes = SDL_GetAudioStreamQueued(stream_.get());
        if (bytes > 0)
            queued = static_cast<std::size_t>(bytes) / (sizeof(float) * kChannels);
    }
    const std::size_t pos = cursor_ > queued ? cursor_ - queued : 0;
    return static_cast<double>(pos) / kRate;
}

} // namespace mds
