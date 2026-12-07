// OpenGL 3.3 renderer reproducing MikuMikuDance's default look: toon
// shading, sphere maps, specular, edges (outlines) and the planar ground
// shadow.  Works in MMD's left-handed space with left-handed matrices.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <epoxy/gl.h>
#include <glm/glm.hpp>

#include "accessory.hpp"
#include "animation.hpp"
#include "gl.hpp"

namespace mds {

struct ViewCamera {
    glm::vec3 target{0, 10, 0};
    glm::vec3 rotation{0, 0, 0}; // pitch, yaw, roll (radians), MMD convention
    float distance = -45.0f;     // negative = in front of the model
    float fov = 30.0f;           // vertical, degrees
};

struct RenderOptions {
    bool edges = true;
    float edgeScale = 1.0f; // multiplies every material's edge size (0 to 3)
    bool groundShadow = true;
    bool grid = true;
    bool selfShadow = true;
    glm::vec3 lightColor{154.0f / 255.0f};
    glm::vec3 lightDirection{-0.5f, -1.0f, 0.5f};
    glm::vec3 background{1.0f, 1.0f, 1.0f};
    int shadowMapSize = 4096; // self-shadow resolution (quality setting)
    // Render resolution / displayed resolution (render scale), so edge
    // widths stay the same on screen whatever the scale.
    float pixelScale = 1.0f;
};

// An accessory with its placement for this frame.
struct AccessoryDraw {
    const Accessory* accessory;
    glm::mat4 world;
};

class Renderer {
public:
    Renderer();
    ~Renderer();

    // Renders into the rectangle (x, y, width, height) of the framebuffer,
    // in OpenGL window coordinates (origin bottom-left).
    void BeginFrame(int x, int y, int width, int height, const ViewCamera& camera,
                    const RenderOptions& options);
    void BeginFrame(int width, int height, const ViewCamera& camera, const RenderOptions& options) {
        BeginFrame(0, 0, width, height, camera, options);
    }
    void EndFrame();
    const glm::mat4& ViewProjection() const { return viewProjection_; }
    const glm::mat4& View() const { return view_; }
    static glm::mat4 ViewMatrix(const ViewCamera& camera);
    static glm::mat4 ProjectionMatrix(const ViewCamera& camera, float aspect);
    void DrawGrid();
    // Renders the light's depth map for MikuMikuDance-style self shadow.
    // Call after BeginFrame and before DrawModel.
    // Accessories with shadow on cast into it too.
    void RenderShadowMap(const std::vector<const ModelInstance*>& models,
                         const std::vector<AccessoryDraw>& accessories = {});
    // GPU resources are created on first use and refreshed every call.
    void DrawModel(const ModelInstance& instance);
    void ReleaseModel(const ModelInstance* instance);
    // Accessories and their ground shadows; MikuMikuDance draws them
    // before the models.  Static meshes: uploaded once.
    void DrawAccessories(const std::vector<AccessoryDraw>& accessories);
    void ReleaseAccessory(const Accessory* accessory);
    int ShadowMapSize() const { return shadowMapSize_; }
    // The skinning shader linked (else models must be skinned on the CPU).
    bool GpuSkinningAvailable() const { return static_cast<bool>(skinProgram_); }

private:
    struct GpuModel {
        gl::VertexArray vao;
        gl::Buffer vbo, edgeVbo, ebo;
        std::vector<GLuint> textures; // per model texture index (0 = none), owned by textureCache_
        std::vector<bool> textureAlpha;
        // Per material, resolved once (no texture lookups while drawing).
        struct MaterialTextures {
            GLuint texture = 0, sphere = 0, toon = 0;
        };
        std::vector<MaterialTextures> materialTextures;
        std::vector<float> scratch;
        std::uint64_t uploadedFrame = 0;
        GLuint drawVao = 0; // vao (CPU skinned) or gpuVao, set by Upload

