// File helpers: whole-file reads, a bounds-checked binary reader, and
// Windows-style path resolution (backslashes, case-insensitive lookup) for
// texture paths written on Windows.
#pragma once

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace mds {

std::vector<char> ReadFile(const std::string& path);
std::string DirectoryOf(const std::string& path);
std::string FileNameOf(const std::string& path);
std::string LowerExtension(const std::string& path); // ".pmx"
// Resolves `relative` (may use '\\' and the wrong letter case) against
// `base`.  Returns "" if nothing matches.
std::string ResolvePath(const std::string& base, const std::string& relative);

class BinaryReader {
public:
    BinaryReader(const char* data, std::size_t size) : data_(data), size_(size) {}

    std::size_t Offset() const { return pos_; }
    std::size_t Remaining() const { return size_ - pos_; }
    bool AtEnd() const { return pos_ >= size_; }

    void Read(void* out, std::size_t n) {
        Need(n);
        std::memcpy(out, data_ + pos_, n);
        pos_ += n;
    }
    const char* Take(std::size_t n) {
        Need(n);
        const char* p = data_ + pos_;
        pos_ += n;
        return p;
    }
    void Skip(std::size_t n) { Take(n); }

    template <typename T> T Get() {
        T v;
        Read(&v, sizeof(T));
        return v;
    }
    std::uint8_t U8() { return Get<std::uint8_t>(); }
    std::uint16_t U16() { return Get<std::uint16_t>(); }
    std::uint32_t U32() { return Get<std::uint32_t>(); }
    std::int32_t I32() { return Get<std::int32_t>(); }
    float F32() { return Get<float>(); }
    glm::vec2 Vec2() { float v[2]; Read(v, sizeof v); return {v[0], v[1]}; }
    glm::vec3 Vec3() { float v[3]; Read(v, sizeof v); return {v[0], v[1], v[2]}; }
    glm::vec4 Vec4() { float v[4]; Read(v, sizeof v); return {v[0], v[1], v[2], v[3]}; }

private:
    void Need(std::size_t n) const {
        if (n > size_ - pos_)
            throw std::runtime_error("file is truncated or corrupt");
    }
    const char* data_;
    std::size_t size_;
    std::size_t pos_ = 0;
};

} // namespace mds
