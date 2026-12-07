// Move-only owners for OpenGL objects.  Each deletes its object in the
// destructor, so they must die while the GL context is still current.
// They convert to GLuint implicitly to read like the raw name in GL calls;
// that copy does not own anything.
#pragma once

#include <epoxy/gl.h>

#include <utility>

namespace mds::gl {

template <typename Traits>
class Object {
public:
    Object() noexcept = default;
    explicit Object(GLuint id) noexcept : id_(id) {}
    ~Object() { reset(); }

    Object(Object&& o) noexcept : id_(o.release()) {}
    Object& operator=(Object&& o) noexcept {
        if (this != &o)
            reset(o.release());
        return *this;
    }
    Object(const Object&) = delete;
    Object& operator=(const Object&) = delete;

    // A new object (glGen* / glCreate*).
    static Object Create() { return Object(Traits::Create()); }

    GLuint get() const noexcept { return id_; }
    operator GLuint() const noexcept { return id_; }
    explicit operator bool() const noexcept { return id_ != 0; }
    GLuint release() noexcept { return std::exchange(id_, 0u); }
    void reset(GLuint id = 0) noexcept {
        const GLuint old = std::exchange(id_, id);
        if (old != 0)
            Traits::Destroy(old);
    }

private:
    GLuint id_ = 0;
};

struct BufferTraits {
    static GLuint Create() { GLuint id = 0; glGenBuffers(1, &id); return id; }
    static void Destroy(GLuint id) { glDeleteBuffers(1, &id); }
};
struct VertexArrayTraits {
    static GLuint Create() { GLuint id = 0; glGenVertexArrays(1, &id); return id; }
    static void Destroy(GLuint id) { glDeleteVertexArrays(1, &id); }
};
struct TextureTraits {
    static GLuint Create() { GLuint id = 0; glGenTextures(1, &id); return id; }
    static void Destroy(GLuint id) { glDeleteTextures(1, &id); }
};
struct FramebufferTraits {
    static GLuint Create() { GLuint id = 0; glGenFramebuffers(1, &id); return id; }
    static void Destroy(GLuint id) { glDeleteFramebuffers(1, &id); }
};
struct RenderbufferTraits {
    static GLuint Create() { GLuint id = 0; glGenRenderbuffers(1, &id); return id; }
    static void Destroy(GLuint id) { glDeleteRenderbuffers(1, &id); }
};
struct ProgramTraits {
    static GLuint Create() { return glCreateProgram(); }
    static void Destroy(GLuint id) { glDeleteProgram(id); }
};
struct QueryTraits {
    static GLuint Create() { GLuint id = 0; glGenQueries(1, &id); return id; }
    static void Destroy(GLuint id) { glDeleteQueries(1, &id); }
};
struct ShaderTraits { // created with a type: Shader(glCreateShader(type))
    static void Destroy(GLuint id) { glDeleteShader(id); }
};

using Buffer = Object<BufferTraits>;
using VertexArray = Object<VertexArrayTraits>;
using Texture = Object<TextureTraits>;
using Framebuffer = Object<FramebufferTraits>;
using Renderbuffer = Object<RenderbufferTraits>;
using Program = Object<ProgramTraits>;
using Shader = Object<ShaderTraits>;
using Query = Object<QueryTraits>;

} // namespace mds::gl
