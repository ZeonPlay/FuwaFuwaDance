#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace mds {

struct Image {
    int width = 0, height = 0;
    std::vector<std::uint8_t> rgba; // 4 bytes per pixel, top row first
    bool hasAlpha = false;
};

// BMP / PNG / JPG / TGA / GIF (sph and spa are BMPs).  Returns false if
// the file is missing or unsupported.
bool LoadImage(const std::string& path, Image& out);

} // namespace mds
