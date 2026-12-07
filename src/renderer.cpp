#include "renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include <SDL3/SDL.h>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "image.hpp"
#include "perf.hpp"

namespace mds {
namespace {

const char* kModelVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
uniform mat4 uViewProj;
out vec3 vPos;
out vec3 vNormal;
out vec2 vUV;
void main() {
    vPos = aPos;
    vNormal = aNormal;
    vUV = aUV;
    gl_Position = uViewProj * vec4(aPos, 1.0);
}
)";

const char* kModelFS = R"(#version 330 core
in vec3 vPos;
in vec3 vNormal;
in vec2 vUV;
uniform mat4 uView;
uniform vec4 uDiffuse;
uniform vec3 uAmbient;
uniform vec3 uSpecular;
uniform float uSpecularPower;
uniform vec3 uLightColor;
uniform vec3 uLightDir;
uniform vec3 uCameraPos;
uniform int uUseTexture;
uniform sampler2D uTexture;
uniform vec4 uTextureMul;
uniform vec4 uTextureAdd;
uniform int uSphereMode;
uniform sampler2D uSphere;
uniform vec4 uSphereMul;
uniform vec4 uSphereAdd;
uniform int uUseToon;
uniform sampler2D uToon;
uniform vec4 uToonMul;
uniform vec4 uToonAdd;
uniform int uReceiveShadow;
uniform sampler2DShadow uShadowMap;
uniform mat4 uLightViewProj;
uniform float uShadowTexel;
out vec4 FragColor;
float ShadowLit() {
    vec4 lp = uLightViewProj * vec4(vPos, 1.0);
    vec3 sc = lp.xyz / lp.w * 0.5 + 0.5;
    if (sc.x <= 0.0 || sc.x >= 1.0 || sc.y <= 0.0 || sc.y >= 1.0 || sc.z >= 1.0)
        return 1.0;
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            lit += texture(uShadowMap, vec3(sc.xy + vec2(x, y) * uShadowTexel, sc.z - 0.0015));
    return lit / 9.0;
}
void main() {
    vec3 N = normalize(vNormal);
    vec3 color = clamp(uDiffuse.rgb * uLightColor + uAmbient, 0.0, 1.0);
    float alpha = uDiffuse.a;
    if (uUseTexture != 0) {
        vec4 t = texture(uTexture, vUV);
        t.rgb = clamp(t.rgb * uTextureMul.rgb + uTextureAdd.rgb, 0.0, 1.0);
        t.a = clamp(t.a * uTextureMul.a + uTextureAdd.a, 0.0, 1.0);
        color *= t.rgb;
        alpha *= t.a;
    }
    if (alpha < 1.0 / 255.0)
        discard;
    if (uSphereMode != 0) {
        vec3 nv = normalize(mat3(uView) * N);
        vec2 suv = vec2(nv.x * 0.5 + 0.5, 0.5 - nv.y * 0.5);
        vec3 s = texture(uSphere, suv).rgb * uSphereMul.rgb + uSphereAdd.rgb;
        if (uSphereMode == 2)
            color += s;
        else
            color *= s;
    }
    if (uReceiveShadow != 0) {
        // MikuMikuDance self shadow (full.fx): the lit amount is the smaller of
        // the toon-sharpened lambert term and the shadow map, blended between
        // the toon's dark color and white.
        float ln = dot(N, -uLightDir);
        float comp = min(clamp(ln * 3.0, 0.0, 1.0), ShadowLit());
        vec3 dark = uUseToon != 0 ? texture(uToon, vec2(0.0, 1.0)).rgb * uToonMul.rgb + uToonAdd.rgb
                                  : vec3(0.6);
        color *= mix(dark, vec3(1.0), comp);
    } else if (uUseToon != 0) {
        float ln = dot(N, -uLightDir);
        vec3 toon = texture(uToon, vec2(0.0, 0.5 - ln * 0.5)).rgb;
        toon = toon * uToonMul.rgb + uToonAdd.rgb;
        color *= toon;
    }
    if (uSpecularPower > 0.0) {
        vec3 E = normalize(uCameraPos - vPos);
        vec3 H = normalize(E - uLightDir);
        color += pow(max(dot(H, N), 0.0), uSpecularPower) * uSpecular * uLightColor;
    }
    FragColor = vec4(clamp(color, 0.0, 1.0), alpha);
}
)";

const char* kEdgeVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 3) in float aEdgeScale;
uniform mat4 uViewProj;
uniform vec2 uViewport;
uniform float uEdgeSize;
void main() {
    vec4 p = uViewProj * vec4(aPos, 1.0);
    vec4 q = uViewProj * vec4(aPos + aNormal, 1.0);
    vec2 dir = q.xy / q.w - p.xy / p.w;
    float len = length(dir);
    if (len > 1e-6) {
        dir /= len;
        float px = uEdgeSize * aEdgeScale * max(1.0, uViewport.y / 720.0);
        p.xy += dir * px * 2.0 / uViewport * p.w;
    }
    gl_Position = p;
}
)";

const char* kColorFS = R"(#version 330 core
uniform vec4 uColor;
out vec4 FragColor;
void main() { FragColor = uColor; }
)";

const char* kShadowVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uViewProj;
uniform mat4 uShadow;
void main() { gl_Position = uViewProj * uShadow * vec4(aPos, 1.0); }
)";

const char* kDepthVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
uniform mat4 uViewProj;
out vec2 vUV;
void main() { vUV = aUV; gl_Position = uViewProj * vec4(aPos, 1.0); }
)";

const char* kDepthFS = R"(#version 330 core
in vec2 vUV;
uniform int uUseTexture;
uniform sampler2D uTexture;
uniform float uAlpha;
void main() {
    float a = uAlpha;
    if (uUseTexture != 0)
        a *= texture(uTexture, vUV).a;
    if (a < 0.5)
        discard;
}
)";

const char* kLineVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aColor;
uniform mat4 uViewProj;
out vec4 vColor;
void main() { vColor = aColor; gl_Position = uViewProj * vec4(aPos, 1.0); }
)";

const char* kLineFS = R"(#version 330 core
in vec4 vColor;
out vec4 FragColor;
void main() { FragColor = vColor; }
)";

// Accessories: Direct3D 9 fixed-function lighting, per vertex, the way
// MikuMikuDance sets it up (upstream MikuDanceStudio src/render/accessory.cpp): material ambient =
// the file's diffuse, material diffuse / specular scaled by 0.1, light
// diffuse 10, light ambient = light color - 0.3, and normals transformed by
// the inverse transpose of the world matrix without renormalizing (so the
// accessory scale changes its shading, as in MikuMikuDance).  With shadow on
// and self shadow, the effect path: normalized normals, shadow-map lookup.
const char* kAccessoryVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
uniform mat4 uViewProj;
uniform mat4 uWorld;
uniform mat3 uNormalMatrix;
uniform mat3 uViewRot;
uniform vec3 uCameraPos;
uniform vec3 uLightDir;
uniform vec3 uLightAmbient;
uniform vec3 uLightDiffuse;
uniform vec3 uLightSpecular;
uniform vec4 uDiffuse;
uniform vec3 uAmbient;
uniform vec3 uEmissive;
uniform vec3 uSpecular;
uniform float uPower;
uniform int uReceiveShadow;
out vec3 vBase;
out vec3 vDiffuse;
out vec3 vSpecular;
out float vAlpha;
out vec2 vUV;
out vec2 vSphereUV;
out vec3 vPos;
out vec3 vNormal;
void main() {
    vec4 wp = uWorld * vec4(aPos, 1.0);
    vec3 n = uNormalMatrix * aNormal;
    if (uReceiveShadow != 0) {
        float len = length(n);
        n = len > 0.0 ? n / len : n;
    }
    float ndl = dot(n, -uLightDir);
    vBase = uEmissive + uAmbient * uLightAmbient;
    vDiffuse = uDiffuse.rgb * uLightDiffuse * max(ndl, 0.0);
    vSpecular = vec3(0.0);
    if (ndl > 0.0) {
        vec3 h = normalize(normalize(uCameraPos - wp.xyz) - uLightDir);
        float nh = max(dot(n, h), 0.0);
        vSpecular = uSpecular * uLightSpecular * (uPower > 0.0 ? pow(nh, uPower) : 1.0);
    }
    vAlpha = uDiffuse.a;
    vUV = aUV;
    vec3 cn = uViewRot * n; // camera-space normal (texture coordinate generation)
    vSphereUV = vec2(cn.x * 0.5 + 0.5, 0.5 - cn.y * 0.5);
    vPos = wp.xyz;
    vNormal = n;
    gl_Position = uViewProj * wp;
}
)";

