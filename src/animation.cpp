#include "animation.hpp"

#include "perf.hpp"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <thread>

#include <glm/gtc/matrix_transform.hpp>

#include "physics.hpp"

namespace mds {
namespace {

constexpr float kPi = 3.14159265358979f;

float NormalizeAngle(float a) {
    while (a >= 2 * kPi)
        a -= 2 * kPi;
    while (a < 0)
        a += 2 * kPi;
    return a;
}

float DiffAngle(float a, float b) {
    const float d = NormalizeAngle(a) - NormalizeAngle(b);
    if (d > kPi)
        return d - 2 * kPi;
    if (d < -kPi)
        return d + 2 * kPi;
    return d;
}

// Euler angles of R = Rx(x) * Ry(y) * Rz(z), choosing the solution closest
// to `before` so that per-iteration IK limits stay continuous.
glm::vec3 DecomposeXYZ(const glm::mat3& m, const glm::vec3& before) {
    glm::vec3 r;
    const float sy = glm::clamp(m[2][0], -1.0f, 1.0f);
    r.y = std::asin(sy);
    if (1.0f - std::fabs(sy) < 1e-6f) {
        r.x = before.x;
        r.z = std::atan2(m[0][1], m[1][1]) - (sy > 0 ? r.x : -r.x);
    } else {
        r.x = std::atan2(-m[2][1], m[2][2]);
        r.z = std::atan2(-m[1][0], m[0][0]);
    }
    const glm::vec3 alt(r.x + kPi, kPi - r.y, r.z + kPi);
    auto err = [&before](const glm::vec3& v) {
        return std::fabs(DiffAngle(v.x, before.x)) + std::fabs(DiffAngle(v.y, before.y)) +
               std::fabs(DiffAngle(v.z, before.z));
    };
    glm::vec3 best = r;
    float bestErr = err(r);
    for (float sx : {-1.0f, 1.0f}) {
        for (float sy2 : {-1.0f, 1.0f}) {
            for (float sz : {-1.0f, 1.0f}) {
                const glm::vec3 c(r.x + sx * kPi, sy2 * kPi - r.y, r.z + sz * kPi);
                const float e = err(c);
                if (e < bestErr) {
                    bestErr = e;
                    best = c;
                }
            }
        }
    }
    (void)alt;
    return best;
}

glm::quat EulerXYZ(const glm::vec3& a) {
    return glm::angleAxis(a.x, glm::vec3(1, 0, 0)) * glm::angleAxis(a.y, glm::vec3(0, 1, 0)) *
           glm::angleAxis(a.z, glm::vec3(0, 0, 1));
}

template <typename F> void ParallelFor(std::size_t count, F&& fn) {
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const std::size_t workers = std::min<std::size_t>(hw, count / 4096 + 1);
    if (workers <= 1) {
        fn(0, count);
        return;
    }
    std::vector<std::thread> threads;
    const std::size_t chunk = (count + workers - 1) / workers;
    for (std::size_t w = 1; w < workers; ++w) {
        const std::size_t begin = w * chunk;
        const std::size_t end = std::min(count, begin + chunk);
        if (begin < end)
            threads.emplace_back([&fn, begin, end] { fn(begin, end); });
    }
    fn(0, std::min(count, chunk));
    for (auto& t : threads)
        t.join();
}

std::atomic<bool> g_gpuSkinning{false};

} // namespace

void SetGpuSkinning(bool gpu) { g_gpuSkinning.store(gpu, std::memory_order_relaxed); }
bool GpuSkinning() { return g_gpuSkinning.load(std::memory_order_relaxed); }

ModelInstance::ModelInstance(Model model) : model_(std::move(model)) {
    const auto& bones = model_.bones;
    const int boneCount = static_cast<int>(bones.size());
    nodes_.resize(bones.size());
    for (int i = 0; i < boneCount; ++i) {
        const Bone& b = bones[static_cast<std::size_t>(i)];
        Node& n = nodes_[static_cast<std::size_t>(i)];
        if (b.parent >= 0 && b.parent != i) {
            n.offset = b.position - bones[static_cast<std::size_t>(b.parent)].position;
            nodes_[static_cast<std::size_t>(b.parent)].children.push_back(i);
        } else {
            n.offset = b.position;
            roots_.push_back(i);
        }
    }
    // Deform order: layer, then bone index; after-physics bones last.
    std::vector<int> order(bones.size());
    for (int i = 0; i < boneCount; ++i)
        order[static_cast<std::size_t>(i)] = i;
    std::stable_sort(order.begin(), order.end(), [&bones](int a, int b) {
        return bones[static_cast<std::size_t>(a)].layer < bones[static_cast<std::size_t>(b)].layer;
    });
    for (int i : order) {
        if (bones[static_cast<std::size_t>(i)].flags & kBoneAfterPhysics)
            sortedAfter_.push_back(i);
        else
            sortedBefore_.push_back(i);
    }

    boneMotion_.assign(bones.size(), -1);
    retarget_ = BuildRetarget(model_);
    if (retarget_) {
        retargetRotate_.assign(bones.size(), glm::quat(1, 0, 0, 0));
        retargetTranslate_.assign(bones.size(), glm::vec3(0));
    }
    morphMotion_.assign(model_.morphs.size(), nullptr);
    morphTranslate_.assign(bones.size(), glm::vec3(0));
    morphRotate_.assign(bones.size(), glm::quat(1, 0, 0, 0));
    morphWeights_.assign(model_.morphs.size(), 0.0f);
    boneOverrides_.assign(bones.size(), BoneOverride{});
    keyedPose_.assign(bones.size(), BonePose{});
    morphOverrides_.assign(model_.morphs.size(), std::nanf(""));
    keyedMorph_.assign(model_.morphs.size(), 0.0f);
    finalWeights_.assign(model_.morphs.size(), 0.0f);
    skin_.assign(bones.size(), glm::mat4(1));

    const std::size_t vc = model_.vertices.size();
    morphedPositions_.resize(vc);
    morphedUV_.resize(vc);
    positions_.resize(vc);
    normals_.resize(vc);
    uvs_.resize(vc);
    materials_.resize(model_.materials.size());
    for (std::size_t i = 0; i < vc; ++i) {
        morphedPositions_[i] = model_.vertices[i].position;
        morphedUV_[i] = glm::vec4(model_.vertices[i].uv, 0, 0);
    }

    // Vertices that vertex / UV morphs touch (the rest never changes), and
    // how far the vertex morphs can move each vertex.
    std::vector<float> reach(vc, 0.0f);
    morphBegin_ = vc;
    morphEnd_ = 0;
    for (const Morph& mo : model_.morphs) {
        const auto touch = [&](int v) {
            if (v < 0 || static_cast<std::size_t>(v) >= vc)
                return false;
            morphBegin_ = std::min(morphBegin_, static_cast<std::size_t>(v));
            morphEnd_ = std::max(morphEnd_, static_cast<std::size_t>(v) + 1);
            return true;
        };
        if (mo.type == MorphType::Vertex) {
            for (const auto& o : mo.vertices)
                if (touch(o.vertex))
                    reach[static_cast<std::size_t>(o.vertex)] += glm::length(o.offset);
        } else if (mo.type == MorphType::UV) {
            for (const auto& o : mo.uvs)
                touch(o.vertex);
        }
    }
    if (morphBegin_ >= morphEnd_)
        morphBegin_ = morphEnd_ = 0;
    uploadedMorphWeights_.assign(model_.morphs.size(), 0.0f);

    boneBoxes_.assign(bones.size(), {glm::vec3(1e30f), glm::vec3(-1e30f)});
    for (std::size_t i = 0; i < vc; ++i) {
        const Vertex& v = model_.vertices[i];
        const glm::vec3 r(reach[i]);
        const int n = v.skin == SkinType::BDEF1 ? 1 : v.skin == SkinType::BDEF2 || v.skin == SkinType::SDEF ? 2 : 4;
        for (int k = 0; k < n; ++k) {
            if (v.bone[k] < 0 || static_cast<std::size_t>(v.bone[k]) >= bones.size() ||
                (k > 0 && v.weight[k] == 0.0f))
                continue;
            auto& box = boneBoxes_[static_cast<std::size_t>(v.bone[k])];
            box.first = glm::min(box.first, v.position - r);
            box.second = glm::max(box.second, v.position + r);
        }
    }

    if (!model_.rigidBodies.empty())
        physics_ = CreateModelPhysics(*this, CurrentPhysicsEngine());

    Update(0.0f, 0.0f, false);
    ResetPhysics(0.0f);
}

ModelInstance::~ModelInstance() = default;

bool ModelInstance::HasPhysics() const { return physics_ != nullptr; }

void ModelInstance::AddMotion(Motion motion) {
    motion_.Merge(std::move(motion));
    Bind();
}

std::string ModelInstance::BoneKeyName(int bone) const {
    if (retarget_) {
        const int k = retarget_->source[static_cast<std::size_t>(bone)];
        if (k >= 0)
            return retarget_->sourceKey[static_cast<std::size_t>(k)];
    }
    return model_.bones[static_cast<std::size_t>(bone)].sjisName.substr(0, 15);
}

std::string ModelInstance::MorphKeyName(int morph) const {
    return model_.morphs[static_cast<std::size_t>(morph)].sjisName.substr(0, 15);
}

void ModelInstance::Bind() {
    // Bind keyframe tracks by CP932 name (VMD names are cut at 15 bytes).
    motionBones_.clear();
    for (std::size_t i = 0; i < model_.bones.size(); ++i) {
        auto it = motion_.bones.find(BoneKeyName(static_cast<int>(i)));
        if (it == motion_.bones.end() || it->second.empty()) {
            boneMotion_[i] = -1;
        } else {
            boneMotion_[i] = static_cast<int>(motionBones_.size());
            motionBones_.push_back(&it->second);
        }
    }
    if (retarget_) {
        sourceTracks_.assign(retarget_->sourceKey.size(), nullptr);
        for (std::size_t k = 0; k < retarget_->sourceKey.size(); ++k) {
            auto it = motion_.bones.find(retarget_->sourceKey[k]);
            if (it != motion_.bones.end() && !it->second.empty())
                sourceTracks_[k] = &it->second;
        }
    }
    for (std::size_t i = 0; i < model_.morphs.size(); ++i) {
        auto it = motion_.morphs.find(MorphKeyName(static_cast<int>(i)));
        morphMotion_[i] =
            it == motion_.morphs.end() || it->second.empty() ? nullptr : &it->second;
    }
}

void ModelInstance::RecomputeLastFrame() {
    std::uint32_t last = 0;
    for (const auto& [name, keys] : motion_.bones) {
        if (!keys.empty())
            last = std::max(last, keys.back().frame);
    }
    for (const auto& [name, keys] : motion_.morphs) {
        if (!keys.empty())
            last = std::max(last, keys.back().frame);
    }
    motion_.lastFrame = last;
}

BonePose ModelInstance::KeyedBonePose(int bone) const {
    return keyedPose_[static_cast<std::size_t>(bone)];
}

BonePose ModelInstance::CurrentBonePose(int bone) const {
    const auto& o = boneOverrides_[static_cast<std::size_t>(bone)];
    return o.active ? o.pose : keyedPose_[static_cast<std::size_t>(bone)];
}

void ModelInstance::SetBoneOverride(int bone, const BonePose& pose) {
    auto& o = boneOverrides_[static_cast<std::size_t>(bone)];
    o.active = true;
    o.pose = pose;
}

bool ModelInstance::HasBoneOverride(int bone) const {
    return boneOverrides_[static_cast<std::size_t>(bone)].active;
}

float ModelInstance::KeyedMorphWeight(int morph) const {
    return keyedMorph_[static_cast<std::size_t>(morph)];
}

float ModelInstance::CurrentMorphWeight(int morph) const {
    const float o = morphOverrides_[static_cast<std::size_t>(morph)];
    return std::isnan(o) ? keyedMorph_[static_cast<std::size_t>(morph)] : o;
}

void ModelInstance::SetMorphOverride(int morph, float weight) {
    morphOverrides_[static_cast<std::size_t>(morph)] = weight;
}

bool ModelInstance::HasMorphOverride(int morph) const {
    return !std::isnan(morphOverrides_[static_cast<std::size_t>(morph)]);
}

bool ModelInstance::HasOverrides() const {
    for (const auto& o : boneOverrides_) {
        if (o.active)
            return true;
    }
    for (float w : morphOverrides_) {
        if (!std::isnan(w))
            return true;
    }
    return false;
}

void ModelInstance::ClearOverrides() {
    for (auto& o : boneOverrides_)
        o.active = false;
    std::fill(morphOverrides_.begin(), morphOverrides_.end(), std::nanf(""));
}

void ModelInstance::ClearBoneOverride(int bone) {
    boneOverrides_[static_cast<std::size_t>(bone)].active = false;
}

void ModelInstance::ClearMorphOverride(int morph) {
    morphOverrides_[static_cast<std::size_t>(morph)] = std::nanf("");
}

int ModelInstance::RegisterOverrides(std::uint32_t frame) {
    int count = 0;
    for (std::size_t i = 0; i < boneOverrides_.size(); ++i) {
        if (boneOverrides_[i].active) {
            SetBoneKey(static_cast<int>(i), frame, boneOverrides_[i].pose);
            ++count;
        }
    }
    for (std::size_t i = 0; i < morphOverrides_.size(); ++i) {
        if (!std::isnan(morphOverrides_[i])) {
            SetMorphKey(static_cast<int>(i), frame, morphOverrides_[i]);
            ++count;
        }
    }
    ClearOverrides();
    return count;
}

void ModelInstance::SetBoneKey(int bone, std::uint32_t frame, const BonePose& pose) {
    auto& keys = motion_.bones[BoneKeyName(bone)];
    auto it = std::lower_bound(keys.begin(), keys.end(), frame,
                               [](const BoneKey& k, std::uint32_t f) { return k.frame < f; });
    if (it != keys.end() && it->frame == frame) {
        it->translate = pose.translate;
        it->rotate = pose.rotate;
    } else {
        BoneKey k;
        k.frame = frame;
        k.translate = pose.translate;
        k.rotate = pose.rotate;
        keys.insert(it, k);
    }
    RecomputeLastFrame();
    Bind();
}

bool ModelInstance::DeleteBoneKey(int bone, std::uint32_t frame) {
    auto found = motion_.bones.find(BoneKeyName(bone));
    if (found == motion_.bones.end())
        return false;
    auto& keys = found->second;
    auto it = std::find_if(keys.begin(), keys.end(),
                           [frame](const BoneKey& k) { return k.frame == frame; });
    if (it == keys.end())
        return false;
    keys.erase(it);
    if (keys.empty())
        motion_.bones.erase(found);
    RecomputeLastFrame();
    Bind();
    return true;
}

void ModelInstance::SetMorphKey(int morph, std::uint32_t frame, float weight) {
    auto& keys = motion_.morphs[MorphKeyName(morph)];
    auto it = std::lower_bound(keys.begin(), keys.end(), frame,
                               [](const MorphKey& k, std::uint32_t f) { return k.frame < f; });
    if (it != keys.end() && it->frame == frame)
        it->weight = weight;
    else
        keys.insert(it, MorphKey{frame, weight});
    RecomputeLastFrame();
    Bind();
}

bool ModelInstance::DeleteMorphKey(int morph, std::uint32_t frame) {
    auto found = motion_.morphs.find(MorphKeyName(morph));
    if (found == motion_.morphs.end())
        return false;
    auto& keys = found->second;
    auto it = std::find_if(keys.begin(), keys.end(),
                           [frame](const MorphKey& k) { return k.frame == frame; });
    if (it == keys.end())
        return false;
    keys.erase(it);
    if (keys.empty())
        motion_.morphs.erase(found);
    RecomputeLastFrame();
    Bind();
    return true;
}

std::vector<std::uint32_t> ModelInstance::BoneKeyFrames(int bone) const {
    std::vector<std::uint32_t> out;
    auto it = motion_.bones.find(BoneKeyName(bone));
    if (it != motion_.bones.end()) {
        for (const auto& k : it->second)
            out.push_back(k.frame);
    }
    return out;
}

std::vector<std::uint32_t> ModelInstance::MorphKeyFrames(int morph) const {
    std::vector<std::uint32_t> out;
    auto it = motion_.morphs.find(MorphKeyName(morph));
    if (it != motion_.morphs.end()) {
        for (const auto& k : it->second)
            out.push_back(k.frame);
    }
    return out;
}

void ModelInstance::SetMotion(Motion motion) {
    motion_ = std::move(motion);
    RecomputeLastFrame();
    Bind();
}

void ModelInstance::ClearMotion() {
    motion_ = Motion{};
    ClearOverrides();
    motionBones_.clear();
    std::fill(boneMotion_.begin(), boneMotion_.end(), -1);
    std::fill(morphMotion_.begin(), morphMotion_.end(), nullptr);
}

void ModelInstance::EvaluateKeys(float frame) {
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        Node& n = nodes_[i];
        const int track = boneMotion_[i];
        BonePose p;
        if (track >= 0)
            p = SampleBone(*motionBones_[static_cast<std::size_t>(track)], frame);
        keyedPose_[i] = p;
        if (boneOverrides_[i].active)
            p = boneOverrides_[i].pose;
        n.animTranslate = p.translate;
        n.animRotate = p.rotate;
        const Bone& b = model_.bones[i];
        n.ikEnabled = true;
        if ((b.flags & kBoneIK) && !motion_.ik.empty())
            n.ikEnabled = SampleIk(motion_.ik, b.sjisName.substr(0, 20), frame);
    }
    if (retarget_)
        RetargetKeys(frame, false);
    for (std::size_t i = 0; i < morphWeights_.size(); ++i) {
        keyedMorph_[i] = morphMotion_[i] ? SampleMorph(*morphMotion_[i], frame) : 0.0f;
        morphWeights_[i] = std::isnan(morphOverrides_[i]) ? keyedMorph_[i] : morphOverrides_[i];
    }
}

