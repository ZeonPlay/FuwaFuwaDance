// Runtime pose evaluation for one model: keyframes -> morphs -> bones
// (append, IK) -> physics -> after-physics bones -> skinned vertices.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include "model.hpp"
#include "retarget.hpp"
#include "vmd.hpp"

namespace mds {

class ModelPhysics;

// Where vertices are skinned.  GPU: Update() only computes the bone
// matrices and the morphed rest positions; the renderer skins in a vertex
// shader (Renderer::Upload).  Set by the App from the quality settings.
void SetGpuSkinning(bool gpu);
bool GpuSkinning();

struct MaterialState {
    glm::vec4 diffuse{1};
    glm::vec3 specular{0};
    float specularPower = 0;
    glm::vec3 ambient{0};
    glm::vec4 edgeColor{0, 0, 0, 1};
    float edgeSize = 1;
    glm::vec4 textureMul{1}, textureAdd{0};
    glm::vec4 sphereMul{1}, sphereAdd{0};
    glm::vec4 toonMul{1}, toonAdd{0};
};

struct Node {
    glm::vec3 offset{}; // rest translation relative to the parent
    glm::vec3 animTranslate{};
    glm::quat animRotate{1, 0, 0, 0}; // keyframe rotation * bone-morph rotation
    glm::quat ikRotate{1, 0, 0, 0};
    glm::vec3 appendTranslate{};
    glm::quat appendRotate{1, 0, 0, 0};
    glm::mat4 local{1};
    glm::mat4 global{1};
    std::vector<int> children;
    bool ikEnabled = true;
    // IK link scratch state
    glm::vec3 ikPrevAngle{};
    float ikPlaneAngle = 0;
    glm::quat ikSaved{1, 0, 0, 0};
};

class ModelInstance {
public:
    explicit ModelInstance(Model model);
    ~ModelInstance();
    ModelInstance(const ModelInstance&) = delete;
    ModelInstance& operator=(const ModelInstance&) = delete;

    const Model& GetModel() const { return model_; }
    const std::vector<Node>& Nodes() const { return nodes_; }

    // Motions are merged; camera keys are ignored here.
    void AddMotion(Motion motion);
    void ClearMotion();
    void SetMotion(Motion motion); // replaces the model motion (undo / redo)
    std::uint32_t LastFrame() const { return motion_.lastFrame; }
    bool HasMotion() const { return motion_.HasModelData(); }
    const Motion& GetMotion() const { return motion_; }
    // Direct key editing for the editor: change keys through EditMotion()
    // (keep each track sorted by frame), then call MotionEdited().
    Motion& EditMotion() { return motion_; }
    void MotionEdited() {
        RecomputeLastFrame();
        Bind();
    }
    std::string BoneTrackName(int bone) const { return BoneKeyName(bone); }
    std::string MorphTrackName(int morph) const { return MorphKeyName(morph); }

    // ---- editing ----------------------------------------------------------
    // Unregistered pose changes replace the keyframed value until they are
    // registered as keys or cleared (MikuMikuDance drops them on seek).
    BonePose KeyedBonePose(int bone) const;   // keyframed value at the current frame
    BonePose CurrentBonePose(int bone) const; // override if any, else keyed
    void SetBoneOverride(int bone, const BonePose& pose);
    bool HasBoneOverride(int bone) const;
    float KeyedMorphWeight(int morph) const;
    float CurrentMorphWeight(int morph) const;
    void SetMorphOverride(int morph, float weight);
    bool HasMorphOverride(int morph) const;
    bool HasOverrides() const;
    void ClearOverrides();
    void ClearBoneOverride(int bone);
    // Snapshot / restore of the unregistered pose changes (for undo).
    struct PoseEdits {
        std::vector<char> boneActive;
        std::vector<BonePose> bonePose;
        std::vector<float> morph;
    };
    PoseEdits GetPoseEdits() const {
        PoseEdits e;
        for (const auto& o : boneOverrides_) {
            e.boneActive.push_back(o.active ? 1 : 0);
            e.bonePose.push_back(o.pose);
        }
        e.morph = morphOverrides_;
        return e;
    }
    void SetPoseEdits(const PoseEdits& e) {
        if (e.boneActive.size() != boneOverrides_.size() || e.morph.size() != morphOverrides_.size())
            return;
        for (std::size_t i = 0; i < boneOverrides_.size(); ++i) {
            boneOverrides_[i].active = e.boneActive[i] != 0;
            boneOverrides_[i].pose = e.bonePose[i];
        }
        morphOverrides_ = e.morph;
    }
    void ClearMorphOverride(int morph);
    // Writes every override as a key at `frame`, then clears them.
    int RegisterOverrides(std::uint32_t frame);
    void SetBoneKey(int bone, std::uint32_t frame, const BonePose& pose);
    bool DeleteBoneKey(int bone, std::uint32_t frame);
    void SetMorphKey(int morph, std::uint32_t frame, float weight);
    bool DeleteMorphKey(int morph, std::uint32_t frame);
    std::vector<std::uint32_t> BoneKeyFrames(int bone) const;
    std::vector<std::uint32_t> MorphKeyFrames(int morph) const;
    float CurrentFrame() const { return frame_; }

