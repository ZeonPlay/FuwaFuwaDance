// DirectX .x mesh loader (text and binary, 32/64-bit floats), producing
// what D3DXLoadMeshFromX gives MikuMikuDance: every Mesh of the frame
// hierarchy merged with its frame transforms applied, one subset per
// material, vertices split where a corner's normal differs.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

namespace mds {

struct XMaterial {
    glm::vec4 diffuse{1};  // faceColor
    float power = 0;
    glm::vec3 specular{0};
    glm::vec3 emissive{0};
    std::string texture; // TextureFilename as written (CP932 bytes), may be "a.bmp*b.sph"
};

struct XMesh {
    std::vector<glm::vec3> positions, normals;
    std::vector<glm::vec2> uvs;
    std::vector<std::uint32_t> indices;          // triangles, grouped by material
    std::vector<XMaterial> materials;
    std::vector<std::uint32_t> materialIndexCount; // per material
    bool fileHadNormals = false, fileHadUVs = false;
    glm::vec3 boundsMin{0}, boundsMax{0};
};

// Throws std::runtime_error on a missing, compressed or malformed file.
XMesh LoadXFile(const std::string& path);

} // namespace mds