// Mapped bones hold standard-skeleton (MMD-local) poses in keyedPose_ and
// the overrides; turn them, plus the keys of standard bones the model lacks
// (グルーブ, 腰, 下半身 ...), into the model's own local poses.
void ModelInstance::RetargetKeys(float frame, bool keyedOnly) {
    const Retarget& r = *retarget_;
    sourceLocal_.assign(r.target.size(), BonePose{});
    for (std::size_t k = 0; k < r.target.size(); ++k) {
        const int t = r.target[k];
        if (t >= 0) {
            const auto tu = static_cast<std::size_t>(t);
            sourceLocal_[k] = !keyedOnly && boneOverrides_[tu].active ? boneOverrides_[tu].pose : keyedPose_[tu];
        } else if (k < sourceTracks_.size() && sourceTracks_[k]) {
            sourceLocal_[k] = SampleBone(*sourceTracks_[k], frame);
        }
    }
    ComputeSourcePose(sourceLocal_, sourcePose_);
    if (keyedOnly)
        return;
    ApplyRetarget(r, sourcePose_, retargetRotate_, retargetTranslate_);
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        if (r.source[i] < 0)
            continue;
        nodes_[i].animRotate = retargetRotate_[i];
        nodes_[i].animTranslate = retargetTranslate_[i];
    }
}