const char* kAccessoryFS = R"(#version 330 core
in vec3 vBase;
in vec3 vDiffuse;
in vec3 vSpecular;
in float vAlpha;
in vec2 vUV;
in vec2 vSphereUV;
in vec3 vPos;
in vec3 vNormal;
uniform float uOpacity;
uniform int uType;
uniform int uUseTexture;
uniform int uUseSphere;
uniform sampler2D uTexture;
uniform sampler2D uSphere;
uniform int uReceiveShadow;
uniform sampler2DShadow uShadowMap;
uniform mat4 uLightViewProj;
uniform float uShadowTexel;
out vec4 FragColor;
float ShadowLit() {
    vec4 lp = uLightViewProj * vec4(vPos, 1.0);
    vec3 sc = lp.xyz / lp.w * 0.5 + 0.5;
    if (sc.x <= 0.0 || sc.x >= 1.0 || sc.y <= 0.0 || sc.y >= 1.0 || sc.z >= 1.0)
        return 1.0;
    float lit = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            lit += texture(uShadowMap, vec3(sc.xy + vec2(x, y) * uShadowTexel, sc.z - 0.0015));
    return lit / 9.0;
}
void main() {
    float lit = uReceiveShadow != 0 ? ShadowLit() : 1.0;
    vec4 c = vec4(clamp(vBase + vDiffuse * lit, 0.0, 1.0), vAlpha * uOpacity);
    // stage 0: texture or sphere map; stage 1: the sub texture's sphere map
    if (uType == 1 || uType == 2) {
        if (uUseTexture != 0) {
            vec4 s = texture(uTexture, vSphereUV);
            c.rgb = uType == 2 ? min(c.rgb + s.rgb, 1.0) : c.rgb * s.rgb;
            c.a *= s.a;
        }
    } else if (uUseTexture != 0) {
        c *= texture(uTexture, vUV);
    }
    if ((uType == 4 || uType == 5) && uUseSphere != 0) {
        vec4 s = texture(uSphere, vSphereUV);
        c.rgb = uType == 5 ? min(c.rgb + s.rgb, 1.0) : c.rgb * s.rgb;
        c.a *= s.a;
    }
    if (c.a < 1.0 / 255.0)
        discard; // alpha test, ALPHAREF 1
    FragColor = vec4(min(c.rgb + vSpecular * lit, 1.0), c.a);
}
)";

// GPU skinning, run once per frame into a transform feedback buffer: the
// same math as ModelInstance::Skin() (glm's quat_cast / slerp / mat3_cast
// for SDEF), so the shadow, model and edge passes read skinned vertices.
const char* kSkinVS = R"(#version 330 core
layout(location = 0) in vec3 aPos;     // morphed rest position
layout(location = 1) in vec3 aNormal;  // rest normal
layout(location = 4) in ivec4 aBones;
layout(location = 5) in vec4 aWeights;
layout(location = 6) in vec3 aSdefC;
layout(location = 7) in vec3 aSdefR0;
layout(location = 8) in vec3 aSdefR1;
layout(location = 9) in int aType;     // SkinType: 0 BDEF1, 1 BDEF2, 2 BDEF4, 3 SDEF, 4 QDEF
uniform samplerBuffer uBones;          // 4 texels (columns) per bone
out vec3 oPos;
out vec3 oNormal;
mat4 Bone(int i) {
    i = max(i, 0) * 4;
    return mat4(texelFetch(uBones, i), texelFetch(uBones, i + 1), texelFetch(uBones, i + 2),
                texelFetch(uBones, i + 3));
}
vec4 QuatCast(mat3 m) { // (x, y, z, w)
    float fx = m[0][0] - m[1][1] - m[2][2];
    float fy = m[1][1] - m[0][0] - m[2][2];
    float fz = m[2][2] - m[0][0] - m[1][1];
    float fw = m[0][0] + m[1][1] + m[2][2];
    int index = 0;
    float biggest = fw;
    if (fx > biggest) { biggest = fx; index = 1; }
    if (fy > biggest) { biggest = fy; index = 2; }
    if (fz > biggest) { biggest = fz; index = 3; }
    float v = sqrt(biggest + 1.0) * 0.5;
    float mult = 0.25 / v;
    if (index == 0)
        return vec4((m[1][2] - m[2][1]) * mult, (m[2][0] - m[0][2]) * mult, (m[0][1] - m[1][0]) * mult, v);
    if (index == 1)
        return vec4(v, (m[0][1] + m[1][0]) * mult, (m[2][0] + m[0][2]) * mult, (m[1][2] - m[2][1]) * mult);
    if (index == 2)
        return vec4((m[0][1] + m[1][0]) * mult, v, (m[1][2] + m[2][1]) * mult, (m[2][0] - m[0][2]) * mult);
    return vec4((m[2][0] + m[0][2]) * mult, (m[1][2] + m[2][1]) * mult, v, (m[0][1] - m[1][0]) * mult);
}
vec4 Slerp(vec4 x, vec4 y, float a) {
    vec4 z = y;
    float c = dot(x, y);
    if (c < 0.0) { z = -y; c = -c; }
    if (c > 1.0 - 1.1920929e-7)
        return mix(x, z, a);
    float angle = acos(c);
    return (sin((1.0 - a) * angle) * x + sin(a * angle) * z) / sin(angle);
}
mat3 Mat3Cast(vec4 q) {
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xz = q.x * q.z, xy = q.x * q.y, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    return mat3(1.0 - 2.0 * (yy + zz), 2.0 * (xy + wz), 2.0 * (xz - wy),
                2.0 * (xy - wz), 1.0 - 2.0 * (xx + zz), 2.0 * (yz + wx),
                2.0 * (xz + wy), 2.0 * (yz - wx), 1.0 - 2.0 * (xx + yy));
}
void main() {
    vec4 p = vec4(aPos, 1.0);
    vec3 pos, nrm;
    if (aType == 0) {
        mat4 m = Bone(aBones.x);
        pos = vec3(m * p);
        nrm = mat3(m) * aNormal;
    } else if (aType == 1) {
        mat4 m = Bone(aBones.x) * aWeights.x + Bone(aBones.y) * aWeights.y;
        pos = vec3(m * p);
        nrm = mat3(m) * aNormal;
    } else if (aType == 3) {
        mat4 m0 = Bone(aBones.x), m1 = Bone(aBones.y);
        mat3 rot = Mat3Cast(Slerp(QuatCast(mat3(m0)), QuatCast(mat3(m1)), aWeights.y));
        pos = rot * (aPos - aSdefC) + vec3(m0 * vec4(aSdefR0, 1.0)) * aWeights.x +
              vec3(m1 * vec4(aSdefR1, 1.0)) * aWeights.y;
        nrm = rot * aNormal;
    } else {
        mat4 m = mat4(0.0);
        float total = 0.0;
        for (int k = 0; k < 4; ++k) {
            if (aBones[k] < 0 || aWeights[k] == 0.0)
                continue;
            m += Bone(aBones[k]) * aWeights[k];
            total += aWeights[k];
        }
        if (total <= 0.0)
            m = Bone(aBones.x);
        else if (abs(total - 1.0) > 1e-4)
            m /= total;
        pos = vec3(m * p);
        nrm = mat3(m) * aNormal;
    }
    float len = length(nrm);
    oPos = pos;
    oNormal = len > 0.0 ? nrm / len : vec3(0.0, 1.0, 0.0);
}
)";

// One skinning input record per vertex (static).
struct SkinVertex {
    float normal[3];
    float weight[4];
    float sdefC[3], sdefR0[3], sdefR1[3];
    std::int32_t bone[4];
    std::int32_t type;
};
static_assert(sizeof(SkinVertex) == 21 * 4, "packed");

gl::Shader Compile(GLenum type, const char* src) {
    gl::Shader s(glCreateShader(type));
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        throw std::runtime_error(std::string("shader compile failed: ") + log);
    }
    return s;
}

