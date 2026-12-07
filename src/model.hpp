// Model data loaded from PMX / PMD files.
//
// Everything stays in MikuMikuDance's own left-handed coordinate space
// (+Y up, models face -Z).  Rotations are glm quaternions; a rotation from a
// file (x, y, z, w) maps directly to glm::quat(w, x, y, z).  The renderer
// uses left-handed view/projection matrices, so no axis flipping is needed.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace mds {

enum class SkinType : std::uint8_t { BDEF1, BDEF2, BDEF4, SDEF, QDEF };

struct Vertex {
    glm::vec3 position{};
    glm::vec3 normal{0, 1, 0};
    glm::vec2 uv{};
    SkinType skin = SkinType::BDEF1;
    int bone[4] = {0, -1, -1, -1};
    float weight[4] = {1, 0, 0, 0};
    // SDEF parameters, pre-processed at load time (see FinalizeModel).
    glm::vec3 sdefC{}, sdefR0{}, sdefR1{};
    float edgeScale = 1.0f;
};

enum MaterialFlag : std::uint8_t {
    kMatDoubleSided = 0x01,
    kMatGroundShadow = 0x02,
    kMatSelfShadowMap = 0x04,
    kMatSelfShadow = 0x08,
    kMatEdge = 0x10,
};

enum class SphereMode : std::uint8_t { None = 0, Multiply = 1, Add = 2, SubTexture = 3 };

struct Material {
    std::string name;
    glm::vec4 diffuse{1};
    glm::vec3 specular{0};
    float specularPower = 0;
    glm::vec3 ambient{0};
    std::uint8_t flags = 0;
    glm::vec4 edgeColor{0, 0, 0, 1};
    float edgeSize = 1;
    int texture = -1;       // index into Model::textures
    int sphereTexture = -1; // index into Model::textures
    SphereMode sphereMode = SphereMode::None;
    bool sharedToon = false;
    int toon = -1; // shared: 0..9 (toon01..toon10); else index into textures
    std::uint32_t indexCount = 0;
};

enum BoneFlag : std::uint16_t {
    kBoneTailIsBone = 0x0001,
    kBoneRotatable = 0x0002,
    kBoneTranslatable = 0x0004,
    kBoneVisible = 0x0008,
    kBoneOperable = 0x0010,
    kBoneIK = 0x0020,
    kBoneAppendLocal = 0x0080,
    kBoneAppendRotate = 0x0100,
    kBoneAppendTranslate = 0x0200,
    kBoneFixedAxis = 0x0400,
    kBoneLocalAxis = 0x0800,
    kBoneAfterPhysics = 0x1000,
    kBoneExternalParent = 0x2000,
};

struct IkLink {
    int bone = -1;
    bool hasLimit = false;
    glm::vec3 limitMin{}, limitMax{};
};

struct Bone {
    std::string name;     // UTF-8
    std::string sjisName; // CP932 bytes, used to match VMD keys
    glm::vec3 position{}; // model-space rest position
    int parent = -1;
    int layer = 0;
    std::uint16_t flags = 0;
    int appendParent = -1;
    float appendWeight = 0;
    int ikTarget = -1;
    int ikLoop = 0;
    float ikLimitAngle = 0;
    std::vector<IkLink> ikLinks;
};

enum class MorphType : std::uint8_t {
    Group = 0, Vertex = 1, Bone = 2, UV = 3,
    AddUV1 = 4, AddUV2 = 5, AddUV3 = 6, AddUV4 = 7,
    Material = 8, Flip = 9, Impulse = 10,
};

struct MaterialMorphOffset {
    int material = -1;   // -1: every material
    std::uint8_t op = 0; // 0 multiply, 1 add
    glm::vec4 diffuse{};
    glm::vec3 specular{};
    float specularPower = 0;
    glm::vec3 ambient{};
    glm::vec4 edgeColor{};
    float edgeSize = 0;
    glm::vec4 texture{}, sphere{}, toon{};
};

struct Morph {
    std::string name;
    std::string sjisName;
    std::uint8_t panel = 4; // 0 system, 1 eyebrow, 2 eye, 3 mouth, 4 other
    MorphType type = MorphType::Vertex;
    struct VertexOffset { int vertex; glm::vec3 offset; };
    struct UVOffset { int vertex; glm::vec4 offset; };
    struct BoneOffset { int bone; glm::vec3 translate; glm::quat rotate; };
    struct GroupOffset { int morph; float weight; };
    std::vector<VertexOffset> vertices;
    std::vector<UVOffset> uvs;
    std::vector<BoneOffset> bones;
    std::vector<GroupOffset> groups;
    std::vector<MaterialMorphOffset> materials;
};

struct RigidBodyDef {
    std::string name;
    int bone = -1;
    std::uint8_t group = 0;
    std::uint16_t collisionMask = 0xFFFF;
    std::uint8_t shape = 0; // 0 sphere, 1 box, 2 capsule
    glm::vec3 size{};
    glm::vec3 position{}; // model space
    glm::vec3 rotation{}; // euler radians (MMD order: Z, X, Y)
    float mass = 1, linearDamping = 0, angularDamping = 0, restitution = 0, friction = 0;
    std::uint8_t mode = 0; // 0 follow bone, 1 physics, 2 physics + bone position
};

struct JointDef {
    std::string name;
    int rigidA = -1, rigidB = -1;
    glm::vec3 position{}, rotation{};
    glm::vec3 linearMin{}, linearMax{}, angularMin{}, angularMax{};
    glm::vec3 springLinear{}, springAngular{};
};

struct Model {
    std::string name;
    std::string path;      // file path
    std::string directory; // for resolving textures
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<std::string> textures; // resolved file paths ("" if missing)
    std::vector<Material> materials;
    std::vector<Bone> bones;
    std::vector<Morph> morphs;
    std::vector<RigidBodyDef> rigidBodies;
    std::vector<JointDef> joints;
};

// Loaders throw std::runtime_error with a readable message on failure.
Model LoadPMX(const std::string& path);
Model LoadPMD(const std::string& path);
Model LoadModel(const std::string& path); // dispatches on extension

// Shared post-processing (SDEF pre-computation).
void FinalizeModel(Model& model);

} // namespace mds