void ModelInstance::SetRetargetRestFromPose() {
    if (!retarget_)
        return;
    RetargetKeys(frame_, true); // what the keys alone give here
    Retarget& r = *retarget_;
    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        const int k = r.source[i];
        if (k < 0)
            continue;
        const glm::quat shown = glm::normalize(glm::quat_cast(glm::mat3(nodes_[i].global)));
        r.rest[i] = glm::normalize(glm::inverse(sourcePose_.rotate[static_cast<std::size_t>(k)]) * shown);
        boneOverrides_[i].active = false;
    }
}

void ModelInstance::ResetRetargetRest() {
    if (retarget_)
        retarget_->rest = retarget_->autoRest;
}

void ModelInstance::ApplyMorphs() {
    // Expand group morphs (nested groups up to a few levels deep).
    std::fill(finalWeights_.begin(), finalWeights_.end(), 0.0f);
    const auto& morphs = model_.morphs;
    auto add = [&](auto&& self, int index, float weight, int depth) -> void {
        if (index < 0 || index >= static_cast<int>(morphs.size()) || depth > 8)
            return;
        const Morph& mo = morphs[static_cast<std::size_t>(index)];
        if (mo.type == MorphType::Group) {
            for (const auto& g : mo.groups)
                self(self, g.morph, weight * g.weight, depth + 1);
        } else {
            finalWeights_[static_cast<std::size_t>(index)] += weight;
        }
    };
    for (std::size_t i = 0; i < morphs.size(); ++i) {
        if (morphWeights_[i] != 0.0f)
            add(add, static_cast<int>(i), morphWeights_[i], 0);
    }

    const auto& verts = model_.vertices;
    for (std::size_t i = morphBegin_; i < morphEnd_; ++i) { // the rest is never morphed
        morphedPositions_[i] = verts[i].position;
        morphedUV_[i] = glm::vec4(verts[i].uv, 0, 0);
    }
    {
        bool changed = false;
        for (std::size_t i = 0; i < morphs.size(); ++i) {
            if ((morphs[i].type == MorphType::Vertex || morphs[i].type == MorphType::UV) &&
                uploadedMorphWeights_[i] != finalWeights_[i]) {
                uploadedMorphWeights_[i] = finalWeights_[i];
                changed = true;
            }
        }
        if (changed)
            ++morphVersion_;
    }
    std::fill(morphTranslate_.begin(), morphTranslate_.end(), glm::vec3(0));
    std::fill(morphRotate_.begin(), morphRotate_.end(), glm::quat(1, 0, 0, 0));
    for (std::size_t i = 0; i < model_.materials.size(); ++i) {
        const Material& src = model_.materials[i];
        MaterialState& s = materials_[i];
        s = MaterialState{};
        s.diffuse = src.diffuse;
        s.specular = src.specular;
        s.specularPower = src.specularPower;
        s.ambient = src.ambient;
        s.edgeColor = src.edgeColor;
        s.edgeSize = src.edgeSize;
    }

    for (std::size_t i = 0; i < morphs.size(); ++i) {
        const float w = finalWeights_[i];
        if (w == 0.0f)
            continue;
        const Morph& mo = morphs[i];
        switch (mo.type) {
        case MorphType::Vertex:
            for (const auto& o : mo.vertices) {
                if (o.vertex >= 0 && static_cast<std::size_t>(o.vertex) < verts.size())
                    morphedPositions_[static_cast<std::size_t>(o.vertex)] += o.offset * w;
            }
            break;
        case MorphType::UV:
            for (const auto& o : mo.uvs) {
                if (o.vertex >= 0 && static_cast<std::size_t>(o.vertex) < verts.size())
                    morphedUV_[static_cast<std::size_t>(o.vertex)] += o.offset * w;
            }
            break;
        case MorphType::Bone:
            for (const auto& o : mo.bones) {
                if (o.bone < 0 || static_cast<std::size_t>(o.bone) >= nodes_.size())
                    continue;
                const auto b = static_cast<std::size_t>(o.bone);
                morphTranslate_[b] += o.translate * w;
                morphRotate_[b] =
                    glm::slerp(glm::quat(1, 0, 0, 0), o.rotate, w) * morphRotate_[b];
            }
            break;
        case MorphType::Material:
            for (const auto& o : mo.materials) {
                for (std::size_t k = 0; k < materials_.size(); ++k) {
                    if (o.material >= 0 && static_cast<std::size_t>(o.material) != k)
                        continue;
                    MaterialState& s = materials_[k];
                    if (o.op == 0) { // multiply
                        s.diffuse *= glm::mix(glm::vec4(1), o.diffuse, w);
                        s.specular *= glm::mix(glm::vec3(1), o.specular, w);
                        s.specularPower *= glm::mix(1.0f, o.specularPower, w);
                        s.ambient *= glm::mix(glm::vec3(1), o.ambient, w);
                        s.edgeColor *= glm::mix(glm::vec4(1), o.edgeColor, w);
                        s.edgeSize *= glm::mix(1.0f, o.edgeSize, w);
                        s.textureMul *= glm::mix(glm::vec4(1), o.texture, w);
                        s.sphereMul *= glm::mix(glm::vec4(1), o.sphere, w);
                        s.toonMul *= glm::mix(glm::vec4(1), o.toon, w);
                    } else { // add
                        s.diffuse += o.diffuse * w;
                        s.specular += o.specular * w;
                        s.specularPower += o.specularPower * w;
                        s.ambient += o.ambient * w;
                        s.edgeColor += o.edgeColor * w;
                        s.edgeSize += o.edgeSize * w;
                        s.textureAdd += o.texture * w;
                        s.sphereAdd += o.sphere * w;
                        s.toonAdd += o.toon * w;
                    }
                }
            }
            break;
        default:
            break;
        }
    }

    for (std::size_t i = 0; i < nodes_.size(); ++i) {
        Node& n = nodes_[i];
        n.animTranslate += morphTranslate_[i];
        n.animRotate = n.animRotate * morphRotate_[i];
    }
}