// The shaders (and, on failure, the program) are freed on every path.
gl::Program Link(const char* vs, const char* fs) {
    const gl::Shader v = Compile(GL_VERTEX_SHADER, vs);
    const gl::Shader f = Compile(GL_FRAGMENT_SHADER, fs);
    gl::Program p = gl::Program::Create();
    glAttachShader(p, v);
    glAttachShader(p, f);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        throw std::runtime_error(std::string("shader link failed: ") + log);
    }
    return p;
}

// A vertex-only program whose outputs go to a transform feedback buffer.
gl::Program LinkFeedback(const char* vs, const char* const* varyings, GLsizei count) {
    const gl::Shader v = Compile(GL_VERTEX_SHADER, vs);
    gl::Program p = gl::Program::Create();
    glAttachShader(p, v);
    glTransformFeedbackVaryings(p, count, varyings, GL_INTERLEAVED_ATTRIBS);
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(p, sizeof log, nullptr, log);
        throw std::runtime_error(std::string("shader link failed: ") + log);
    }
    return p;
}

GLint U(GLuint program, const char* name) { return glGetUniformLocation(program, name); }

// Frustum culling: false only if the box (lo, hi) under `mvp` lies wholly
// outside one clip plane.  `margin` widens the x / y planes (edges are
// drawn a few pixels outside the geometry).
bool BoxInFrustum(const glm::mat4& mvp, const glm::vec3& lo, const glm::vec3& hi, float margin = 0.0f) {
    int outside[6] = {0, 0, 0, 0, 0, 0};
    const float k = 1.0f + margin;
    for (int i = 0; i < 8; ++i) {
        const glm::vec4 c = mvp * glm::vec4(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z, 1.0f);
        outside[0] += c.x < -c.w * k;
        outside[1] += c.x > c.w * k;
        outside[2] += c.y < -c.w * k;
        outside[3] += c.y > c.w * k;
        outside[4] += c.z < -c.w;
        outside[5] += c.z > c.w;
    }
    for (int n : outside) {
        if (n == 8)
            return false;
    }
    return true;
}

// Planar ground shadow: projects along the light onto y = 0 (slightly above).
glm::mat4 GroundShadowMatrix(const glm::vec3& lightDir) {
    glm::mat4 shadow(1);
    shadow[1][0] = -lightDir.x / lightDir.y;
    shadow[1][1] = 0.0f;
    shadow[1][2] = -lightDir.z / lightDir.y;
    shadow[3][1] = 0.02f;
    return shadow;
}

gl::Texture UploadTexture(const Image& img, bool clamp) {
    gl::Texture tex = gl::Texture::Create();
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, img.width, img.height, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 img.rgba.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    const GLint wrap = clamp ? GL_CLAMP_TO_EDGE : GL_REPEAT;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
    if (epoxy_has_gl_extension("GL_EXT_texture_filter_anisotropic")) {
        GLfloat maxAniso = 1;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, std::min(8.0f, maxAniso));
    }
    return tex;
}

} // namespace

Renderer::Renderer() {
    modelProgram_ = Link(kModelVS, kModelFS);
    edgeProgram_ = Link(kEdgeVS, kColorFS);
    shadowProgram_ = Link(kShadowVS, kColorFS);
    lineProgram_ = Link(kLineVS, kLineFS);
    depthProgram_ = Link(kDepthVS, kDepthFS);
    accessoryProgram_ = Link(kAccessoryVS, kAccessoryFS);
    try {
        static const char* const kVaryings[] = {"oPos", "oNormal"};
        skinProgram_ = LinkFeedback(kSkinVS, kVaryings, 2);
        glUseProgram(skinProgram_);
        glUniform1i(U(skinProgram_, "uBones"), kBoneTextureUnit);
        glUseProgram(0);
    } catch (const std::exception& e) {
        std::fprintf(stderr, "GPU skinning unavailable (%s); skinning on the CPU\n", e.what());
        skinProgram_ = gl::Program();
    }

    {
        const GLuint p = modelProgram_;
        mu_ = ModelUniforms{U(p, "uViewProj"), U(p, "uView"), U(p, "uLightColor"), U(p, "uLightDir"),
                            U(p, "uCameraPos"), U(p, "uTexture"), U(p, "uSphere"), U(p, "uToon"),
                            U(p, "uShadowMap"), U(p, "uLightViewProj"), U(p, "uShadowTexel"),
                            U(p, "uReceiveShadow"), U(p, "uDiffuse"), U(p, "uAmbient"), U(p, "uSpecular"),
                            U(p, "uSpecularPower"), U(p, "uUseTexture"), U(p, "uSphereMode"),
                            U(p, "uUseToon"), U(p, "uTextureMul"), U(p, "uTextureAdd"),
                            U(p, "uSphereMul"), U(p, "uSphereAdd"), U(p, "uToonMul"), U(p, "uToonAdd")};
    }
    {
        const GLuint p = accessoryProgram_;
        au_ = AccessoryUniforms{U(p, "uViewProj"), U(p, "uWorld"), U(p, "uNormalMatrix"), U(p, "uViewRot"),
                                U(p, "uCameraPos"), U(p, "uLightDir"), U(p, "uLightAmbient"),
                                U(p, "uLightDiffuse"), U(p, "uLightSpecular"), U(p, "uDiffuse"),
                                U(p, "uAmbient"), U(p, "uEmissive"), U(p, "uSpecular"), U(p, "uPower"),
                                U(p, "uOpacity"), U(p, "uType"), U(p, "uUseTexture"), U(p, "uUseSphere"),
                                U(p, "uTexture"), U(p, "uSphere"), U(p, "uReceiveShadow"),
                                U(p, "uShadowMap"), U(p, "uLightViewProj"), U(p, "uShadowTexel")};
    }
    CreateShadowMap(4096);

    Image white;
    white.width = white.height = 1;
    white.rgba = {255, 255, 255, 255};
    whiteTexture_ = UploadTexture(white, true);

    // Ground grid like MikuMikuDance: 5-unit cells, colored X / Z axes.
    std::vector<float> lines;
    auto line = [&lines](glm::vec3 a, glm::vec3 b, glm::vec4 c) {
        for (const glm::vec3& p : {a, b}) {
            lines.insert(lines.end(), {p.x, p.y, p.z, c.r, c.g, c.b, c.a});
        }
    };
    const glm::vec4 gray(0.55f, 0.55f, 0.55f, 1.0f);
    for (int i = -10; i <= 10; ++i) {
        const float v = static_cast<float>(i) * 5.0f;
        line({v, 0, -50}, {v, 0, 50}, i == 0 ? glm::vec4(0.2f, 0.2f, 0.9f, 1) : gray);
        line({-50, 0, v}, {50, 0, v}, i == 0 ? glm::vec4(0.9f, 0.2f, 0.2f, 1) : gray);
    }
    line({0, 0, 0}, {0, 5, 0}, glm::vec4(0.2f, 0.8f, 0.2f, 1));
    gridVertexCount_ = static_cast<GLsizei>(lines.size() / 7);
    gridVao_ = gl::VertexArray::Create();
    gridVbo_ = gl::Buffer::Create();
    glBindVertexArray(gridVao_);
    glBindBuffer(GL_ARRAY_BUFFER, gridVbo_);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(lines.size() * sizeof(float)),
                 lines.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 7 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 7 * sizeof(float),
                          reinterpret_cast<void*>(3 * sizeof(float)));
    glBindVertexArray(0);
}

// Every GL object is a member owner; they are freed in reverse order.
Renderer::~Renderer() = default;

void Renderer::CreateShadowMap(int size) {
    shadowMapSize_ = size;
    shadowMapFbo_.reset();
    shadowMapTex_ = gl::Texture::Create();
    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glBindTexture(GL_TEXTURE_2D, shadowMapTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, shadowMapSize_, shadowMapSize_, 0,
                 GL_DEPTH_COMPONENT, GL_FLOAT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
    shadowMapFbo_ = gl::Framebuffer::Create();
    glBindFramebuffer(GL_FRAMEBUFFER, shadowMapFbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadowMapTex_, 0);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        shadowMapFbo_.reset(); // no self shadow
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
}

void Renderer::DrawElements(std::size_t count, std::size_t first) {
    glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(count), GL_UNSIGNED_INT,
                   reinterpret_cast<void*>(first * sizeof(std::uint32_t)));
    perf::Counters& c = perf::FrameCounters();
    ++c.drawCalls;
    c.triangles += static_cast<std::int64_t>(count / 3);
}