    bool visible = true;

    // Evaluates the pose at `frame` (30 fps units).  dt is the wall time
    // since the previous update and drives the physics simulation.
    void Update(float frame, float dt, bool physics);
    // Re-seats every rigid body on the current animated pose (after seeks).
    void ResetPhysics(float frame);
    // Recreates the rigid bodies on the current physics engine
    // (CurrentPhysicsEngine()) and re-seats them at `frame`.
    void RebuildPhysics(float frame);

    // Skinned output, refreshed by Update() when skinned on the CPU.
    bool SkinnedOnCpu() const { return skinnedOnCpu_; }
    const std::vector<glm::vec3>& Positions() const { return positions_; }
    const std::vector<glm::vec3>& Normals() const { return normals_; }
    const std::vector<glm::vec2>& UVs() const { return uvs_; }
    const std::vector<MaterialState>& Materials() const { return materials_; }
    // GPU skinning input: per-bone skinning matrices, morphed rest positions
    // and UVs; only vertices [MorphBegin, MorphEnd) ever change, and
    // MorphVersion() changes when they do.
    const std::vector<glm::mat4>& SkinMatrices() const { return skin_; }
    const std::vector<glm::vec3>& MorphedPositions() const { return morphedPositions_; }
    const std::vector<glm::vec4>& MorphedUVs() const { return morphedUV_; }
    std::size_t MorphBegin() const { return morphBegin_; }
    std::size_t MorphEnd() const { return morphEnd_; }
    std::uint64_t MorphVersion() const { return morphVersion_; }
    // Bounds of the skinned vertices (exact on the CPU path; on the GPU path
    // the union of every bone's rest-space vertex box under its matrix).
    const glm::vec3& BoundsMin() const { return boundsMin_; }
    const glm::vec3& BoundsMax() const { return boundsMax_; }
    bool HasPhysics() const;

    // Motion retargeting for models without standard MMD bones (retarget.hpp).
    // Mapped bones take the standard names for motion keys, so keys edited
    // here are written under MMD names.
    const Retarget* GetRetarget() const { return retarget_.get(); }
    // Makes the pose shown now what the motion's keys produce at this frame
    // (the user posed the model into MMD's rest pose); drops the overrides.
    void SetRetargetRestFromPose();
    void ResetRetargetRest();

    // Used by ModelPhysics.
    std::vector<Node>& MutableNodes() { return nodes_; }
    void UpdateGlobal(int index);
    void UpdateAllGlobals();

private:
    void EvaluateKeys(float frame);
    void ApplyMorphs();
    void UpdateLocal(int index);
    void UpdateAppend(int index);
    void SolveIK(int ikBone);
    void SolvePlane(int ikBone, int iteration, IkLink& link, int axis);
    void UpdateNodes(bool afterPhysics);
    void Skin();
    void Bind();
    void RecomputeLastFrame();
    std::string BoneKeyName(int bone) const;
    std::string MorphKeyName(int morph) const;

    struct BoneOverride {
        bool active = false;
        BonePose pose;
    };
    std::vector<BoneOverride> boneOverrides_;
    std::vector<BonePose> keyedPose_;
    std::vector<float> morphOverrides_; // NaN: none
    std::vector<float> keyedMorph_;

    Model model_;
    Motion motion_;
    std::vector<Node> nodes_;
    std::vector<int> sortedBefore_, sortedAfter_, roots_;
    std::vector<int> boneMotion_;  // per bone: index into motionBones_ or -1
    std::vector<const std::vector<BoneKey>*> motionBones_;
    std::vector<const std::vector<MorphKey>*> morphMotion_; // per morph
    std::vector<glm::vec3> morphTranslate_;
    std::vector<glm::quat> morphRotate_;
    std::vector<float> morphWeights_, finalWeights_;
    std::vector<glm::vec3> morphedPositions_;
    std::vector<glm::vec4> morphedUV_;
    std::vector<glm::vec3> positions_, normals_;
    std::vector<glm::vec2> uvs_;
    std::vector<MaterialState> materials_;
    std::vector<glm::mat4> skin_;
    bool skinnedOnCpu_ = true;
    std::size_t morphBegin_ = 0, morphEnd_ = 0; // vertices touched by vertex / UV morphs
    std::uint64_t morphVersion_ = 0;
    std::vector<float> uploadedMorphWeights_; // vertex / UV morph weights at the last change
    // Rest-space box (min, max) of the vertices each bone moves, widened by
    // the vertex morphs' reach; empty boxes have min > max.
    std::vector<std::pair<glm::vec3, glm::vec3>> boneBoxes_;
    glm::vec3 boundsMin_{0}, boundsMax_{0};
    std::unique_ptr<ModelPhysics> physics_;
    float frame_ = 0;
    void RetargetKeys(float frame, bool keyedOnly);
    std::unique_ptr<Retarget> retarget_;
    std::vector<const std::vector<BoneKey>*> sourceTracks_; // per standard bone
    std::vector<BonePose> sourceLocal_;
    SourcePose sourcePose_;
    std::vector<glm::quat> retargetRotate_;
    std::vector<glm::vec3> retargetTranslate_;
};

} // namespace mds