void ModelInstance::UpdateLocal(int index) {
    Node& n = nodes_[static_cast<std::size_t>(index)];
    const Bone& b = model_.bones[static_cast<std::size_t>(index)];
    glm::vec3 t = n.offset + n.animTranslate;
    if (b.flags & kBoneAppendTranslate)
        t += n.appendTranslate;
    glm::quat r = n.ikRotate * n.animRotate;
    if (b.flags & kBoneAppendRotate)
        r = r * n.appendRotate;
    n.local = glm::translate(glm::mat4(1), t) * glm::mat4_cast(r);
}

void ModelInstance::UpdateGlobal(int index) {
    Node& n = nodes_[static_cast<std::size_t>(index)];
    const int parent = model_.bones[static_cast<std::size_t>(index)].parent;
    if (parent >= 0 && parent != index)
        n.global = nodes_[static_cast<std::size_t>(parent)].global * n.local;
    else
        n.global = n.local;
    for (int c : n.children)
        UpdateGlobal(c);
}

void ModelInstance::UpdateAllGlobals() {
    for (int r : roots_)
        UpdateGlobal(r);
}

void ModelInstance::UpdateAppend(int index) {
    Node& n = nodes_[static_cast<std::size_t>(index)];
    const Bone& b = model_.bones[static_cast<std::size_t>(index)];
    const int src = b.appendParent;
    if (src < 0 || src == index)
        return;
    const Node& s = nodes_[static_cast<std::size_t>(src)];
    const Bone& sb = model_.bones[static_cast<std::size_t>(src)];
    const bool srcHasAppend = sb.appendParent >= 0;
    if (b.flags & kBoneAppendRotate) {
        glm::quat q;
        if (b.flags & kBoneAppendLocal)
            q = s.animRotate;
        else if (srcHasAppend && (sb.flags & kBoneAppendRotate))
            q = s.appendRotate;
        else
            q = s.animRotate;
        q = s.ikRotate * q;
        n.appendRotate = glm::slerp(glm::quat(1, 0, 0, 0), q, b.appendWeight);
    }
    if (b.flags & kBoneAppendTranslate) {
        glm::vec3 t;
        if (b.flags & kBoneAppendLocal)
            t = s.animTranslate;
        else if (srcHasAppend && (sb.flags & kBoneAppendTranslate))
            t = s.appendTranslate;
        else
            t = s.animTranslate;
        n.appendTranslate = t * b.appendWeight;
    }
    UpdateLocal(index);
}