GLuint Renderer::LoadTexture(const std::string& path, bool clamp, bool* hasAlpha) {
    if (path.empty())
        return 0;
    const std::string key = path + (clamp ? "|c" : "|r");
    auto it = textureCache_.find(key);
    if (it == textureCache_.end()) {
        CachedTexture entry;
        Image img;
        if (LoadImage(path, img)) {
            entry.texture = UploadTexture(img, clamp);
            entry.alpha = img.hasAlpha;
        } else {
            std::fprintf(stderr, "texture not loaded: %s\n", path.c_str());
        }
        it = textureCache_.emplace(key, std::move(entry)).first;
    }
    if (hasAlpha)
        *hasAlpha = it->second.alpha;
    return it->second.texture;
}

GLuint Renderer::SharedToon(int index) {
    // index -1 -> toon00 (white), 0..9 -> toon01..toon10
    const int slot = index + 1;
    if (slot < 0 || slot > 10)
        return whiteTexture_;
    if (sharedToons_[slot])
        return sharedToons_[slot];
    // MikuMikuDance's own toon01..10.bmp are not distributed with this
    // program.  Users who own MMD can copy them (from its Data folder) into
    // ~/.local/share/fuwafuwadance/toon for the exact look; $FFD_TOON_DIR
    // and the build-time FFD_TOON_DIR (a development checkout) are searched
    // too.  Otherwise the built-in ramps below are used.
    std::vector<std::string> dirs;
    if (const char* env = std::getenv("FFD_TOON_DIR"))
        dirs.emplace_back(env);
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && data[0])
        dirs.push_back(std::string(data) + "/fuwafuwadance/toon");
    else if (const char* home = std::getenv("HOME"))
        dirs.push_back(std::string(home) + "/.local/share/fuwafuwadance/toon");
    if (const char* base = SDL_GetBasePath())
        dirs.push_back(std::string(base) + "../share/fuwafuwadance/toon");
#ifdef FFD_TOON_DIR
    dirs.emplace_back(FFD_TOON_DIR);
