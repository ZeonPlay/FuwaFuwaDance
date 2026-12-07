// Plays MikuMikuDance motions on models whose skeleton uses other bone
// names, such as models extracted from games (Umamusume's Unity rig: Hip,
// Spine, Arm_L, ...).  Like mmd_tools' bone mapper in Blender, a bone map
// pairs standard MMD bone names with the model's; unlike it, rotations are
// carried over through a virtual standard MMD skeleton, so a different
// hierarchy (legs under the hip, no 下半身) still gets the right result, and
// a per-bone rest-pose correction turns a T-pose rig into MMD's A-pose.
//
// Maps: built in (Umamusume), plus CSV files the user writes in
// ~/.local/share/fuwafuwadance/bonemap/*.csv (or $XDG_DATA_HOME/...), one
// "mmd name,model name" pair per line, '#' comments.
#pragma once

#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "model.hpp"
#include "vmd.hpp"

namespace mds {

struct BoneMap {
    std::string name;                                      // shown in the UI
    std::vector<std::pair<std::string, std::string>> pairs; // (MMD, model), UTF-8
    bool user = false; // from a CSV file: wins over the built-in maps
};

// Built-in maps followed by the user's CSV files (read once).
const std::vector<BoneMap>& BoneMaps();

// The standard MMD skeleton motions are written for.
int SourceBoneCount();
const char* SourceBoneName(int source); // UTF-8
int SourceBoneParent(int source);       // -1 for the root

struct Retarget {
    std::string mapName;
    // Per model bone.
    std::vector<int> source;          // standard bone it plays, or -1
    std::vector<int> mappedParent;    // nearest ancestor with a source, or -1
    std::vector<glm::quat> rest;      // rest-pose correction (global rotation)
    std::vector<glm::quat> autoRest;  // the automatic correction
    // Per standard bone.
    std::vector<std::string> sourceKey; // CP932 name cut at 15 bytes (VMD key)
    std::vector<int> target;            // model bone playing it, or -1
};

// Null when the model already has standard bones or no map fits it (at
// least 8 bones and 60 % of a map's model names must be present).  A
// fitting user map wins over the built-in ones; otherwise most bones win.
std::unique_ptr<Retarget> BuildRetarget(const Model& model);

// Standard-skeleton result of one pose: global rotation per standard bone
// and the animated displacement (world) of each.
struct SourcePose {
    std::vector<glm::quat> rotate;
    std::vector<glm::vec3> displace;
};
void ComputeSourcePose(const std::vector<BonePose>& local, SourcePose& out);

// Writes the local pose of every model bone with a source so that its
// global rotation is source rotation * rest correction.
void ApplyRetarget(const Retarget& r, const SourcePose& source, std::vector<glm::quat>& localRotate,
                   std::vector<glm::vec3>& localTranslate);

} // namespace mds