void ModelInstance::SolvePlane(int ikBone, int iteration, IkLink& link, int axis) {
    const Bone& ik = model_.bones[static_cast<std::size_t>(ikBone)];
    Node& node = nodes_[static_cast<std::size_t>(link.bone)];
    glm::vec3 rotateAxis(0);
    rotateAxis[axis] = 1;

    const glm::vec3 ikPos(nodes_[static_cast<std::size_t>(ikBone)].global[3]);
    const glm::vec3 targetPos(nodes_[static_cast<std::size_t>(ik.ikTarget)].global[3]);
    const glm::mat4 inv = glm::inverse(node.global);
    const glm::vec3 chainIk = glm::vec3(inv * glm::vec4(ikPos, 1));
    const glm::vec3 chainTarget = glm::vec3(inv * glm::vec4(targetPos, 1));
    if (glm::length(chainIk) < 1e-6f || glm::length(chainTarget) < 1e-6f)
        return;
    const glm::vec3 ikVec = glm::normalize(chainIk);
    const glm::vec3 targetVec = glm::normalize(chainTarget);

    float angle = std::acos(glm::clamp(glm::dot(targetVec, ikVec), -1.0f, 1.0f));
    angle = glm::clamp(angle, -ik.ikLimitAngle, ik.ikLimitAngle);
    const float dot1 = glm::dot(glm::angleAxis(angle, rotateAxis) * targetVec, ikVec);
    const float dot2 = glm::dot(glm::angleAxis(-angle, rotateAxis) * targetVec, ikVec);
    float newAngle = node.ikPlaneAngle + (dot1 > dot2 ? angle : -angle);

    const float lo = link.limitMin[axis], hi = link.limitMax[axis];
    if (iteration == 0 && (newAngle < lo || newAngle > hi)) {
        if (-newAngle > lo && -newAngle < hi) {
            newAngle = -newAngle;
        } else {
            const float half = (lo + hi) * 0.5f;
            if (std::fabs(half - newAngle) > std::fabs(half + newAngle))
                newAngle = -newAngle;
        }
    }
    newAngle = glm::clamp(newAngle, lo, hi);
    node.ikPlaneAngle = newAngle;
    node.ikRotate = glm::angleAxis(newAngle, rotateAxis) * glm::inverse(node.animRotate);
    UpdateLocal(link.bone);
    UpdateGlobal(link.bone);
}