#endif
    Image img;
    bool loaded = false;
    for (const auto& dir : dirs) {
        for (const char* ext : {"bmp", "png", "BMP", "PNG"}) {
            char file[24];
            std::snprintf(file, sizeof file, "toon%02d.%s", slot, ext);
            if (LoadImage(dir + "/" + file, img)) {
                loaded = true;
                break;
            }
        }
        if (loaded)
            break;
    }
    if (!loaded) {
        // Built-in ramps (this project's own values): row 0 is lit, row 31
        // is the deepest shade.  Each slot has a lit and a shade color, a
        // step (start row and width in rows; small = hard, as MMD's toons
        // are) and an optional lighter band inside the lit part (toon06).
        struct Ramp {
            std::uint8_t lit[3], shade[3];
            float stepStart, stepWidth;
            int bandFrom, bandTo;  // rows, inclusive; bandFrom < 0 = no band
            std::uint8_t band[3];
        };
        static const Ramp kRamps[11] = {
            {{255, 255, 255}, {255, 255, 255}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 00 white
            {{255, 255, 255}, {200, 200, 202}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 01 grey
            {{255, 255, 255}, {247, 222, 224}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 02 pink
            {{255, 255, 255}, {150, 150, 154}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 03 dark grey
            {{255, 255, 255}, {250, 240, 233}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 04 warm white
            {{255, 255, 255}, {255, 229, 219}, 17.5f, 7.0f, -1, -1, {0, 0, 0}},        // 05 peach, soft
            {{255, 236, 104}, {197, 173, 14}, 21.5f, 3.0f, 9, 10, {255, 249, 204}},   // 06 gold
            {{255, 255, 255}, {242, 242, 248}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 07 cool white
            {{255, 255, 255}, {248, 241, 236}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 08 cream
            {{255, 255, 255}, {238, 244, 246}, 15.0f, 1.0f, -1, -1, {0, 0, 0}},        // 09 aqua white
            {{255, 255, 255}, {246, 238, 244}, 15.0f, 1.0f, -1, -1, {0, 0, 0}}};       // 10 lilac white
        const Ramp& r = kRamps[slot];
        img.width = 1;
        img.height = 32;
        img.rgba.clear();
        for (int y = 0; y < 32; ++y) {
            const float t = std::clamp((static_cast<float>(y) - r.stepStart) / r.stepWidth, 0.0f, 1.0f);
            const bool inBand = r.bandFrom >= 0 && y >= r.bandFrom && y <= r.bandTo;
            const std::uint8_t* lit = inBand ? r.band : r.lit;
            std::uint8_t px[4] = {255, 255, 255, 255};
            for (int c = 0; c < 3; ++c)
                px[c] = static_cast<std::uint8_t>(std::lround(lit[c] + t * (r.shade[c] - lit[c])));
            img.rgba.insert(img.rgba.end(), px, px + 4);
        }
    }
    sharedToons_[slot] = UploadTexture(img, true);
    return sharedToons_[slot];
}

Renderer::GpuModel& Renderer::Prepare(const ModelInstance& instance) {
    auto it = models_.find(&instance);
    if (it != models_.end())
        return *it->second;

    const Model& m = instance.GetModel();
    auto gm = std::make_unique<GpuModel>();
    gm->vao = gl::VertexArray::Create();
    gm->vbo = gl::Buffer::Create();
    gm->edgeVbo = gl::Buffer::Create();
    gm->ebo = gl::Buffer::Create();
    glBindVertexArray(gm->vao);

    glBindBuffer(GL_ARRAY_BUFFER, gm->vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(m.vertices.size() * 8 * sizeof(float)),
                 nullptr, GL_STREAM_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                          reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                          reinterpret_cast<void*>(6 * sizeof(float)));

    std::vector<float> edgeScale(m.vertices.size());
    for (std::size_t i = 0; i < m.vertices.size(); ++i)
        edgeScale[i] = m.vertices[i].edgeScale;
    glBindBuffer(GL_ARRAY_BUFFER, gm->edgeVbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(edgeScale.size() * sizeof(float)),
                 edgeScale.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(float), nullptr);

    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gm->ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(m.indices.size() * sizeof(std::uint32_t)),
                 m.indices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);

    gm->textures.resize(m.textures.size());
    gm->textureAlpha.resize(m.textures.size());
    for (std::size_t i = 0; i < m.textures.size(); ++i) {
        bool alpha = false;
        gm->textures[i] = LoadTexture(m.textures[i], false, &alpha);
        gm->textureAlpha[i] = alpha;
    }
    gm->materialTextures.resize(m.materials.size());
    for (std::size_t i = 0; i < m.materials.size(); ++i) {
        const Material& mat = m.materials[i];
        GpuModel::MaterialTextures& t = gm->materialTextures[i];
        t.texture = MaterialTexture(*gm, mat.texture);
        if (mat.sphereMode == SphereMode::Multiply || mat.sphereMode == SphereMode::Add) {
            const int idx = mat.sphereTexture;
            if (idx >= 0 && static_cast<std::size_t>(idx) < m.textures.size())
                t.sphere = LoadTexture(m.textures[static_cast<std::size_t>(idx)], true, nullptr);
        }
        if (mat.sharedToon)
            t.toon = SharedToon(mat.toon);
        else if (mat.toon >= 0 && static_cast<std::size_t>(mat.toon) < m.textures.size())
            t.toon = LoadTexture(m.textures[static_cast<std::size_t>(mat.toon)], true, nullptr);
    }
    gm->scratch.resize(m.vertices.size() * 8);
    auto& ref = *gm;
    models_[&instance] = std::move(gm);
    return ref;
}

void Renderer::ReleaseModel(const ModelInstance* instance) {
    models_.erase(instance); // its buffers and VAO go with it
}

glm::mat4 Renderer::ViewMatrix(const ViewCamera& cam) {
    // MMD view: translate(-target), rotate Y, X, Z, then step back along Z.
    glm::mat4 v(1);
    v = glm::translate(v, glm::vec3(0, 0, -cam.distance));
    v = glm::rotate(v, cam.rotation.z, glm::vec3(0, 0, 1));
    v = glm::rotate(v, cam.rotation.x, glm::vec3(1, 0, 0));
    v = glm::rotate(v, cam.rotation.y, glm::vec3(0, 1, 0));
    v = glm::translate(v, -cam.target);
    return v;
}

glm::mat4 Renderer::ProjectionMatrix(const ViewCamera& cam, float aspect) {
    return glm::perspectiveLH_NO(glm::radians(std::clamp(cam.fov, 1.0f, 170.0f)), aspect, 0.5f,
                                 10000.0f);
}

void Renderer::BeginFrame(int x, int y, int width, int height, const ViewCamera& cam,
                          const RenderOptions& options) {
    options_ = options;
    ++frameId_;
    shadowMapValid_ = false;
    viewportX_ = x;
    viewportY_ = y;
    viewport_ = glm::vec2(std::max(width, 1), std::max(height, 1));
    glViewport(x, y, width, height);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x, y, width, height);
    glDepthMask(GL_TRUE);
    glStencilMask(0xFF);
    glClearColor(options.background.r, options.background.g, options.background.b, 1.0f);
    glClearStencil(0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    view_ = ViewMatrix(cam);
    projection_ = ProjectionMatrix(cam, viewport_.x / viewport_.y);
    viewProjection_ = projection_ * view_;
    cameraPosition_ = glm::vec3(glm::inverse(view_)[3]);

    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glFrontFace(GL_CW); // Direct3D convention: clockwise front faces
    glEnable(GL_MULTISAMPLE);
}

void Renderer::EndFrame() {
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glDepthMask(GL_TRUE);
    glBindVertexArray(0);
    glUseProgram(0);
}

void Renderer::DrawGrid() {
    if (!options_.grid)
        return;
    glUseProgram(lineProgram_);
    glUniformMatrix4fv(U(lineProgram_, "uViewProj"), 1, GL_FALSE, glm::value_ptr(viewProjection_));
    glBindVertexArray(gridVao_);
    glDrawArrays(GL_LINES, 0, gridVertexCount_);
    glBindVertexArray(0);
}

GLuint Renderer::MaterialTexture(const GpuModel& gm, int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= gm.textures.size())
        return 0;
    return gm.textures[static_cast<std::size_t>(index)];
}

Renderer::GpuModel& Renderer::Upload(const ModelInstance& instance) {
    GpuModel& gm = Prepare(instance);
    if (gm.uploadedFrame == frameId_)
        return gm;
    gm.uploadedFrame = frameId_;
    const perf::Scope timer(perf::Section::Upload);
    if (!instance.SkinnedOnCpu() && skinProgram_) {
        SkinOnGpu(gm, instance);
        gm.drawVao = gm.gpuVao;
        return gm;
    }
    gm.drawVao = gm.vao;
    if (!instance.SkinnedOnCpu()) // no skinning shader, but the App asked for GPU skinning
        std::fprintf(stderr, "model skinned for the GPU without a skinning shader\n");
    const auto& pos = instance.Positions();
    const auto& nrm = instance.Normals();
    const auto& uv = instance.UVs();
    float* dst = gm.scratch.data();
    for (std::size_t i = 0; i < pos.size(); ++i, dst += 8) {
        dst[0] = pos[i].x;
        dst[1] = pos[i].y;
        dst[2] = pos[i].z;
        dst[3] = nrm[i].x;
        dst[4] = nrm[i].y;
        dst[5] = nrm[i].z;
        dst[6] = uv[i].x;
        dst[7] = uv[i].y;
    }
    glBindBuffer(GL_ARRAY_BUFFER, gm.vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(gm.scratch.size() * sizeof(float)),
                 gm.scratch.data(), GL_STREAM_DRAW);
    perf::FrameCounters().uploadBytes += static_cast<std::int64_t>(gm.scratch.size() * sizeof(float));
    return gm;
}

// Uploads the bone matrices (and changed morphed vertices), then skins every
// vertex into skinnedVbo with transform feedback.
void Renderer::SkinOnGpu(GpuModel& gm, const ModelInstance& instance) {
    const Model& m = instance.GetModel();
    const std::size_t vc = m.vertices.size();
    const auto& morphed = instance.MorphedPositions();
    const auto& morphedUV = instance.MorphedUVs();
    auto fillMorph = [&](std::size_t begin, std::size_t end) {
        gm.morphScratch.resize((end - begin) * 5);
        float* d = gm.morphScratch.data();
        for (std::size_t i = begin; i < end; ++i, d += 5) {
            d[0] = morphed[i].x;
            d[1] = morphed[i].y;
            d[2] = morphed[i].z;
            d[3] = morphedUV[i].x;
            d[4] = morphedUV[i].y;
        }
    };
    if (!gm.skinVao) {
        std::vector<SkinVertex> skin(vc);
        for (std::size_t i = 0; i < vc; ++i) {
            const Vertex& v = m.vertices[i];
            SkinVertex& s = skin[i];
            for (int k = 0; k < 3; ++k) {
                s.normal[k] = v.normal[k];
                s.sdefC[k] = v.sdefC[k];
                s.sdefR0[k] = v.sdefR0[k];
                s.sdefR1[k] = v.sdefR1[k];
            }
            for (int k = 0; k < 4; ++k) {
                s.weight[k] = v.weight[k];
                s.bone[k] = v.bone[k];
            }
            s.type = static_cast<std::int32_t>(v.skin);
        }
        gm.skinVbo = gl::Buffer::Create();
        glBindBuffer(GL_ARRAY_BUFFER, gm.skinVbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(skin.size() * sizeof(SkinVertex)), skin.data(),
                     GL_STATIC_DRAW);
        gm.morphVbo = gl::Buffer::Create();
        fillMorph(0, vc);
        glBindBuffer(GL_ARRAY_BUFFER, gm.morphVbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(gm.morphScratch.size() * sizeof(float)),
                     gm.morphScratch.data(), GL_DYNAMIC_DRAW);
        gm.morphVersion = instance.MorphVersion();
        gm.skinnedVbo = gl::Buffer::Create();
        glBindBuffer(GL_ARRAY_BUFFER, gm.skinnedVbo);
        glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vc * 6 * sizeof(float)), nullptr, GL_DYNAMIC_COPY);
        gm.boneBuffer = gl::Buffer::Create();
        gm.boneTexture = gl::Texture::Create();

        // skinning input
        gm.skinVao = gl::VertexArray::Create();
        glBindVertexArray(gm.skinVao);
        glBindBuffer(GL_ARRAY_BUFFER, gm.morphVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(float), nullptr);
        glBindBuffer(GL_ARRAY_BUFFER, gm.skinVbo);
        const auto at = [](std::size_t offset) { return reinterpret_cast<void*>(offset); };
        constexpr GLsizei stride = sizeof(SkinVertex);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, stride, at(offsetof(SkinVertex, normal)));
        glEnableVertexAttribArray(4);
        glVertexAttribIPointer(4, 4, GL_INT, stride, at(offsetof(SkinVertex, bone)));
        glEnableVertexAttribArray(5);
        glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride, at(offsetof(SkinVertex, weight)));
        glEnableVertexAttribArray(6);
        glVertexAttribPointer(6, 3, GL_FLOAT, GL_FALSE, stride, at(offsetof(SkinVertex, sdefC)));
        glEnableVertexAttribArray(7);
        glVertexAttribPointer(7, 3, GL_FLOAT, GL_FALSE, stride, at(offsetof(SkinVertex, sdefR0)));
        glEnableVertexAttribArray(8);
        glVertexAttribPointer(8, 3, GL_FLOAT, GL_FALSE, stride, at(offsetof(SkinVertex, sdefR1)));
        glEnableVertexAttribArray(9);
        glVertexAttribIPointer(9, 1, GL_INT, stride, at(offsetof(SkinVertex, type)));

        // drawing: skinned position / normal, morphed UV, edge scale
        gm.gpuVao = gl::VertexArray::Create();
        glBindVertexArray(gm.gpuVao);
        glBindBuffer(GL_ARRAY_BUFFER, gm.skinnedVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), at(3 * sizeof(float)));
        glBindBuffer(GL_ARRAY_BUFFER, gm.morphVbo);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(float), at(3 * sizeof(float)));
        glBindBuffer(GL_ARRAY_BUFFER, gm.edgeVbo);
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(float), nullptr);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gm.ebo);
        glBindVertexArray(0);
        perf::FrameCounters().uploadBytes +=
            static_cast<std::int64_t>(skin.size() * sizeof(SkinVertex) + gm.morphScratch.size() * sizeof(float));
    } else if (gm.morphVersion != instance.MorphVersion()) {
        gm.morphVersion = instance.MorphVersion();
        const std::size_t begin = instance.MorphBegin(), end = instance.MorphEnd();
        if (begin < end) {
            fillMorph(begin, end);
            glBindBuffer(GL_ARRAY_BUFFER, gm.morphVbo);
            glBufferSubData(GL_ARRAY_BUFFER, static_cast<GLintptr>(begin * 5 * sizeof(float)),
                            static_cast<GLsizeiptr>(gm.morphScratch.size() * sizeof(float)), gm.morphScratch.data());
            perf::FrameCounters().uploadBytes += static_cast<std::int64_t>(gm.morphScratch.size() * sizeof(float));
        }
    }

    // bone matrices -> texture buffer (orphaned every frame)
    const auto& bones = instance.SkinMatrices();
    const GLsizeiptr boneBytes = static_cast<GLsizeiptr>(std::max<std::size_t>(bones.size(), 1) * sizeof(glm::mat4));
    glBindBuffer(GL_TEXTURE_BUFFER, gm.boneBuffer);
    glBufferData(GL_TEXTURE_BUFFER, boneBytes, nullptr, GL_STREAM_DRAW);
    if (!bones.empty())
        glBufferSubData(GL_TEXTURE_BUFFER, 0, static_cast<GLsizeiptr>(bones.size() * sizeof(glm::mat4)), bones.data());
    glBindBuffer(GL_TEXTURE_BUFFER, 0);
    perf::FrameCounters().uploadBytes += boneBytes;
    glActiveTexture(GL_TEXTURE0 + kBoneTextureUnit);
    glBindTexture(GL_TEXTURE_BUFFER, gm.boneTexture);
    glTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, gm.boneBuffer);

    glUseProgram(skinProgram_);
    glBindVertexArray(gm.skinVao);
    glEnable(GL_RASTERIZER_DISCARD);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, gm.skinnedVbo);
    glBeginTransformFeedback(GL_POINTS);
    glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(vc));
    glEndTransformFeedback();
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    glDisable(GL_RASTERIZER_DISCARD);
    glBindVertexArray(0);
    glBindTexture(GL_TEXTURE_BUFFER, 0);
    glActiveTexture(GL_TEXTURE0);
    ++perf::FrameCounters().drawCalls;
}

