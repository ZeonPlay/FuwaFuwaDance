#include "xfile.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <map>
#include <stdexcept>
#include <unordered_map>

#include <glm/gtc/type_ptr.hpp>

#include "fs.hpp"

namespace mds {
namespace {

// ---- lexer -----------------------------------------------------------------

enum class Tok { End, Name, String, Number, Open, Close, Guid, Template };

struct Token {
    Tok kind = Tok::End;
    double number = 0;
    std::string text;
};

class Lexer {
public:
    Lexer(const char* data, std::size_t size, bool binary, bool doubles)
        : p_(data), end_(data + size), binary_(binary), doubles_(doubles) {}

    Token Next() { return binary_ ? NextBinary() : NextText(); }

private:
    static bool NameChar(char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
               c == '-' || c == '.' || static_cast<unsigned char>(c) >= 0x80;
    }

    Token NextText() {
        for (;;) {
            while (p_ < end_ && (*p_ == ' ' || *p_ == '\t' || *p_ == '\r' || *p_ == '\n' || *p_ == ',' ||
                                 *p_ == ';'))
                ++p_;
            if (p_ >= end_)
                return {};
            if (*p_ == '#' || (*p_ == '/' && p_ + 1 < end_ && p_[1] == '/')) {
                while (p_ < end_ && *p_ != '\n')
                    ++p_;
                continue;
            }
            break;
        }
        const char c = *p_;
        Token t;
        if (c == '{') {
            ++p_;
            t.kind = Tok::Open;
            return t;
        }
        if (c == '}') {
            ++p_;
            t.kind = Tok::Close;
            return t;
        }
        if (c == '<') {
            while (p_ < end_ && *p_ != '>')
                ++p_;
            if (p_ < end_)
                ++p_;
            t.kind = Tok::Guid;
            return t;
        }
        if (c == '"') {
            const char* s = ++p_;
            while (p_ < end_ && *p_ != '"')
                ++p_;
            t.kind = Tok::String;
            t.text.assign(s, static_cast<std::size_t>(p_ - s));
            if (p_ < end_)
                ++p_;
            return t;
        }
        if ((c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.') {
            const char* s = p_;
            const char* q = p_;
            while (q < end_ && ((*q >= '0' && *q <= '9') || *q == '-' || *q == '+' || *q == '.' || *q == 'e' ||
                                *q == 'E'))
                ++q;
            // "1.#QNAN0" and friends, or a name starting with a digit
            if (q < end_ && NameChar(*q) && *q != '-' && *q != '.') {
                while (q < end_ && (NameChar(*q) || *q == '#'))
                    ++q;
                p_ = q;
                double v = 0;
                const char* numStart = *s == '+' ? s + 1 : s;
                const auto r = std::from_chars(numStart, q, v);
                if (r.ec == std::errc() && (r.ptr[0] == '#')) {
                    t.kind = Tok::Number; // 1.#IND / 1.#INF: MSVC wrote a broken float
                    t.number = 0;
                    return t;
                }
                t.kind = Tok::Name;
                t.text.assign(s, static_cast<std::size_t>(q - s));
                return t;
            }
            p_ = q;
            const char* numStart = *s == '+' ? s + 1 : s;
            double v = 0;
            std::from_chars(numStart, q, v);
            t.kind = Tok::Number;
            t.number = v;
            return t;
        }
        if (NameChar(c)) {
            const char* s = p_;
            while (p_ < end_ && NameChar(*p_))
                ++p_;
            t.text.assign(s, static_cast<std::size_t>(p_ - s));
            t.kind = t.text == "template" ? Tok::Template : Tok::Name;
            return t;
        }
        ++p_; // stray punctuation: '(', ')', '[', ']', ...
        return NextText();
    }

    template <typename T> T Read() {
        if (static_cast<std::size_t>(end_ - p_) < sizeof(T))
            throw std::runtime_error("x file is truncated");
        T v;
        std::memcpy(&v, p_, sizeof(T));
        p_ += sizeof(T);
        return v;
    }

    Token NextBinary() {
        Token t;
        if (listLeft_ > 0) {
            --listLeft_;
            t.kind = Tok::Number;
            if (listFloat_)
                t.number = doubles_ ? Read<double>() : Read<float>();
            else
                t.number = Read<std::uint32_t>();
            return t;
        }
        for (;;) {
            if (end_ - p_ < 2)
                return t;
            const auto id = Read<std::uint16_t>();
            switch (id) {
            case 1: { // name
                const auto n = Read<std::uint32_t>();
                if (static_cast<std::size_t>(end_ - p_) < n)
                    throw std::runtime_error("x file is truncated");
                t.kind = Tok::Name;
                t.text.assign(p_, n);
                p_ += n;
                return t;
            }
            case 2: { // string + terminator token
                const auto n = Read<std::uint32_t>();
                if (static_cast<std::size_t>(end_ - p_) < n + 2)
                    throw std::runtime_error("x file is truncated");
                t.kind = Tok::String;
                t.text.assign(p_, n);
                while (!t.text.empty() && t.text.back() == '\0')
                    t.text.pop_back();
                p_ += n;
                p_ += 2;
                return t;
            }
            case 3:
                t.kind = Tok::Number;
                t.number = Read<std::uint32_t>();
                return t;
            case 5:
                if (end_ - p_ < 16)
                    throw std::runtime_error("x file is truncated");
                p_ += 16;
                t.kind = Tok::Guid;
                return t;
            case 6:
            case 7:
                listLeft_ = Read<std::uint32_t>();
                listFloat_ = id == 7;
                if (listLeft_ == 0)
                    continue;
                return NextBinary();
            case 10:
                t.kind = Tok::Open;
                return t;
            case 11:
                t.kind = Tok::Close;
                return t;
            case 31:
                t.kind = Tok::Template;
                return t;
            default:
                if ((id >= 12 && id <= 20) || (id >= 40 && id <= 53))
                    continue; // punctuation and template keywords
                throw std::runtime_error("x file: unknown binary token " + std::to_string(id));
            }
        }
    }

    const char* p_;
    const char* end_;
    bool binary_, doubles_;
    std::uint32_t listLeft_ = 0;
    bool listFloat_ = false;
};

// ---- tree ------------------------------------------------------------------

struct XNode {
    std::string type, name;
    bool reference = false;
    std::vector<double> nums;
    std::vector<std::string> strings;
    std::vector<XNode> children;
};

class Parser {
public:
    explicit Parser(Lexer& lexer) : lex_(lexer) {}