void ModelInstance::SolveIK(int ikBone) {
    Bone& ik = model_.bones[static_cast<std::size_t>(ikBone)];
    if (ik.ikTarget < 0 || ik.ikTarget >= static_cast<int>(nodes_.size()))
        return;
    for (auto& link : ik.ikLinks) {
        if (link.bone < 0 || link.bone >= static_cast<int>(nodes_.size()))
            continue;
        Node& n = nodes_[static_cast<std::size_t>(link.bone)];
        n.ikPrevAngle = glm::vec3(0);
        n.ikPlaneAngle = 0;
        n.ikRotate = glm::quat(1, 0, 0, 0);
        UpdateLocal(link.bone);
        UpdateGlobal(link.bone);
    }
    if (!nodes_[static_cast<std::size_t>(ikBone)].ikEnabled)
        return;

    Node& target = nodes_[static_cast<std::size_t>(ik.ikTarget)];
    const Node& ikNode = nodes_[static_cast<std::size_t>(ikBone)];
    float bestDist = FLT_MAX;
    for (int iter = 0; iter < ik.ikLoop; ++iter) {
        const glm::vec3 ikPos(ikNode.global[3]);
        for (auto& link : ik.ikLinks) {
            if (link.bone < 0 || link.bone >= static_cast<int>(nodes_.size()) ||
                link.bone == ik.ikTarget)
                continue;
            if (link.hasLimit) {
                const glm::vec3& mn = link.limitMin;
                const glm::vec3& mx = link.limitMax;
                const bool x = mn.x != 0 || mx.x != 0;
                const bool y = mn.y != 0 || mx.y != 0;
                const bool z = mn.z != 0 || mx.z != 0;
                if (x && !y && !z) {
                    SolvePlane(ikBone, iter, link, 0);
                    continue;
                }
                if (y && !x && !z) {
                    SolvePlane(ikBone, iter, link, 1);
                    continue;
                }
                if (z && !x && !y) {
                    SolvePlane(ikBone, iter, link, 2);
                    continue;
                }
            }
            Node& node = nodes_[static_cast<std::size_t>(link.bone)];
            const glm::vec3 targetPos(target.global[3]);
            const glm::mat4 inv = glm::inverse(node.global);
            const glm::vec3 chainIk = glm::vec3(inv * glm::vec4(ikPos, 1));
            const glm::vec3 chainTarget = glm::vec3(inv * glm::vec4(targetPos, 1));
            if (glm::length(chainIk) < 1e-6f || glm::length(chainTarget) < 1e-6f)
                continue;
            const glm::vec3 ikVec = glm::normalize(chainIk);
            const glm::vec3 targetVec = glm::normalize(chainTarget);
            float angle = std::acos(glm::clamp(glm::dot(targetVec, ikVec), -1.0f, 1.0f));
            if (glm::degrees(angle) < 1.0e-3f)
                continue;
            angle = glm::clamp(angle, -ik.ikLimitAngle, ik.ikLimitAngle);
            glm::vec3 axis = glm::cross(targetVec, ikVec);
            if (glm::length(axis) < 1e-8f)
                continue;
            axis = glm::normalize(axis);
            glm::quat chainRot = node.ikRotate * node.animRotate * glm::angleAxis(angle, axis);
            if (link.hasLimit) {
                const glm::vec3 euler = DecomposeXYZ(glm::mat3_cast(chainRot), node.ikPrevAngle);
                glm::vec3 clamped = glm::clamp(euler, link.limitMin, link.limitMax);
                clamped = glm::clamp(clamped - node.ikPrevAngle, -ik.ikLimitAngle,
                                     ik.ikLimitAngle) +
                          node.ikPrevAngle;
                node.ikPrevAngle = clamped;
                chainRot = EulerXYZ(clamped);
            }
            node.ikRotate = chainRot * glm::inverse(node.animRotate);
            UpdateLocal(link.bone);
            UpdateGlobal(link.bone);
        }
        const float dist = glm::length(glm::vec3(target.global[3]) - glm::vec3(ikNode.global[3]));
        if (dist < bestDist) {
            bestDist = dist;
            for (auto& link : ik.ikLinks) {
                if (link.bone >= 0 && link.bone < static_cast<int>(nodes_.size()))
                    nodes_[static_cast<std::size_t>(link.bone)].ikSaved =
                        nodes_[static_cast<std::size_t>(link.bone)].ikRotate;
            }
        } else {
            for (auto& link : ik.ikLinks) {
                if (link.bone < 0 || link.bone >= static_cast<int>(nodes_.size()))
                    continue;
                Node& n = nodes_[static_cast<std::size_t>(link.bone)];
                n.ikRotate = n.ikSaved;
                UpdateLocal(link.bone);
                UpdateGlobal(link.bone);
            }
            break;
        }
    }
}