void Renderer::RenderShadowMap(const std::vector<const ModelInstance*>& models,
                               const std::vector<AccessoryDraw>& accessories) {
    shadowMapValid_ = false;
    if (!options_.selfShadow || models.empty())
        return;
    const int wantSize = std::clamp(options_.shadowMapSize, 256, 8192);
    if (wantSize != shadowMapSize_)
        CreateShadowMap(wantSize);
    if (!shadowMapFbo_)
        return;
    for (const ModelInstance* inst : models)
        Upload(*inst); // vertex upload is timed on its own
    const perf::Scope timer(perf::Section::Shadow);
    ++perf::FrameCounters().shadowPasses;
    // Fit an orthographic light frustum around every model.
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const ModelInstance* inst : models) {
        lo = glm::min(lo, inst->BoundsMin());
        hi = glm::max(hi, inst->BoundsMax());
    }
    if (lo.x > hi.x)
        return;
    const glm::vec3 center = (lo + hi) * 0.5f;
    const float radius = std::max(glm::length(hi - lo) * 0.5f, 1.0f);
    const glm::vec3 dir = glm::normalize(options_.lightDirection);
    const glm::vec3 up = std::fabs(dir.y) > 0.99f ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    const glm::mat4 lightView = glm::lookAt(center - dir * radius * 2.0f, center, up);
    const glm::mat4 lightProj = glm::ortho(-radius, radius, -radius, radius, radius * 0.5f, radius * 3.5f);
    lightViewProj_ = lightProj * lightView;

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);
    glBindFramebuffer(GL_FRAMEBUFFER, shadowMapFbo_);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, shadowMapSize_, shadowMapSize_);
    glDepthMask(GL_TRUE);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glEnable(GL_POLYGON_OFFSET_FILL);
    glPolygonOffset(1.5f, 2.0f);
    glUseProgram(depthProgram_);
    glUniformMatrix4fv(U(depthProgram_, "uViewProj"), 1, GL_FALSE, glm::value_ptr(lightViewProj_));
    glUniform1i(U(depthProgram_, "uTexture"), 0);
    const GLint uUseTexture = U(depthProgram_, "uUseTexture");
    const GLint uAlpha = U(depthProgram_, "uAlpha");
    glActiveTexture(GL_TEXTURE0);
    for (const ModelInstance* inst : models) {
        GpuModel& gm = Upload(*inst);
        const Model& m = inst->GetModel();
        const auto& states = inst->Materials();
        glBindVertexArray(gm.drawVao);
        std::size_t offset = 0;
        for (std::size_t i = 0; i < m.materials.size(); ++i) {
            const Material& mat = m.materials[i];
            const std::size_t first = offset;
            offset += mat.indexCount;
            if (!(mat.flags & kMatSelfShadowMap) || mat.indexCount == 0 || states[i].diffuse.a < 0.98f)
                continue;
            const GLuint tex = gm.materialTextures[i].texture;
            glBindTexture(GL_TEXTURE_2D, tex ? tex : whiteTexture_);
            glUniform1i(uUseTexture, tex ? 1 : 0);
            glUniform1f(uAlpha, states[i].diffuse.a);
            DrawElements(mat.indexCount, first);
        }
    }
    // accessories with shadow on (MikuMikuDance skips additive ones and
    // materials of alpha 0.98)
    for (const AccessoryDraw& d : accessories) {
        const Accessory& a = *d.accessory;
        if (!a.shadow || a.additive)
            continue;
        GpuAccessory& ga = PrepareAccessory(a);
        // Culled against the light's box: what lies outside it would be
        // clipped anyway, so the map is the same.
        const glm::mat4 mvp = lightViewProj_ * d.world;
        if (!BoxInFrustum(mvp, a.mesh.boundsMin, a.mesh.boundsMax)) {
            ++perf::FrameCounters().culled;
            continue;
        }
        glUniformMatrix4fv(U(depthProgram_, "uViewProj"), 1, GL_FALSE, glm::value_ptr(mvp));
        glBindVertexArray(ga.vao);
        std::size_t offset = 0;
        for (std::size_t i = 0; i < a.mesh.materials.size(); ++i) {
            const std::size_t count = a.mesh.materialIndexCount[i];
            const std::size_t first = offset;
            offset += count;
            const float alpha = a.mesh.materials[i].diffuse.a;
            if (count == 0 || alpha == 0.98f)
                continue;
            const auto& [lo, hi] = ga.materialBounds[i];
            if (!BoxInFrustum(mvp, lo, hi)) {
                ++perf::FrameCounters().culled;
                continue;
            }
            const Accessory::TextureType type = a.materials[i].type;
            const GLuint tex = type == Accessory::Plain || type == Accessory::SubSphere ||
                                       type == Accessory::SubSphereAdd
                                   ? ga.materialTextures[i].texture
                                   : 0;
            glBindTexture(GL_TEXTURE_2D, tex ? tex : whiteTexture_);
            glUniform1i(uUseTexture, tex ? 1 : 0);
            glUniform1f(uAlpha, alpha * a.opacity);
            DrawElements(count, first);
        }
    }
    glDisable(GL_POLYGON_OFFSET_FILL);
    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));
    // back to the scene's state (see BeginFrame)
    glViewport(viewportX_, viewportY_, static_cast<GLsizei>(viewport_.x), static_cast<GLsizei>(viewport_.y));
    glEnable(GL_SCISSOR_TEST);
    glDepthFunc(GL_LEQUAL);
    glEnable(GL_BLEND);
    shadowMapValid_ = true;
}

