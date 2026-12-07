// VMD motion data (bone, morph, camera, IK on/off) and keyframe sampling.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace mds {

// One MMD interpolation curve: cubic bezier through (0,0), (x1,y1),
// (x2,y2), (1,1) with control bytes 0..127.
struct Bezier {
    std::uint8_t x1 = 20, y1 = 20, x2 = 107, y2 = 107;
    bool IsLinear() const { return x1 == y1 && x2 == y2; }
    float Evaluate(float t) const;
};

struct BoneKey {
    std::uint32_t frame = 0;
    glm::vec3 translate{};
    glm::quat rotate{1, 0, 0, 0};
    Bezier tx, ty, tz, rot;
};

struct MorphKey {
    std::uint32_t frame = 0;
    float weight = 0;
};

struct CameraKey {
    std::uint32_t frame = 0;
    float distance = -45;
    glm::vec3 target{0, 10, 0};
    glm::vec3 rotation{}; // pitch, yaw, roll (radians)
    float fov = 30;       // degrees
    bool orthographic = false;
    Bezier x, y, z, rot, dist, view;
};

struct IkKey {
    std::uint32_t frame = 0;
    std::map<std::string, bool> enabled; // CP932 bone name -> on/off
};

struct Motion {
    std::string path;
    // Keyed by CP932 name bytes; every list is sorted by frame.
    std::map<std::string, std::vector<BoneKey>> bones;
    std::map<std::string, std::vector<MorphKey>> morphs;
    std::vector<CameraKey> camera;
    std::vector<IkKey> ik;
    std::uint32_t lastFrame = 0;

    bool HasModelData() const { return !bones.empty() || !morphs.empty(); }
    void Merge(Motion&& other);
};

Motion LoadVMD(const std::string& path);
// Writes bone, morph and camera keys in the VMD 0002 format.  modelName is
// CP932 (at most 20 bytes are stored).  Throws std::runtime_error.
void SaveVMD(const Motion& motion, const std::string& path, const std::string& modelName);

struct BonePose {
    glm::vec3 translate{};
    glm::quat rotate{1, 0, 0, 0};
};

BonePose SampleBone(const std::vector<BoneKey>& keys, float frame);
float SampleMorph(const std::vector<MorphKey>& keys, float frame);
CameraKey SampleCamera(const std::vector<CameraKey>& keys, float frame);
// Returns true if IK `name` is enabled at `frame` (default on).
bool SampleIk(const std::vector<IkKey>& keys, const std::string& name, float frame);

} // namespace mds
