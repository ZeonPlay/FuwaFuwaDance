// PMX 2.0 / 2.1 loader.
#include <cstring>
#include <stdexcept>

#include "fs.hpp"
#include "model.hpp"
#include "text.hpp"

namespace mds {
namespace {

struct PmxReader {
    BinaryReader& r;
    bool utf8 = false;
    int additionalUV = 0;
    int vertexIndexSize = 4, textureIndexSize = 4, materialIndexSize = 4;
    int boneIndexSize = 4, morphIndexSize = 4, rigidIndexSize = 4;

    std::string Text() {
        const std::int32_t len = r.I32();
        if (len < 0)
            throw std::runtime_error("bad text length");
        const char* p = r.Take(static_cast<std::size_t>(len));
        return utf8 ? std::string(p, static_cast<std::size_t>(len))
                    : Utf16leToUtf8(p, static_cast<std::size_t>(len));
    }
    // Signed index (texture, material, bone, morph, rigid body).
    int Index(int size) {
        switch (size) {
        case 1: return r.Get<std::int8_t>();
        case 2: return r.Get<std::int16_t>();
        default: return r.Get<std::int32_t>();
        }
    }
    // Vertex indices are unsigned for 1 and 2 byte sizes.
    int VertexIndex() {
        switch (vertexIndexSize) {
        case 1: return r.Get<std::uint8_t>();
        case 2: return r.Get<std::uint16_t>();
        default: return r.Get<std::int32_t>();
        }
    }
    int Bone() { return Index(boneIndexSize); }
    int Texture() { return Index(textureIndexSize); }
    int MaterialIdx() { return Index(materialIndexSize); }
    int MorphIdx() { return Index(morphIndexSize); }
    int Rigid() { return Index(rigidIndexSize); }
};

glm::quat ReadQuat(BinaryReader& r) {
    const glm::vec4 v = r.Vec4(); // x y z w
    return glm::quat(v.w, v.x, v.y, v.z);
}

} // namespace

Model LoadPMX(const std::string& path) {
    const std::vector<char> data = ReadFile(path);
    BinaryReader r(data.data(), data.size());

    if (std::memcmp(r.Take(4), "PMX ", 4) != 0)
        throw std::runtime_error("not a PMX file");
    const float version = r.F32();
    if (version < 2.0f || version > 2.1f + 1e-4f)
        throw std::runtime_error("unsupported PMX version");
    const std::uint8_t globalsCount = r.U8();
    std::uint8_t globals[8] = {0, 0, 4, 4, 4, 4, 4, 4};
    for (std::uint8_t i = 0; i < globalsCount; ++i) {
        const std::uint8_t v = r.U8();
        if (i < 8)
            globals[i] = v;
    }

    PmxReader p{r};
    p.utf8 = globals[0] == 1;
    p.additionalUV = globals[1];
    p.vertexIndexSize = globals[2];
    p.textureIndexSize = globals[3];
    p.materialIndexSize = globals[4];
    p.boneIndexSize = globals[5];
    p.morphIndexSize = globals[6];
    p.rigidIndexSize = globals[7];

    Model m;
    m.path = path;
    m.directory = DirectoryOf(path);
    m.name = p.Text();
    p.Text(); // english name
    p.Text(); // comment
    p.Text(); // english comment

    // ---- vertices ----------------------------------------------------------
    const std::int32_t vertexCount = r.I32();
    m.vertices.resize(static_cast<std::size_t>(vertexCount));
    for (auto& v : m.vertices) {
        v.position = r.Vec3();
        v.normal = r.Vec3();
        v.uv = r.Vec2();
        r.Skip(static_cast<std::size_t>(p.additionalUV) * 16);
        const std::uint8_t type = r.U8();
        switch (type) {
        case 0: // BDEF1
            v.skin = SkinType::BDEF1;
            v.bone[0] = p.Bone();
            v.weight[0] = 1;
            break;
        case 1: // BDEF2
            v.skin = SkinType::BDEF2;
            v.bone[0] = p.Bone();
            v.bone[1] = p.Bone();
            v.weight[0] = r.F32();
            v.weight[1] = 1.0f - v.weight[0];
            break;
        case 2: // BDEF4
        case 4: // QDEF (rendered as BDEF4)
            v.skin = type == 2 ? SkinType::BDEF4 : SkinType::QDEF;
            for (int i = 0; i < 4; ++i)
                v.bone[i] = p.Bone();
            for (int i = 0; i < 4; ++i)
                v.weight[i] = r.F32();
            break;
        case 3: // SDEF
            v.skin = SkinType::SDEF;
            v.bone[0] = p.Bone();
            v.bone[1] = p.Bone();
            v.weight[0] = r.F32();
            v.weight[1] = 1.0f - v.weight[0];
            v.sdefC = r.Vec3();
            v.sdefR0 = r.Vec3();
            v.sdefR1 = r.Vec3();
            break;
        default:
            throw std::runtime_error("unknown vertex weight type");
        }
        v.edgeScale = r.F32();
    }

    // ---- faces -------------------------------------------------------------
    const std::int32_t indexCount = r.I32();
    m.indices.resize(static_cast<std::size_t>(indexCount));
    for (auto& i : m.indices)
        i = static_cast<std::uint32_t>(p.VertexIndex());

    // ---- textures ----------------------------------------------------------
    const std::int32_t textureCount = r.I32();
    for (std::int32_t i = 0; i < textureCount; ++i)
        m.textures.push_back(ResolvePath(m.directory, p.Text()));

    // ---- materials ---------------------------------------------------------
    const std::int32_t materialCount = r.I32();
    m.materials.resize(static_cast<std::size_t>(materialCount));
    for (auto& mat : m.materials) {
        mat.name = p.Text();
        p.Text();
        mat.diffuse = r.Vec4();
        mat.specular = r.Vec3();
        mat.specularPower = r.F32();
        mat.ambient = r.Vec3();
        mat.flags = r.U8();
        mat.edgeColor = r.Vec4();
        mat.edgeSize = r.F32();
        mat.texture = p.Texture();
        mat.sphereTexture = p.Texture();
        mat.sphereMode = static_cast<SphereMode>(r.U8());
        mat.sharedToon = r.U8() != 0;
        mat.toon = mat.sharedToon ? r.U8() : p.Texture();
        p.Text(); // memo
        mat.indexCount = static_cast<std::uint32_t>(r.I32());
    }

    // ---- bones -------------------------------------------------------------
    const std::int32_t boneCount = r.I32();
    m.bones.resize(static_cast<std::size_t>(boneCount));
    for (auto& b : m.bones) {
        b.name = p.Text();
        b.sjisName = Utf8ToSjis(b.name);
        p.Text();
        b.position = r.Vec3();
        b.parent = p.Bone();
        b.layer = r.I32();
        b.flags = r.U16();
        if (b.flags & kBoneTailIsBone)
            p.Bone();
        else
            r.Vec3();
        if (b.flags & (kBoneAppendRotate | kBoneAppendTranslate)) {
            b.appendParent = p.Bone();
            b.appendWeight = r.F32();
        }
        if (b.flags & kBoneFixedAxis)
            r.Vec3();
        if (b.flags & kBoneLocalAxis) {
            r.Vec3();
            r.Vec3();
        }
        if (b.flags & kBoneExternalParent)
            r.I32();
        if (b.flags & kBoneIK) {
            b.ikTarget = p.Bone();
            b.ikLoop = r.I32();
            b.ikLimitAngle = r.F32();
            const std::int32_t links = r.I32();
            for (std::int32_t i = 0; i < links; ++i) {
                IkLink link;
                link.bone = p.Bone();
                link.hasLimit = r.U8() != 0;
                if (link.hasLimit) {
                    link.limitMin = r.Vec3();
                    link.limitMax = r.Vec3();
                }
                b.ikLinks.push_back(link);
            }
        }
    }

    // ---- morphs ------------------------------------------------------------
    const std::int32_t morphCount = r.I32();
    m.morphs.resize(static_cast<std::size_t>(morphCount));
    for (auto& mo : m.morphs) {
        mo.name = p.Text();
        mo.sjisName = Utf8ToSjis(mo.name);
        p.Text();
        mo.panel = r.U8();
        mo.type = static_cast<MorphType>(r.U8());
        const std::int32_t count = r.I32();
        for (std::int32_t i = 0; i < count; ++i) {
            switch (mo.type) {
            case MorphType::Group:
            case MorphType::Flip: {
                const int idx = p.MorphIdx();
                const float w = r.F32();
                mo.groups.push_back({idx, w});
                break;
            }
            case MorphType::Vertex: {
                const int idx = p.VertexIndex();
                mo.vertices.push_back({idx, r.Vec3()});
                break;
            }
            case MorphType::Bone: {
                const int idx = p.Bone();
                const glm::vec3 t = r.Vec3();
                mo.bones.push_back({idx, t, ReadQuat(r)});
                break;
            }
            case MorphType::UV:
            case MorphType::AddUV1:
            case MorphType::AddUV2:
            case MorphType::AddUV3:
            case MorphType::AddUV4: {
                const int idx = p.VertexIndex();
                mo.uvs.push_back({idx, r.Vec4()});
                break;
            }
            case MorphType::Material: {
                MaterialMorphOffset o;
                o.material = p.MaterialIdx();
                o.op = r.U8();
                o.diffuse = r.Vec4();
                o.specular = r.Vec3();
                o.specularPower = r.F32();
                o.ambient = r.Vec3();
                o.edgeColor = r.Vec4();
                o.edgeSize = r.F32();
                o.texture = r.Vec4();
                o.sphere = r.Vec4();
                o.toon = r.Vec4();
                mo.materials.push_back(o);
                break;
            }
            case MorphType::Impulse:
                p.Rigid();
                r.Skip(1 + 12 + 12);
                break;
            default:
                throw std::runtime_error("unknown morph type");
            }
        }
        if (mo.type == MorphType::Flip)
            mo.groups.clear(); // flip morphs are not supported; keep them inert
    }

    // ---- display frames (skipped) -----------------------------------------
    const std::int32_t frameCount = r.I32();
    for (std::int32_t i = 0; i < frameCount; ++i) {
        p.Text();
        p.Text();
        r.U8();
        const std::int32_t n = r.I32();
        for (std::int32_t k = 0; k < n; ++k) {
            if (r.U8() == 0)
                p.Bone();
            else
                p.MorphIdx();
        }
    }

    // ---- rigid bodies ------------------------------------------------------
    if (!r.AtEnd()) {
        const std::int32_t rigidCount = r.I32();
        m.rigidBodies.resize(static_cast<std::size_t>(rigidCount));
        for (auto& rb : m.rigidBodies) {
            rb.name = p.Text();
            p.Text();
            rb.bone = p.Bone();
            rb.group = r.U8();
            rb.collisionMask = r.U16();
            rb.shape = r.U8();
            rb.size = r.Vec3();
            rb.position = r.Vec3();
            rb.rotation = r.Vec3();
            rb.mass = r.F32();
            rb.linearDamping = r.F32();
            rb.angularDamping = r.F32();
            rb.restitution = r.F32();
            rb.friction = r.F32();
            rb.mode = r.U8();
        }
    }

    // ---- joints ------------------------------------------------------------
    if (!r.AtEnd()) {
        const std::int32_t jointCount = r.I32();
        m.joints.resize(static_cast<std::size_t>(jointCount));
        for (auto& j : m.joints) {
            j.name = p.Text();
            p.Text();
            r.U8(); // type (always 6DOF spring)
            j.rigidA = p.Rigid();
            j.rigidB = p.Rigid();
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

void FinalizeModel(Model& m) {
    const int boneCount = static_cast<int>(m.bones.size());
    for (auto& v : m.vertices) {
        for (int i = 0; i < 4; ++i) {
            if (v.bone[i] >= boneCount)
                v.bone[i] = -1;
        }
        if (v.bone[0] < 0)
            v.bone[0] = 0;
        if (v.skin == SkinType::SDEF) {
            // Pre-compute the SDEF rotation centers once.
            const float w0 = v.weight[0], w1 = v.weight[1];
            const glm::vec3 center = v.sdefC;
            const glm::vec3 rw = v.sdefR0 * w0 + v.sdefR1 * w1;
            const glm::vec3 r0 = center + v.sdefR0 - rw;
            const glm::vec3 r1 = center + v.sdefR1 - rw;
            v.sdefR0 = (center + r0) * 0.5f;
            v.sdefR1 = (center + r1) * 0.5f;
            if (v.bone[1] < 0)
                v.skin = SkinType::BDEF1;
        }
    }
    for (auto& b : m.bones) {
        if (b.parent >= boneCount)
            b.parent = -1;
        if (b.appendParent >= boneCount)
            b.appendParent = -1;
    }
    // Clamp material index ranges to the index buffer.
    std::size_t total = 0;
    for (auto& mat : m.materials) {
        if (total + mat.indexCount > m.indices.size())
            mat.indexCount = static_cast<std::uint32_t>(m.indices.size() - total);
        total += mat.indexCount;
    }
    for (auto& idx : m.indices) {
        if (idx >= m.vertices.size())
            idx = 0;
    }
}

Model LoadModel(const std::string& path) {
    const std::string ext = LowerExtension(path);
    if (ext == ".pmx")
        return LoadPMX(path);
    if (ext == ".pmd")
        return LoadPMD(path);
    throw std::runtime_error("unsupported model format: " + ext);
}

} // namespace mds
