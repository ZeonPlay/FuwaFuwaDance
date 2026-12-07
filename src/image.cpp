#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb/stb_image.h"

#include "fs.hpp"
#include "image.hpp"
#include "raii.hpp"

#include <cstring>
#include <memory>

namespace mds {

bool LoadImage(const std::string& path, Image& out) {
    if (path.empty())
        return false;
    std::vector<char> data;
    try {
        data = ReadFile(path);
    } catch (...) {
        return false;
    }
    int w = 0, h = 0, comp = 0;
    const std::unique_ptr<stbi_uc, FreeWith<stbi_image_free>> pixels(stbi_load_from_memory(
        reinterpret_cast<const stbi_uc*>(data.data()), static_cast<int>(data.size()), &w, &h, &comp, 4));
    if (!pixels)
        return false;
    out.width = w;
    out.height = h;
    out.rgba.assign(pixels.get(), pixels.get() + static_cast<std::size_t>(w) * h * 4); // may throw: still freed
    out.hasAlpha = false;
    if (comp == 4 || comp == 2) {
        for (std::size_t i = 3; i < out.rgba.size(); i += 4) {
            if (out.rgba[i] != 255) {
                out.hasAlpha = true;
                break;
            }
        }
    }
    // 32-bit BMPs often carry an all-zero alpha channel: treat as opaque.
    if (out.hasAlpha && LowerExtension(path) == ".bmp") {
        bool allZero = true;
        for (std::size_t i = 3; i < out.rgba.size(); i += 4) {
            if (out.rgba[i] != 0) {
                allZero = false;
                break;
            }
        }
        if (allZero) {
            for (std::size_t i = 3; i < out.rgba.size(); i += 4)
                out.rgba[i] = 255;
            out.hasAlpha = false;
        }
    }
    return true;
}

} // namespace mds