    std::vector<XNode> ParseFile() {
        std::vector<XNode> top;
        for (;;) {
            Token t = lex_.Next();
            if (t.kind == Tok::End)
                return top;
            if (t.kind == Tok::Template) {
                SkipTemplate();
            } else if (t.kind == Tok::Name) {
                top.push_back(ParseObject(std::move(t.text)));
            } else if (t.kind == Tok::Open) {
                SkipBlock(); // a stray reference at the top level
            }
        }
    }

private:
    void SkipBlock() { // after '{'
        int depth = 1;
        while (depth > 0) {
            const Token t = lex_.Next();
            if (t.kind == Tok::End)
                throw std::runtime_error("x file: unexpected end of file");
            if (t.kind == Tok::Open)
                ++depth;
            else if (t.kind == Tok::Close)
                --depth;
        }
    }

    void SkipTemplate() {
        for (;;) {
            const Token t = lex_.Next();
            if (t.kind == Tok::End)
                throw std::runtime_error("x file: unexpected end of file");
            if (t.kind == Tok::Open) {
                SkipBlock();
                return;
            }
        }
    }

    XNode ParseObject(std::string type) { // after the type name
        if (++depth_ > 64)
            throw std::runtime_error("x file: objects nested too deeply");
        XNode node;
        node.type = std::move(type);
        Token t = lex_.Next();
        if (t.kind == Tok::Name) {
            node.name = std::move(t.text);
            t = lex_.Next();
        }
        if (t.kind != Tok::Open)
            throw std::runtime_error("x file: '{' expected after " + node.type);
        for (;;) {
            t = lex_.Next();
            switch (t.kind) {
            case Tok::End:
                throw std::runtime_error("x file: unexpected end of file in " + node.type);
            case Tok::Close:
                --depth_;
                return node;
            case Tok::Number:
                node.nums.push_back(t.number);
                break;
            case Tok::String:
                node.strings.push_back(std::move(t.text));
                break;
            case Tok::Guid:
                break;
            case Tok::Template:
                SkipTemplate();
                break;
            case Tok::Name:
                node.children.push_back(ParseObject(std::move(t.text)));
                break;
            case Tok::Open: { // { reference }
                XNode ref;
                ref.reference = true;
                for (;;) {
                    Token r = lex_.Next();
                    if (r.kind == Tok::Close)
                        break;
                    if (r.kind == Tok::End)
                        throw std::runtime_error("x file: unexpected end of file");
                    if (r.kind == Tok::Name && ref.name.empty())
                        ref.name = std::move(r.text);
                }
                node.children.push_back(std::move(ref));
                break;
            }
            }
        }
    }