        // GPU skinning (created on first use): static skin input, morphed
        // rest positions + UVs, bone matrices (texture buffer), and the
        // transform feedback output (skinned position + normal).
        gl::VertexArray skinVao, gpuVao;
        gl::Buffer skinVbo, morphVbo, skinnedVbo, boneBuffer;
        gl::Texture boneTexture;
        std::uint64_t morphVersion = ~0ull;
        std::vector<float> morphScratch;
    };

    struct GpuAccessory {
        gl::VertexArray vao;
        gl::Buffer vbo, ebo;
        struct MaterialTextures {
            GLuint texture = 0, sphere = 0;
        };
        std::vector<MaterialTextures> materialTextures;
        std::vector<std::pair<glm::vec3, glm::vec3>> materialBounds; // local min / max
    };
    GpuAccessory& PrepareAccessory(const Accessory& accessory);
    void DrawAccessoryGroundShadow(const AccessoryDraw& d, const glm::mat4& shadow);
    void DrawAccessory(const AccessoryDraw& d);

    GpuModel& Prepare(const ModelInstance& instance);
    GpuModel& Upload(const ModelInstance& instance); // once per frame
    void SkinOnGpu(GpuModel& gm, const ModelInstance& instance);
    GLuint MaterialTexture(const GpuModel& gm, int index) const;
    GLuint LoadTexture(const std::string& path, bool clamp, bool* hasAlpha);
    GLuint SharedToon(int index);
    void CreateShadowMap(int size);
    void DrawElements(std::size_t count, std::size_t first); // counts draw calls

    // Uniform locations of the model program, looked up once.
    struct ModelUniforms {
        GLint viewProj, view, lightColor, lightDir, cameraPos, texture, sphere, toon, shadowMap;
        GLint lightViewProj, shadowTexel, receiveShadow, diffuse, ambient, specular, specularPower;
        GLint useTexture, sphereMode, useToon, texMul, texAdd, sphMul, sphAdd, toonMul, toonAdd;
    };
    ModelUniforms mu_{};
    struct AccessoryUniforms {
        GLint viewProj, world, normalMatrix, viewRot, cameraPos, lightDir, lightAmbient, lightDiffuse,
            lightSpecular, diffuse, ambient, emissive, specular, power, opacity, type, useTexture,
            useSphere, texture, sphere, receiveShadow, shadowMap, lightViewProj, shadowTexel;
    };
    AccessoryUniforms au_{};

    // GL objects are owned here and freed by their destructors (needs the
    // context, so the Renderer must be destroyed before it).
    gl::Framebuffer shadowMapFbo_;
    gl::Texture shadowMapTex_;
    gl::Program depthProgram_;
    int shadowMapSize_ = 0;
    bool shadowMapValid_ = false;
    glm::mat4 lightViewProj_{1};
    std::uint64_t frameId_ = 0;
    int viewportX_ = 0, viewportY_ = 0;
    gl::Program modelProgram_, edgeProgram_, shadowProgram_, lineProgram_, accessoryProgram_;
    gl::Program skinProgram_; // empty: no GPU skinning
    static constexpr int kBoneTextureUnit = 7;
    gl::VertexArray gridVao_;
    gl::Buffer gridVbo_;
    GLsizei gridVertexCount_ = 0;
    gl::Texture whiteTexture_;
    struct CachedTexture {
        gl::Texture texture; // empty if the file could not be loaded
        bool alpha = false;
    };
    std::map<std::string, CachedTexture> textureCache_;
    gl::Texture sharedToons_[11];
    std::map<const ModelInstance*, std::unique_ptr<GpuModel>> models_;
    std::map<const Accessory*, std::unique_ptr<GpuAccessory>> accessories_;

    glm::mat4 view_{1}, projection_{1}, viewProjection_{1};
    glm::vec3 cameraPosition_{};
    glm::vec2 viewport_{1, 1};
    RenderOptions options_;
};

} // namespace mds