void Renderer::DrawModel(const ModelInstance& instance) {
    const glm::vec3 lightDir = glm::normalize(options_.lightDirection);
    // frustum culling on the skinned bounds (model, then its ground shadow)
    const glm::vec3 lo = instance.BoundsMin(), hi = instance.BoundsMax();
    if (lo.x > hi.x)
        return;
    const bool shadowOn = options_.groundShadow && std::fabs(lightDir.y) > 1e-3f;
    const glm::mat4 shadow = shadowOn ? GroundShadowMatrix(lightDir) : glm::mat4(1);
    const bool modelVisible = BoxInFrustum(viewProjection_, lo, hi, 0.05f);
    const bool shadowVisible = shadowOn && BoxInFrustum(viewProjection_ * shadow, lo, hi);
    if (!modelVisible && !shadowVisible) {
        ++perf::FrameCounters().culled;
        return;
    }

    GpuModel& gm = Upload(instance);
    const perf::Scope timer(perf::Section::Draw);
    const Model& m = instance.GetModel();
    glBindVertexArray(gm.drawVao);

    const auto& states = instance.Materials();

    // ---- ground shadow (stencil keeps overlapping parts from darkening) --
    if (shadowVisible) {
        glUseProgram(shadowProgram_);
        glUniformMatrix4fv(U(shadowProgram_, "uViewProj"), 1, GL_FALSE,
                           glm::value_ptr(viewProjection_));
        glUniformMatrix4fv(U(shadowProgram_, "uShadow"), 1, GL_FALSE, glm::value_ptr(shadow));
        glUniform4f(U(shadowProgram_, "uColor"), 0.0f, 0.0f, 0.0f, 0.35f);
        glDisable(GL_CULL_FACE);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_EQUAL, 0, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
        glDepthMask(GL_FALSE);
        std::size_t offset = 0;
        for (std::size_t i = 0; i < m.materials.size(); ++i) {
            const Material& mat = m.materials[i];
            if ((mat.flags & kMatGroundShadow) && states[i].diffuse.a > 0.0f && mat.indexCount)
                DrawElements(mat.indexCount, offset);
            offset += mat.indexCount;
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_STENCIL_TEST);
    }

    if (!modelVisible) {
        ++perf::FrameCounters().culled;
        glBindVertexArray(0);
        return;
    }

    // ---- model ------------------------------------------------------------
    glUseProgram(modelProgram_);
    const ModelUniforms& u = mu_;
    glUniformMatrix4fv(u.viewProj, 1, GL_FALSE, glm::value_ptr(viewProjection_));
    glUniformMatrix4fv(u.view, 1, GL_FALSE, glm::value_ptr(view_));
    glUniform3fv(u.lightColor, 1, glm::value_ptr(options_.lightColor));
    glUniform3fv(u.lightDir, 1, glm::value_ptr(lightDir));
    glUniform3fv(u.cameraPos, 1, glm::value_ptr(cameraPosition_));
    glUniform1i(u.texture, 0);
    glUniform1i(u.sphere, 1);
    glUniform1i(u.toon, 2);
    glUniform1i(u.shadowMap, 3);
    glUniformMatrix4fv(u.lightViewProj, 1, GL_FALSE, glm::value_ptr(lightViewProj_));
    glUniform1f(u.shadowTexel, 1.0f / static_cast<float>(std::max(shadowMapSize_, 1)));
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, shadowMapTex_);

    std::size_t offset = 0;
    for (std::size_t i = 0; i < m.materials.size(); ++i) {
        const Material& mat = m.materials[i];
        const MaterialState& s = states[i];
        const std::size_t first = offset;
        offset += mat.indexCount;
        if (mat.indexCount == 0 || s.diffuse.a <= 0.0f)
            continue;

        if (mat.flags & kMatDoubleSided) {
            glDisable(GL_CULL_FACE);
        } else {
            glEnable(GL_CULL_FACE);
            glCullFace(GL_BACK);
        }
        glUniform4fv(u.diffuse, 1, glm::value_ptr(s.diffuse));
        glUniform3fv(u.ambient, 1, glm::value_ptr(s.ambient));
        glUniform3fv(u.specular, 1, glm::value_ptr(s.specular));
        glUniform1f(u.specularPower, s.specularPower);
        glUniform4fv(u.texMul, 1, glm::value_ptr(s.textureMul));
        glUniform4fv(u.texAdd, 1, glm::value_ptr(s.textureAdd));
        glUniform4fv(u.sphMul, 1, glm::value_ptr(s.sphereMul));
        glUniform4fv(u.sphAdd, 1, glm::value_ptr(s.sphereAdd));
        glUniform4fv(u.toonMul, 1, glm::value_ptr(s.toonMul));
        glUniform4fv(u.toonAdd, 1, glm::value_ptr(s.toonAdd));
        glUniform1i(u.receiveShadow, shadowMapValid_ && (mat.flags & kMatSelfShadow) ? 1 : 0);

        const GpuModel::MaterialTextures& t = gm.materialTextures[i];
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, t.texture ? t.texture : whiteTexture_);
        glUniform1i(u.useTexture, t.texture ? 1 : 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, t.sphere ? t.sphere : whiteTexture_);
        glUniform1i(u.sphereMode, t.sphere ? static_cast<int>(mat.sphereMode) : 0);
        glActiveTexture(GL_TEXTURE2);
        glBindTexture(GL_TEXTURE_2D, t.toon ? t.toon : whiteTexture_);
        glUniform1i(u.useToon, t.toon ? 1 : 0);

        DrawElements(mat.indexCount, first);
    }
    glActiveTexture(GL_TEXTURE0);

    // ---- edges: expanded back faces ----------------------------------------
    if (options_.edges && options_.edgeScale > 0.0f) {
        glUseProgram(edgeProgram_);
        glUniformMatrix4fv(U(edgeProgram_, "uViewProj"), 1, GL_FALSE,
                           glm::value_ptr(viewProjection_));
        // edge widths are in displayed pixels: undo the render scale
        const glm::vec2 displayed = viewport_ / std::max(options_.pixelScale, 0.01f);
        glUniform2fv(U(edgeProgram_, "uViewport"), 1, glm::value_ptr(displayed));
        const GLint uEdgeSize = U(edgeProgram_, "uEdgeSize");
        const GLint uColor = U(edgeProgram_, "uColor");
        glEnable(GL_CULL_FACE);
        glCullFace(GL_FRONT);
        offset = 0;
        for (std::size_t i = 0; i < m.materials.size(); ++i) {
            const Material& mat = m.materials[i];
            const MaterialState& s = states[i];
            const std::size_t first = offset;
            offset += mat.indexCount;
            if (!(mat.flags & kMatEdge) || s.edgeSize <= 0.0f || s.edgeColor.a <= 0.0f ||
                s.diffuse.a <= 0.0f || mat.indexCount == 0)
                continue;
            glUniform1f(uEdgeSize, s.edgeSize * options_.edgeScale);
            glUniform4fv(uColor, 1, glm::value_ptr(s.edgeColor));
            DrawElements(mat.indexCount, first);
        }
        glCullFace(GL_BACK);
    }
    glBindVertexArray(0);
}

// ---- accessories ------------------------------------------------------------