    Lexer& lex_;
    int depth_ = 0;
};

// ---- mesh assembly ---------------------------------------------------------

class Numbers {
public:
    Numbers(const std::vector<double>& v, const std::string& what) : v_(v), what_(what) {}
    double Next() {
        if (i_ >= v_.size())
            throw std::runtime_error("x file: " + what_ + " has too few values");
        return v_[i_++];
    }
    std::uint32_t Count(std::size_t limit) {
        const double d = Next();
        if (!(d >= 0) || d > static_cast<double>(limit))
            throw std::runtime_error("x file: bad count in " + what_);
        return static_cast<std::uint32_t>(d);
    }
    float F() { return static_cast<float>(Next()); }

private:
    const std::vector<double>& v_;
    std::string what_;
    std::size_t i_ = 0;
};

constexpr std::size_t kMaxItems = 50'000'000;

struct Faces {
    std::vector<std::uint32_t> start, count, index;
};

Faces ReadFaces(Numbers& n, std::size_t vertexCount, const char* what) {
    Faces f;
    const std::uint32_t faceCount = n.Count(kMaxItems);
    f.start.reserve(faceCount);
    f.count.reserve(faceCount);
    for (std::uint32_t i = 0; i < faceCount; ++i) {
        const std::uint32_t k = n.Count(64);
        f.start.push_back(static_cast<std::uint32_t>(f.index.size()));
        f.count.push_back(k);
        for (std::uint32_t j = 0; j < k; ++j) {
            const std::uint32_t idx = n.Count(kMaxItems);
            if (idx >= vertexCount)
                throw std::runtime_error(std::string("x file: ") + what + " index out of range");
            f.index.push_back(idx);
        }
    }
    return f;
}

XMaterial ReadMaterial(const XNode& node) {
    Numbers n(node.nums, "Material");
    XMaterial m;
    m.diffuse = {n.F(), n.F(), n.F(), n.F()};
    m.power = n.F();
    m.specular = {n.F(), n.F(), n.F()};
    m.emissive = {n.F(), n.F(), n.F()};
    for (const XNode& c : node.children) {
        if (c.type == "TextureFilename" && !c.strings.empty()) {
            m.texture = c.strings[0];
            break;
        }
    }
    return m;
}

struct Builder {
    std::map<std::string, XMaterial> namedMaterials;
    struct Tri {
        std::uint32_t v[3];
        std::uint32_t material;
    };
    std::vector<Tri> tris;
    XMesh out;
    bool allNormals = true, allUVs = true;
    int meshes = 0;