void ModelInstance::UpdateNodes(bool afterPhysics) {
    const std::vector<int>& order = afterPhysics ? sortedAfter_ : sortedBefore_;
    if (order.empty())
        return;
    for (int i : order) {
        Node& n = nodes_[static_cast<std::size_t>(i)];
        n.appendTranslate = glm::vec3(0);
        n.appendRotate = glm::quat(1, 0, 0, 0);
        UpdateLocal(i);
    }
    UpdateAllGlobals();
    for (int i : order) {
        const Bone& b = model_.bones[static_cast<std::size_t>(i)];
        if (b.appendParent >= 0 && (b.flags & (kBoneAppendRotate | kBoneAppendTranslate))) {
            UpdateAppend(i);
            UpdateGlobal(i);
        }
        if (b.flags & kBoneIK) {
            SolveIK(i);
            UpdateGlobal(i);
        }
    }
    UpdateAllGlobals();
}

void ModelInstance::Skin() {
    const auto& bones = model_.bones;
    for (std::size_t i = 0; i < nodes_.size(); ++i)
        skin_[i] = nodes_[i].global * glm::translate(glm::mat4(1), -bones[i].position);

    skinnedOnCpu_ = !GpuSkinning();
    if (!skinnedOnCpu_) {
        // bounds: each bone's vertex box under its matrix
        glm::vec3 lo(1e30f), hi(-1e30f);
        for (std::size_t b = 0; b < boneBoxes_.size(); ++b) {
            const auto& [bmin, bmax] = boneBoxes_[b];
            if (bmin.x > bmax.x)
                continue;
            const glm::mat4& m = skin_[b];
            for (int c = 0; c < 8; ++c) {
                const glm::vec3 p(m * glm::vec4(c & 1 ? bmax.x : bmin.x, c & 2 ? bmax.y : bmin.y,
                                                c & 4 ? bmax.z : bmin.z, 1.0f));
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
        }
        boundsMin_ = lo;
        boundsMax_ = hi;
        return;
    }

    const auto& verts = model_.vertices;
    ParallelFor(verts.size(), [this, &verts](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            const Vertex& v = verts[i];
            const glm::vec4 p(morphedPositions_[i], 1);
            glm::vec3 pos(0), nrm(0);
            switch (v.skin) {
            case SkinType::BDEF1: {
                const glm::mat4& m = skin_[static_cast<std::size_t>(v.bone[0])];
                pos = glm::vec3(m * p);
                nrm = glm::mat3(m) * v.normal;
                break;
            }
            case SkinType::BDEF2: {
                const glm::mat4& m0 = skin_[static_cast<std::size_t>(v.bone[0])];
                const glm::mat4& m1 = skin_[static_cast<std::size_t>(v.bone[1])];
                const glm::mat4 m = m0 * v.weight[0] + m1 * v.weight[1];
                pos = glm::vec3(m * p);
                nrm = glm::mat3(m) * v.normal;
                break;
            }
            case SkinType::SDEF: {
                const glm::mat4& m0 = skin_[static_cast<std::size_t>(v.bone[0])];
                const glm::mat4& m1 = skin_[static_cast<std::size_t>(v.bone[1])];
                const float w0 = v.weight[0], w1 = v.weight[1];
                const glm::quat q0 = glm::quat_cast(glm::mat3(m0));
                const glm::quat q1 = glm::quat_cast(glm::mat3(m1));
                const glm::mat3 rot = glm::mat3_cast(glm::slerp(q0, q1, w1));
                pos = rot * (glm::vec3(p) - v.sdefC) + glm::vec3(m0 * glm::vec4(v.sdefR0, 1)) * w0 +
                      glm::vec3(m1 * glm::vec4(v.sdefR1, 1)) * w1;
                nrm = rot * v.normal;
                break;
            }
            default: { // BDEF4 / QDEF
                glm::mat4 m(0);
                float total = 0;
                for (int k = 0; k < 4; ++k) {
                    if (v.bone[k] < 0 || v.weight[k] == 0.0f)
                        continue;
                    m += skin_[static_cast<std::size_t>(v.bone[k])] * v.weight[k];
                    total += v.weight[k];
                }
                if (total <= 0.0f)
                    m = skin_[static_cast<std::size_t>(v.bone[0])];
                else if (std::fabs(total - 1.0f) > 1e-4f)
                    m /= total;
                pos = glm::vec3(m * p);
                nrm = glm::mat3(m) * v.normal;
                break;
            }
            }
            positions_[i] = pos;
            const float len = glm::length(nrm);
            normals_[i] = len > 0 ? nrm / len : glm::vec3(0, 1, 0);
            uvs_[i] = glm::vec2(morphedUV_[i]);
        }
    });
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const glm::vec3& p : positions_) {
        lo = glm::min(lo, p);
        hi = glm::max(hi, p);
    }
    boundsMin_ = lo;
    boundsMax_ = hi;
}

