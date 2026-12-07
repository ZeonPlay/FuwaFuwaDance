// PMD (MikuMikuDance legacy model) loader.  The data is converted into the
// same structures the PMX loader fills, following the usual PMD -> PMX
// mapping rules (knee IK limits, "*"-joined sphere textures, shared toons).
#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "fs.hpp"
#include "model.hpp"
#include "text.hpp"

namespace mds {
namespace {

constexpr std::uint16_t kNone16 = 0xFFFF;

int BoneIdx(std::uint16_t v) { return v == kNone16 ? -1 : static_cast<int>(v); }

bool IsSphereName(const std::string& name) {
    const std::string ext = LowerExtension(name);
    return ext == ".sph" || ext == ".spa";
}

int AddTexture(Model& m, const std::string& name) {
    if (name.empty())
        return -1;
    const std::string resolved = ResolvePath(m.directory, name);
    for (std::size_t i = 0; i < m.textures.size(); ++i) {
        if (m.textures[i] == resolved && !resolved.empty())
            return static_cast<int>(i);
    }
    m.textures.push_back(resolved);
    return static_cast<int>(m.textures.size() - 1);
}

} // namespace

Model LoadPMD(const std::string& path) {
    const std::vector<char> data = ReadFile(path);
    BinaryReader r(data.data(), data.size());
    if (std::memcmp(r.Take(3), "Pmd", 3) != 0)
        throw std::runtime_error("not a PMD file");
    r.F32(); // version

    Model m;
    m.path = path;
    m.directory = DirectoryOf(path);
    m.name = SjisToUtf8(r.Take(20), 20);
    r.Skip(256); // comment

    // ---- vertices ----------------------------------------------------------
    const std::uint32_t vertexCount = r.U32();
    m.vertices.resize(vertexCount);
    for (auto& v : m.vertices) {
        v.position = r.Vec3();
        v.normal = r.Vec3();
        v.uv = r.Vec2();
        const std::uint16_t b0 = r.U16();
        const std::uint16_t b1 = r.U16();
        const float w = static_cast<float>(r.U8()) / 100.0f;
        const std::uint8_t noEdge = r.U8();
        v.bone[0] = BoneIdx(b0);
        v.bone[1] = BoneIdx(b1);
        if (v.bone[0] == v.bone[1] || w >= 1.0f || v.bone[1] < 0) {
            v.skin = SkinType::BDEF1;
            v.weight[0] = 1;
            v.bone[1] = -1;
        } else {
            v.skin = SkinType::BDEF2;
            v.weight[0] = w;
            v.weight[1] = 1.0f - w;
        }
        v.edgeScale = noEdge ? 0.0f : 1.0f;
    }

    // ---- faces -------------------------------------------------------------
    const std::uint32_t indexCount = r.U32();
    m.indices.resize(indexCount);
    for (auto& i : m.indices)
        i = r.U16();

    // ---- materials ---------------------------------------------------------
    struct PendingToon { std::size_t material; int index; };
    std::vector<PendingToon> pendingToons;
    const std::uint32_t materialCount = r.U32();
    m.materials.resize(materialCount);
    for (std::uint32_t i = 0; i < materialCount; ++i) {
        Material& mat = m.materials[i];
        const glm::vec3 diffuse = r.Vec3();
        const float alpha = r.F32();
        mat.diffuse = glm::vec4(diffuse, alpha);
        mat.specularPower = r.F32();
        mat.specular = r.Vec3();
        mat.ambient = r.Vec3();
        const std::uint8_t toon = r.U8();
        const std::uint8_t edge = r.U8();
        mat.indexCount = r.U32();
        const std::string texNames = SjisToUtf8(r.Take(20), 20);
        mat.name = "material" + std::to_string(i);
        mat.flags = kMatGroundShadow | kMatSelfShadowMap | kMatSelfShadow;
        if (edge)
            mat.flags |= kMatEdge;
        if (alpha < 1.0f)
            mat.flags |= kMatDoubleSided;
        mat.edgeColor = glm::vec4(0, 0, 0, 1);
        mat.edgeSize = 1.0f;

        const std::size_t star = texNames.find('*');
        const std::string first = texNames.substr(0, star);
        const std::string second = star == std::string::npos ? "" : texNames.substr(star + 1);
        for (const std::string& name : {first, second}) {
            if (name.empty())
                continue;
            if (IsSphereName(name)) {
                mat.sphereTexture = AddTexture(m, name);
                mat.sphereMode = LowerExtension(name) == ".spa" ? SphereMode::Add
                                                                 : SphereMode::Multiply;
            } else {
                mat.texture = AddTexture(m, name);
            }
        }
        if (toon != 0xFF)
            pendingToons.push_back({i, toon});
    }

    // ---- bones -------------------------------------------------------------
    const std::uint16_t boneCount = r.U16();
    m.bones.resize(boneCount);
    std::vector<std::uint8_t> boneTypes(boneCount);
    std::vector<int> boneTails(boneCount), boneIkParents(boneCount);
    for (std::uint16_t i = 0; i < boneCount; ++i) {
        Bone& b = m.bones[i];
        const char* raw = r.Take(20);
        b.sjisName = FixedSjis(raw, 20);
        b.name = SjisToUtf8(raw, 20);
        b.parent = BoneIdx(r.U16());
        boneTails[i] = BoneIdx(r.U16());
        boneTypes[i] = r.U8();
        boneIkParents[i] = BoneIdx(r.U16());
        b.position = r.Vec3();
        b.flags = kBoneRotatable | kBoneVisible | kBoneOperable;
        switch (boneTypes[i]) {
        case 1: // rotate + move
        case 2: // IK
            b.flags |= kBoneTranslatable;
            break;
        case 5: // rotation influenced
            if (boneIkParents[i] >= 0) {
                b.flags |= kBoneAppendRotate;
                b.appendParent = boneIkParents[i];
                b.appendWeight = 1.0f;
            }
            break;
        case 9: // rotation coupled: tail is the source, ik field is the ratio
            if (boneTails[i] >= 0) {
                b.flags |= kBoneAppendRotate;
                b.appendParent = boneTails[i];
                b.appendWeight = static_cast<float>(boneIkParents[i]) * 0.01f;
            }
            break;
        default:
            break;
        }
    }

    // ---- IK ----------------------------------------------------------------
    const std::uint16_t ikCount = r.U16();
    const std::string knee = Utf8ToSjis("ひざ");
    for (std::uint16_t i = 0; i < ikCount; ++i) {
        const int ikBone = BoneIdx(r.U16());
        const int target = BoneIdx(r.U16());
        const std::uint8_t chain = r.U8();
        const std::uint16_t iterations = r.U16();
        const float weight = r.F32();
        std::vector<int> links(chain);
        for (auto& l : links)
            l = BoneIdx(r.U16());
        if (ikBone < 0 || ikBone >= boneCount)
            continue;
        Bone& b = m.bones[static_cast<std::size_t>(ikBone)];
        b.flags |= kBoneIK;
        b.ikTarget = target;
        b.ikLoop = iterations;
        b.ikLimitAngle = weight * 4.0f;
        for (int l : links) {
            IkLink link;
            link.bone = l;
            if (l >= 0 && l < boneCount &&
                m.bones[static_cast<std::size_t>(l)].sjisName.find(knee) != std::string::npos) {
                link.hasLimit = true;
                link.limitMin = glm::vec3(glm::radians(-180.0f), 0, 0);
                link.limitMax = glm::vec3(glm::radians(-0.5f), 0, 0);
            }
            b.ikLinks.push_back(link);
        }
    }

    // ---- morphs (skins) ----------------------------------------------------
    const std::uint16_t skinCount = r.U16();
    std::vector<int> baseIndices;
    for (std::uint16_t i = 0; i < skinCount; ++i) {
        const char* raw = r.Take(20);
        const std::uint32_t n = r.U32();
        const std::uint8_t type = r.U8();
        if (type == 0) { // base: absolute positions of all morphed vertices
            baseIndices.resize(n);
            for (std::uint32_t k = 0; k < n; ++k) {
                baseIndices[k] = static_cast<int>(r.U32());
                r.Vec3();
            }
            continue;
        }
        Morph mo;
        mo.sjisName = FixedSjis(raw, 20);
        mo.name = SjisToUtf8(raw, 20);
        mo.type = MorphType::Vertex;
        mo.panel = type <= 4 ? type : 4;
        for (std::uint32_t k = 0; k < n; ++k) {
            const std::uint32_t local = r.U32();
            const glm::vec3 offset = r.Vec3();
            if (local < baseIndices.size())
                mo.vertices.push_back({baseIndices[local], offset});
        }
        m.morphs.push_back(std::move(mo));
    }

    // ---- display lists (skipped) ------------------------------------------
    const std::uint8_t skinDisp = r.U8();
    r.Skip(static_cast<std::size_t>(skinDisp) * 2);
    const std::uint8_t boneDispNames = r.U8();
    r.Skip(static_cast<std::size_t>(boneDispNames) * 50);
    const std::uint32_t boneDisp = r.U32();
    r.Skip(static_cast<std::size_t>(boneDisp) * 3);

    // ---- optional extensions ----------------------------------------------
    std::vector<std::string> toonNames;
    if (!r.AtEnd()) {
        if (r.U8() != 0) { // English names
            r.Skip(20 + 256);
            r.Skip(static_cast<std::size_t>(boneCount) * 20);
            if (skinCount > 0)
                r.Skip(static_cast<std::size_t>(skinCount - 1) * 20);
            r.Skip(static_cast<std::size_t>(boneDispNames) * 50);
        }
    }
    if (r.Remaining() >= 1000) {
        for (int i = 0; i < 10; ++i)
            toonNames.push_back(SjisToUtf8(r.Take(100), 100));
    }
    for (const auto& t : pendingToons) {
        Material& mat = m.materials[t.material];
        const std::string defaultName = "toon" + std::string(t.index + 1 < 10 ? "0" : "") +
                                        std::to_string(t.index + 1) + ".bmp";
        const std::string name =
            t.index < static_cast<int>(toonNames.size()) ? toonNames[t.index] : defaultName;
        const std::string resolved = ResolvePath(m.directory, name);
        if (!resolved.empty()) {
            mat.sharedToon = false;
            mat.toon = AddTexture(m, name);
        } else if (t.index >= 0 && t.index < 10) {
            mat.sharedToon = true;
            mat.toon = t.index;
            // A renamed toon that is not shipped: fall back to the shared slot
            // whose number it carries, if any.
            for (int k = 0; k < 10; ++k) {
                std::string n = name;
                std::transform(n.begin(), n.end(), n.begin(), ::tolower);
                const std::string want = "toon" + std::string(k + 1 < 10 ? "0" : "") +
                                         std::to_string(k + 1) + ".bmp";
                if (n == want)
                    mat.toon = k;
            }
        }
    }

    // ---- physics -----------------------------------------------------------
    if (r.Remaining() >= 4) {
        const std::uint32_t rigidCount = r.U32();
        m.rigidBodies.resize(rigidCount);
        for (auto& rb : m.rigidBodies) {
            rb.name = SjisToUtf8(r.Take(20), 20);
            rb.bone = BoneIdx(r.U16());
            rb.group = r.U8();
            rb.collisionMask = r.U16();
            rb.shape = r.U8();
            rb.size = r.Vec3();
            const glm::vec3 offset = r.Vec3();
            rb.rotation = r.Vec3();
            rb.mass = r.F32();
            rb.linearDamping = r.F32();
            rb.angularDamping = r.F32();
            rb.restitution = r.F32();
            rb.friction = r.F32();
            rb.mode = r.U8();
            // PMD positions are bone-relative; unlinked bodies use bone 0.
            const int anchor = rb.bone >= 0 && rb.bone < boneCount ? rb.bone : 0;
            rb.position = offset + (boneCount > 0 ? m.bones[static_cast<std::size_t>(anchor)].position
                                                  : glm::vec3(0));
        }
    }
    if (r.Remaining() >= 4) {
        const std::uint32_t jointCount = r.U32();
        m.joints.resize(jointCount);
        for (auto& j : m.joints) {
            j.name = SjisToUtf8(r.Take(20), 20);
            j.rigidA = static_cast<int>(r.U32());
            j.rigidB = static_cast<int>(r.U32());
            j.position = r.Vec3();
            j.rotation = r.Vec3();
            j.linearMin = r.Vec3();
            j.linearMax = r.Vec3();
            j.angularMin = r.Vec3();
            j.angularMax = r.Vec3();
            j.springLinear = r.Vec3();
            j.springAngular = r.Vec3();
        }
    }

    FinalizeModel(m);
    return m;
}

} // namespace mds