    void AddMesh(const XNode& mesh, const glm::mat4& world) {
        ++meshes;
        Numbers n(mesh.nums, "Mesh");
        const std::uint32_t vertexCount = n.Count(kMaxItems);
        std::vector<glm::vec3> pos(vertexCount);
        for (auto& p : pos)
            p = {n.F(), n.F(), n.F()};
        const Faces faces = ReadFaces(n, vertexCount, "Mesh face");

        const XNode* normalsNode = nullptr;
        const XNode* uvNode = nullptr;
        const XNode* materialNode = nullptr;
        for (const XNode& c : mesh.children) {
            if (c.type == "MeshNormals")
                normalsNode = &c;
            else if (c.type == "MeshTextureCoords")
                uvNode = &c;
            else if (c.type == "MeshMaterialList")
                materialNode = &c;
        }

        std::vector<glm::vec3> normals;
        Faces normalFaces;
        if (normalsNode) {
            Numbers nn(normalsNode->nums, "MeshNormals");
            const std::uint32_t count = nn.Count(kMaxItems);
            normals.resize(count);
            for (auto& v : normals)
                v = {nn.F(), nn.F(), nn.F()};
            normalFaces = ReadFaces(nn, count, "MeshNormals face");
            if (normalFaces.count != faces.count)
                normalsNode = nullptr; // unusable: per-face layout does not match
        }
        allNormals = allNormals && normalsNode != nullptr;

        std::vector<glm::vec2> uvs;
        if (uvNode) {
            Numbers nu(uvNode->nums, "MeshTextureCoords");
            const std::uint32_t count = nu.Count(kMaxItems);
            if (count == vertexCount) {
                uvs.resize(count);
                for (auto& v : uvs)
                    v = {nu.F(), nu.F()};
            } else {
                uvNode = nullptr;
            }
        }
        allUVs = allUVs && uvNode != nullptr;

        // materials of this mesh -> global material ids
        std::vector<std::uint32_t> faceMaterial(faces.count.size(), 0);
        std::vector<std::uint32_t> globalId;
        if (materialNode) {
            Numbers nm(materialNode->nums, "MeshMaterialList");
            const std::uint32_t matCount = nm.Count(1'000'000);
            const std::uint32_t idxCount = nm.Count(kMaxItems);
            std::uint32_t last = 0;
            for (std::size_t f = 0; f < faceMaterial.size(); ++f) {
                if (f < idxCount)
                    last = nm.Count(kMaxItems);
                faceMaterial[f] = last;
            }
            for (const XNode& c : materialNode->children) {
                if (c.reference) {
                    auto it = namedMaterials.find(c.name);
                    globalId.push_back(static_cast<std::uint32_t>(out.materials.size()));
                    out.materials.push_back(it != namedMaterials.end() ? it->second : XMaterial{});
                } else if (c.type == "Material") {
                    globalId.push_back(static_cast<std::uint32_t>(out.materials.size()));
                    out.materials.push_back(ReadMaterial(c));
                }
            }
            (void)matCount;
        }
        if (globalId.empty()) {
            XMaterial def;
            def.diffuse = glm::vec4(0.5f, 0.5f, 0.5f, 1.0f); // what D3DX gives a mesh without materials
            globalId.push_back(static_cast<std::uint32_t>(out.materials.size()));
            out.materials.push_back(def);
        }

        const glm::mat3 normalMatrix = glm::transpose(glm::inverse(glm::mat3(world)));
        std::unordered_map<std::uint64_t, std::uint32_t> remap;
        remap.reserve(vertexCount * 2);
        auto vertex = [&](std::uint32_t p, std::uint32_t nIdx) {
            const std::uint64_t key = (static_cast<std::uint64_t>(p) << 32) | nIdx;
            auto [it, inserted] = remap.try_emplace(key, static_cast<std::uint32_t>(out.positions.size()));
            if (inserted) {
                out.positions.push_back(glm::vec3(world * glm::vec4(pos[p], 1.0f)));
                glm::vec3 nv(0);
                if (normalsNode && nIdx < normals.size()) {
                    nv = normalMatrix * normals[nIdx];
                    const float len = glm::length(nv);
                    nv = len > 0 ? nv / len : glm::vec3(0);
                }
                out.normals.push_back(nv);
                out.uvs.push_back(uvNode ? uvs[p] : glm::vec2(0));
            }
            return it->second;
        };
        for (std::size_t f = 0; f < faces.count.size(); ++f) {
            const std::uint32_t k = faces.count[f];
            if (k < 3)
                continue;
            const std::uint32_t* pi = &faces.index[faces.start[f]];
            const std::uint32_t* ni = normalsNode ? &normalFaces.index[normalFaces.start[f]] : nullptr;
            std::uint32_t mat = faceMaterial[f];
            if (mat >= globalId.size())
                mat = 0;
            const std::uint32_t v0 = vertex(pi[0], ni ? ni[0] : 0xFFFFFFFFu);
            for (std::uint32_t j = 1; j + 1 < k; ++j) { // fan, like D3DX
                Tri t;
                t.v[0] = v0;
                t.v[1] = vertex(pi[j], ni ? ni[j] : 0xFFFFFFFFu);
                t.v[2] = vertex(pi[j + 1], ni ? ni[j + 1] : 0xFFFFFFFFu);
                t.material = globalId[mat];
                tris.push_back(t);
            }
        }
    }

