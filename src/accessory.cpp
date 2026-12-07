#include "accessory.hpp"

#include <cstdio>
#include <sstream>
#include <stdexcept>

#include <glm/gtc/matrix_transform.hpp>

#include "animation.hpp"
#include "fs.hpp"
#include "text.hpp"

namespace mds {
namespace {

std::string TexturePath(const std::string& dir, std::string name) {
    // texture names are CP932; "a\\b.png" may be written with escaped backslashes
    for (std::size_t i; (i = name.find("\\\\")) != std::string::npos;)
        name.erase(i, 1);
    const std::string utf8 = SjisToUtf8(name.data(), name.size());
    std::string resolved = ResolvePath(dir, utf8);
    if (resolved.empty())
        std::fprintf(stderr, "accessory texture not found: %s\n", utf8.c_str());
    return resolved;
}

bool Contains(const std::string& s, const char* what) { return s.find(what) != std::string::npos; }

// upstream MikuDanceStudio src/render/accessory.cpp LoadAccessoryObject: texture types.
void ResolveMaterials(Accessory& a) {
    const std::string dir = DirectoryOf(a.path);
    a.materials.resize(a.mesh.materials.size());
    for (std::size_t i = 0; i < a.mesh.materials.size(); ++i) {
        const std::string& tex = a.mesh.materials[i].texture;
        Accessory::MaterialInfo& info = a.materials[i];
        if (tex.empty())
            continue;
        const std::size_t star = tex.find('*');
        if (star != std::string::npos) {
            const std::string first = tex.substr(0, star), second = tex.substr(star + 1);
            info.texture = TexturePath(dir, first);
            info.type = Contains(second, ".sph")   ? Accessory::SubSphere
                        : Contains(second, ".spa") ? Accessory::SubSphereAdd
                                                   : Accessory::Plain;
            info.sphere = TexturePath(dir, second);
        } else {
            info.type = Contains(tex, "screen.bmp") ? Accessory::Screen
                        : Contains(tex, ".sph")     ? Accessory::Sphere
                        : Contains(tex, ".spa")     ? Accessory::SphereAdd
                                                    : Accessory::Plain;
            if (info.type != Accessory::Screen)
                info.texture = TexturePath(dir, tex);
        }
    }
}

std::string TrimLine(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t'))
        s.pop_back();
    return s;
}

} // namespace

Accessory LoadAccessory(const std::string& path) {
    Accessory a;
    a.path = path;
    a.name = FileNameOf(path);
    if (LowerExtension(path) == ".vac") {
        // line 1: name, line 2: .x file, scale, "x,y,z" position, "x,y,z"
        // rotation (radians), parent bone line, then 0 = shadow on.
        const std::vector<char> data = ReadFile(path);
        std::istringstream in(std::string(data.begin(), data.end()));
        std::string line, xfile;
        std::getline(in, line);
        std::getline(in, xfile);
        xfile = TrimLine(xfile);
        const std::string xUtf8 = SjisToUtf8(xfile.data(), xfile.size());
        const std::string resolved = ResolvePath(DirectoryOf(path), xUtf8);
        if (resolved.empty())
            throw std::runtime_error("cannot find the .x file " + xUtf8);
        a.path = resolved;
        a.name = FileNameOf(resolved);
        char comma;
        in >> a.scale;
        in >> a.position.x >> comma >> a.position.y >> comma >> a.position.z;
        in >> a.rotation.x >> comma >> a.rotation.y >> comma >> a.rotation.z;
        std::getline(in, line);
        std::getline(in, line);
        int shadowDisabled = 0;
        if (in >> shadowDisabled)
            a.shadow = shadowDisabled == 0;
        if (!(a.scale > 0))
            a.scale = 1.0f;
    }
    a.mesh = LoadXFile(a.path);
    ResolveMaterials(a);
    return a;
}

Accessory::Key CurrentAccessoryKey(const Accessory& a, std::uint32_t frame) {
    Accessory::Key k;
    k.frame = frame;
    k.visible = a.visible;
    k.shadow = a.shadow;
    k.parentModel = a.parentModel;
    k.parentBone = a.parentBone;
    k.position = a.position;
    k.rotation = a.rotation;
    k.scale = a.scale;
    k.opacity = a.opacity;
    return k;
}

namespace {

void SetPlacement(Accessory& a, const Accessory::Key& k) {
    a.visible = k.visible;
    a.shadow = k.shadow;
    a.parentModel = k.parentModel;
    a.parentBone = k.parentBone;
    a.position = k.position;
    a.rotation = k.rotation;
    a.scale = k.scale;
    a.opacity = k.opacity;
}

} // namespace

bool SamePlacement(const Accessory::Key& x, const Accessory::Key& y) {
    return x.visible == y.visible && x.shadow == y.shadow && x.parentModel == y.parentModel &&
           x.parentBone == y.parentBone && x.position == y.position && x.rotation == y.rotation &&
           x.scale == y.scale && x.opacity == y.opacity;
}

AccessoryState SaveAccessoryState(const Accessory& a) {
    AccessoryState s;
    s.keys = a.keys;
    s.placement = CurrentAccessoryKey(a, 0);
    s.additive = a.additive;
    s.edited = a.edited;
    s.appliedFrame = a.appliedFrame;
    return s;
}

void RestoreAccessoryState(Accessory& a, const AccessoryState& s) {
    a.keys = s.keys;
    SetPlacement(a, s.placement);
    a.additive = s.additive;
    a.edited = s.edited;
    // Restored at another frame: the keys are applied again on the next draw.
    a.appliedFrame = s.appliedFrame;
}

void RevertAccessoryEdit(Accessory& a) {
    a.edited = false;
    if (a.keys.size() >= 2)
        a.appliedFrame = -1;
    else if (a.keys.size() == 1)
        SetPlacement(a, a.keys.front());
}

bool AccessoryHasKeyAt(const Accessory& a, std::uint32_t frame) {
    for (const Accessory::Key& k : a.keys)
        if (k.frame == frame)
            return true;
    return false;
}

void RegisterAccessoryKey(Accessory& a, std::uint32_t frame) {
    if (a.keys.empty() && frame != 0)
        a.keys.push_back(CurrentAccessoryKey(a, 0));
    const Accessory::Key key = CurrentAccessoryKey(a, frame);
    auto it = a.keys.begin();
    while (it != a.keys.end() && it->frame < frame)
        ++it;
    if (it != a.keys.end() && it->frame == frame)
        *it = key;
    else
        a.keys.insert(it, key);
    a.edited = false;
    a.appliedFrame = frame;
}

bool DeleteAccessoryKey(Accessory& a, std::uint32_t frame) {
    if (frame == 0)
        return false;
    for (auto it = a.keys.begin(); it != a.keys.end(); ++it) {
        if (it->frame == frame) {
            a.keys.erase(it);
            a.edited = false;
            a.appliedFrame = -1;
            return true;
        }
    }
    return false;
}

// upstream MikuDanceStudio src/app/timeline_advance.cpp, accessory tracks.
void ApplyAccessoryKeys(Accessory& a, double frame) {
    if (a.keys.size() < 2 || frame == a.appliedFrame)
        return;
    a.appliedFrame = frame;
    a.edited = false;
    const auto discrete = [&a](const Accessory::Key& k) {
        a.visible = k.visible;
        a.shadow = k.shadow;
        a.parentModel = k.parentModel;
        a.parentBone = k.parentBone;
        a.rotation = k.rotation;
        a.position = k.position;
    };
    std::size_t i = 0;
    while (i + 1 < a.keys.size() && static_cast<double>(a.keys[i].frame) < frame)
        ++i;
    const Accessory::Key& cur = a.keys[i];
    if (static_cast<double>(cur.frame) <= frame || i == 0) {
        discrete(cur); // exact hit, past the last key, or before the first
        a.scale = cur.scale;
        a.opacity = cur.opacity;
        return;
    }
    const Accessory::Key& prev = a.keys[i - 1];
    const float t = static_cast<float>((frame - prev.frame) / static_cast<double>(cur.frame - prev.frame));
    a.scale = prev.scale + t * (cur.scale - prev.scale);
    a.opacity = prev.opacity + t * (cur.opacity - prev.opacity);
    discrete(prev);
}

// AccessoryPlacement: S(scale*10) Rz Rx Ry T(pos) in D3D's row-vector order,
// then (if attached) the bone's rest offset and skinning matrix, which
// together are the bone's global transform.
glm::mat4 AccessoryWorld(const Accessory& a, const ModelInstance* parent) {
    glm::mat4 m(1);
    m = glm::translate(m, a.position);
    m = glm::rotate(m, a.rotation.y, glm::vec3(0, 1, 0));
    m = glm::rotate(m, a.rotation.x, glm::vec3(1, 0, 0));
    m = glm::rotate(m, a.rotation.z, glm::vec3(0, 0, 1));
    m = glm::scale(m, glm::vec3(a.scale * 10.0f));
    const std::size_t bone = static_cast<std::size_t>(a.parentBone > 0 ? a.parentBone : 0);
    if (parent && bone < parent->Nodes().size())
        m = parent->Nodes()[bone].global * m;
    return m;
}

} // namespace mds