void ModelInstance::Update(float frame, float dt, bool physics) {
    frame_ = frame;
    {
        const perf::Scope timer(perf::Section::Animation);
        EvaluateKeys(frame);
        ApplyMorphs();
        for (auto& n : nodes_)
            n.ikRotate = glm::quat(1, 0, 0, 0);
        UpdateNodes(false);
    }
    {
        const perf::Scope timer(perf::Section::Physics);
        if (physics && physics_ && dt > 0.0f)
            physics_->Step(dt);
        else if (physics_)
            physics_->SyncKinematic();
    }
    {
        const perf::Scope timer(perf::Section::Animation);
        UpdateNodes(true);
    }
    const perf::Scope timer(perf::Section::Skinning);
    Skin();
}

void ModelInstance::RebuildPhysics(float frame) {
    if (!physics_)
        return;
    physics_.reset();
    physics_ = CreateModelPhysics(*this, CurrentPhysicsEngine());
    ResetPhysics(frame);
}

void ModelInstance::ResetPhysics(float frame) {
    if (!physics_)
        return;
    EvaluateKeys(frame);
    ApplyMorphs();
    for (auto& n : nodes_)
        n.ikRotate = glm::quat(1, 0, 0, 0);
    UpdateNodes(false);
    physics_->Reset();
}

} // namespace mds
