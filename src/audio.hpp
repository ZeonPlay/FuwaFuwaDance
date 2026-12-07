// Music playback.  Any format ffmpeg understands is decoded to 48 kHz
// stereo float PCM up front; SDL3 plays it and the playback position is the
// clock the animation follows.
#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct SDL_AudioStream;

namespace mds {

class Audio {
public:
    Audio();
    ~Audio();

    bool Load(const std::string& path, std::string* error);
    void Unload();
    bool Loaded() const { return !samples_.empty(); }
    const std::string& Path() const { return path_; }
    double Duration() const;

    void Play();
    void Pause();
    bool Playing() const { return playing_; }
    void Seek(double seconds);
    double Position() const; // seconds
    bool AtEnd() const;      // every sample has been handed to the device

private:
    static void Callback(void* user, SDL_AudioStream* stream, int additional, int total);

    static constexpr int kRate = 48000;
    static constexpr int kChannels = 2;
    struct StreamDeleter {
        void operator()(SDL_AudioStream* s) const noexcept;
    };

    std::vector<float> samples_; // interleaved
    std::string path_;
    mutable std::mutex mutex_;
    std::size_t cursor_ = 0; // in frames (sample pairs)
    bool playing_ = false;
    // Declared last so it is destroyed first: closing the stream stops the
    // audio callback before the data and mutex it uses go away.
    std::unique_ptr<SDL_AudioStream, StreamDeleter> stream_;
};

} // namespace mds