    void Walk(const XNode& node, const glm::mat4& parent) {
        if (node.type == "Mesh") {
            AddMesh(node, parent);
            return;
        }
        if (node.type != "Frame")
            return;
        glm::mat4 local(1);
        for (const XNode& c : node.children) {
            if (c.type == "FrameTransformMatrix" && c.nums.size() >= 16) {
                float m[16];
                for (int i = 0; i < 16; ++i)
                    m[i] = static_cast<float>(c.nums[static_cast<std::size_t>(i)]);
                // D3D row-vector matrix read column-major = its column-vector form
                local = glm::make_mat4(m);
            }
        }
        const glm::mat4 world = parent * local;
        for (const XNode& c : node.children)
            Walk(c, world);
    }
};

// D3DXComputeNormals: per vertex, face normals weighted by the corner angle.
void ComputeNormals(XMesh& m) {
    std::vector<glm::vec3> acc(m.positions.size(), glm::vec3(0));
    for (std::size_t i = 0; i + 2 < m.indices.size(); i += 3) {
        const std::uint32_t idx[3] = {m.indices[i], m.indices[i + 1], m.indices[i + 2]};
        const glm::vec3 a = m.positions[idx[0]], b = m.positions[idx[1]], c = m.positions[idx[2]];
        glm::vec3 n = glm::cross(b - a, c - a); // left-handed, clockwise front faces
        const float len = glm::length(n);
        if (len <= 0)
            continue;
        n /= len;
        const glm::vec3 p[3] = {a, b, c};
        for (int k = 0; k < 3; ++k) {
            const glm::vec3 e1 = p[(k + 1) % 3] - p[k], e2 = p[(k + 2) % 3] - p[k];
            const float l1 = glm::length(e1), l2 = glm::length(e2);
            if (l1 <= 0 || l2 <= 0)
                continue;
            const float angle = std::acos(std::clamp(glm::dot(e1, e2) / (l1 * l2), -1.0f, 1.0f));
            acc[idx[k]] += n * angle;
        }
    }
    for (std::size_t i = 0; i < acc.size(); ++i) {
        const float len = glm::length(acc[i]);
        m.normals[i] = len > 0 ? acc[i] / len : glm::vec3(0);
    }
}

} // namespace

XMesh LoadXFile(const std::string& path) {
    const std::vector<char> data = ReadFile(path);
    if (data.size() < 16 || std::memcmp(data.data(), "xof ", 4) != 0)
        throw std::runtime_error("not a DirectX .x file");
    const std::string format(data.data() + 8, 4);
    const std::string floatSize(data.data() + 12, 4);
    if (format == "tzip" || format == "bzip")
        throw std::runtime_error("compressed .x files are not supported yet");
    if (format != "txt " && format != "bin ")
        throw std::runtime_error("unknown .x format '" + format + "'");
    Lexer lexer(data.data() + 16, data.size() - 16, format == "bin ", floatSize == "0064");
    Parser parser(lexer);
    const std::vector<XNode> top = parser.ParseFile();

    Builder b;
    for (const XNode& n : top) {
        if (n.type == "Material" && !n.name.empty())
            b.namedMaterials[n.name] = ReadMaterial(n);
    }
    for (const XNode& n : top)
        b.Walk(n, glm::mat4(1));
    if (b.meshes == 0 || b.tris.empty())
        throw std::runtime_error("the .x file has no mesh");

    XMesh& m = b.out;
    // one subset per material, faces in file order inside each subset
    m.materialIndexCount.assign(m.materials.size(), 0);
    for (const auto& t : b.tris)
        m.materialIndexCount[t.material] += 3;
    std::vector<std::size_t> cursor(m.materials.size(), 0);
    std::size_t sum = 0;
    for (std::size_t i = 0; i < cursor.size(); ++i) {
        cursor[i] = sum;
        sum += m.materialIndexCount[i];
    }
    m.indices.resize(sum);
    for (const auto& t : b.tris) {
        std::size_t& c = cursor[t.material];
        m.indices[c++] = t.v[0];
        m.indices[c++] = t.v[1];
        m.indices[c++] = t.v[2];
    }
    m.fileHadNormals = b.allNormals;
    m.fileHadUVs = b.allUVs;
    // MikuMikuDance clones every mesh that is not position+normal+uv and runs
    // D3DXComputeNormals on the clone, even when the file had normals.
    if (!m.fileHadNormals || !m.fileHadUVs)
        ComputeNormals(m);
    m.boundsMin = glm::vec3(1e30f);
    m.boundsMax = glm::vec3(-1e30f);
    for (const glm::vec3& p : m.positions) {
        m.boundsMin = glm::min(m.boundsMin, p);
        m.boundsMax = glm::max(m.boundsMax, p);
    }
    return m;
}

} // namespace mds