Renderer::GpuAccessory& Renderer::PrepareAccessory(const Accessory& a) {
    auto it = accessories_.find(&a);
    if (it != accessories_.end())
        return *it->second;
    const XMesh& m = a.mesh;
    auto ga = std::make_unique<GpuAccessory>();
    ga->vao = gl::VertexArray::Create();
    ga->vbo = gl::Buffer::Create();
    ga->ebo = gl::Buffer::Create();
    std::vector<float> data(m.positions.size() * 8);
    for (std::size_t i = 0; i < m.positions.size(); ++i) {
        float* d = &data[i * 8];
        d[0] = m.positions[i].x;
        d[1] = m.positions[i].y;
        d[2] = m.positions[i].z;
        d[3] = m.normals[i].x;
        d[4] = m.normals[i].y;
        d[5] = m.normals[i].z;
        d[6] = m.uvs[i].x;
        d[7] = m.uvs[i].y;
    }
    glBindVertexArray(ga->vao);
    glBindBuffer(GL_ARRAY_BUFFER, ga->vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(data.size() * sizeof(float)), data.data(),
                 GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                          reinterpret_cast<void*>(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float),
                          reinterpret_cast<void*>(6 * sizeof(float)));
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ga->ebo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(m.indices.size() * sizeof(std::uint32_t)),
                 m.indices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    perf::FrameCounters().uploadBytes +=
        static_cast<std::int64_t>(data.size() * sizeof(float) + m.indices.size() * sizeof(std::uint32_t));

    // per-material bounds for frustum culling
    ga->materialBounds.assign(m.materials.size(), {glm::vec3(1e30f), glm::vec3(-1e30f)});
    {
        std::size_t offset = 0;
        for (std::size_t i = 0; i < m.materials.size(); ++i) {
            auto& [lo, hi] = ga->materialBounds[i];
            for (std::size_t k = 0; k < m.materialIndexCount[i]; ++k) {
                const glm::vec3& p = m.positions[m.indices[offset + k]];
                lo = glm::min(lo, p);
                hi = glm::max(hi, p);
            }
            offset += m.materialIndexCount[i];
        }
    }

    ga->materialTextures.resize(a.materials.size());
    for (std::size_t i = 0; i < a.materials.size(); ++i) {
        const Accessory::MaterialInfo& info = a.materials[i];
        GpuAccessory::MaterialTextures& t = ga->materialTextures[i];
        const bool sphereOnly = info.type == Accessory::Sphere || info.type == Accessory::SphereAdd;
        t.texture = LoadTexture(info.texture, sphereOnly, nullptr);
        if (info.type == Accessory::SubSphere || info.type == Accessory::SubSphereAdd)
            t.sphere = LoadTexture(info.sphere, true, nullptr);
    }
    auto& ref = *ga;
    accessories_[&a] = std::move(ga);
    return ref;
}

void Renderer::ReleaseAccessory(const Accessory* accessory) { accessories_.erase(accessory); }

void Renderer::DrawAccessoryGroundShadow(const AccessoryDraw& d, const glm::mat4& shadow) {
    const Accessory& a = *d.accessory;
    GpuAccessory& ga = PrepareAccessory(a);
    const glm::mat4 mvp = viewProjection_ * shadow * d.world;
    if (!BoxInFrustum(mvp, a.mesh.boundsMin, a.mesh.boundsMax)) {
        ++perf::FrameCounters().culled;
        return;
    }
    glUniformMatrix4fv(U(shadowProgram_, "uShadow"), 1, GL_FALSE, glm::value_ptr(shadow * d.world));
    glBindVertexArray(ga.vao);
    std::size_t offset = 0;
    for (std::size_t i = 0; i < a.mesh.materials.size(); ++i) {
        const std::size_t count = a.mesh.materialIndexCount[i];
        const auto& [lo, hi] = ga.materialBounds[i];
        if (count && a.mesh.materials[i].diffuse.a > 0.0f) {
            if (BoxInFrustum(mvp, lo, hi))
                DrawElements(count, offset);
            else
                ++perf::FrameCounters().culled;
        }
        offset += count;
    }
}

void Renderer::DrawAccessory(const AccessoryDraw& d) {
    const Accessory& a = *d.accessory;
    GpuAccessory& ga = PrepareAccessory(a);
    const glm::mat4 mvp = viewProjection_ * d.world;
    if (!BoxInFrustum(mvp, a.mesh.boundsMin, a.mesh.boundsMax)) {
        ++perf::FrameCounters().culled;
        return;
    }
    const AccessoryUniforms& u = au_;
    const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(d.world)));
    glUniformMatrix4fv(u.world, 1, GL_FALSE, glm::value_ptr(d.world));
    glUniformMatrix3fv(u.normalMatrix, 1, GL_FALSE, glm::value_ptr(normalMatrix));
    glUniform1f(u.opacity, a.opacity);
    glUniform1i(u.receiveShadow, shadowMapValid_ && a.shadow ? 1 : 0);
    if (a.additive)
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glBindVertexArray(ga.vao);
    std::size_t offset = 0;
    for (std::size_t i = 0; i < a.mesh.materials.size(); ++i) {
        const XMaterial& mat = a.mesh.materials[i];
        const std::size_t count = a.mesh.materialIndexCount[i];
        const std::size_t first = offset;
        offset += count;
        if (count == 0)
            continue;
        const auto& [lo, hi] = ga.materialBounds[i];
        if (!BoxInFrustum(mvp, lo, hi)) {
            ++perf::FrameCounters().culled;
            continue;
        }
        glUniform4f(u.diffuse, mat.diffuse.r * 0.1f, mat.diffuse.g * 0.1f, mat.diffuse.b * 0.1f, mat.diffuse.a);
        glUniform3fv(u.ambient, 1, glm::value_ptr(glm::vec3(mat.diffuse)));
        glUniform3fv(u.emissive, 1, glm::value_ptr(mat.emissive));
        glUniform3fv(u.specular, 1, glm::value_ptr(mat.specular * 0.1f));
        glUniform1f(u.power, mat.power);
        const Accessory::TextureType type = a.materials[i].type;
        const GpuAccessory::MaterialTextures& t = ga.materialTextures[i];
        glUniform1i(u.type, static_cast<int>(type));
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, t.texture ? t.texture : whiteTexture_);
        glUniform1i(u.useTexture, t.texture ? 1 : 0);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, t.sphere ? t.sphere : whiteTexture_);
        glUniform1i(u.useSphere, t.sphere ? 1 : 0);
        DrawElements(count, first);
    }
    glActiveTexture(GL_TEXTURE0);
    if (a.additive)
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
}

void Renderer::DrawAccessories(const std::vector<AccessoryDraw>& accessories) {
    if (accessories.empty())
        return;
    const perf::Scope timer(perf::Section::Draw);
    const glm::vec3 lightDir = glm::normalize(options_.lightDirection);
    const glm::vec3 light = options_.lightColor;

    glUseProgram(accessoryProgram_);
    const AccessoryUniforms& u = au_;
    glUniformMatrix4fv(u.viewProj, 1, GL_FALSE, glm::value_ptr(viewProjection_));
    glUniformMatrix3fv(u.viewRot, 1, GL_FALSE, glm::value_ptr(glm::mat3(view_)));
    glUniform3fv(u.cameraPos, 1, glm::value_ptr(cameraPosition_));
    glUniform3fv(u.lightDir, 1, glm::value_ptr(lightDir));
    glUniform3fv(u.lightAmbient, 1, glm::value_ptr(light - glm::vec3(0.3f)));
    glUniform3f(u.lightDiffuse, 10.0f, 10.0f, 10.0f);
    glUniform3fv(u.lightSpecular, 1, glm::value_ptr(light));
    glUniform1i(u.texture, 0);
    glUniform1i(u.sphere, 1);
    glUniform1i(u.shadowMap, 3);
    glUniformMatrix4fv(u.lightViewProj, 1, GL_FALSE, glm::value_ptr(lightViewProj_));
    glUniform1f(u.shadowTexel, 1.0f / static_cast<float>(std::max(shadowMapSize_, 1)));
    glActiveTexture(GL_TEXTURE3);
    glBindTexture(GL_TEXTURE_2D, shadowMapTex_);
    glActiveTexture(GL_TEXTURE0);
    glEnable(GL_CULL_FACE); // D3DCULL_CCW: back faces
    glCullFace(GL_BACK);
    for (const AccessoryDraw& d : accessories)
        DrawAccessory(d);

    // ground shadows of the accessories with shadow on
    if (options_.groundShadow && std::fabs(lightDir.y) > 1e-3f) {
        const glm::mat4 shadow = GroundShadowMatrix(lightDir);
        glUseProgram(shadowProgram_);
        glUniformMatrix4fv(U(shadowProgram_, "uViewProj"), 1, GL_FALSE, glm::value_ptr(viewProjection_));
        glUniform4f(U(shadowProgram_, "uColor"), 0.0f, 0.0f, 0.0f, 0.35f);
        glDisable(GL_CULL_FACE);
        glEnable(GL_STENCIL_TEST);
        glStencilFunc(GL_EQUAL, 0, 0xFF);
        glStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
        glDepthMask(GL_FALSE);
        for (const AccessoryDraw& d : accessories) {
            if (d.accessory->shadow)
                DrawAccessoryGroundShadow(d, shadow);
        }
        glDepthMask(GL_TRUE);
        glDisable(GL_STENCIL_TEST);
    }
    glDisable(GL_CULL_FACE);
    glBindVertexArray(0);
}

} // namespace mds
