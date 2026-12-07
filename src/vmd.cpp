#include "vmd.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

#include "fs.hpp"
#include "text.hpp"

namespace mds {

float Bezier::Evaluate(float t) const {
    if (t <= 0.0f)
        return 0.0f;
    if (t >= 1.0f)
        return 1.0f;
    if (IsLinear())
        return t;
    const float ax = x1 / 127.0f, ay = y1 / 127.0f, bx = x2 / 127.0f, by = y2 / 127.0f;
    // Invert x(u) = t by bisection, then evaluate y(u).
    auto curve = [](float u, float p1, float p2) {
        const float iu = 1.0f - u;
        return 3.0f * iu * iu * u * p1 + 3.0f * iu * u * u * p2 + u * u * u;
    };
    float lo = 0.0f, hi = 1.0f, u = 0.5f;
    for (int i = 0; i < 24; ++i) {
        u = 0.5f * (lo + hi);
        const float x = curve(u, ax, bx);
        if (std::fabs(x - t) < 1e-6f)
            break;
        if (x < t)
            lo = u;
        else
            hi = u;
    }
    return curve(u, ay, by);
}

namespace {

Bezier BoneCurve(const std::uint8_t* ip, int channel) {
    // VMD bone interpolation: 64 bytes, the first 16 hold x1[4], y1[4],
    // x2[4], y2[4] for the channels X, Y, Z, rotation.
    return Bezier{ip[channel], ip[4 + channel], ip[8 + channel], ip[12 + channel]};
}

Bezier CameraCurve(const std::uint8_t* ip, int channel) {
    // VMD camera interpolation: 6 channels x {x1, x2, y1, y2}.
    const std::uint8_t* c = ip + channel * 4;
    return Bezier{c[0], c[2], c[1], c[3]};
}

template <typename K> void SortKeys(std::vector<K>& keys) {
    std::stable_sort(keys.begin(), keys.end(),
                     [](const K& a, const K& b) { return a.frame < b.frame; });
}

// Index of the last key with frame <= f (or 0).
template <typename K> std::size_t FindKey(const std::vector<K>& keys, float f) {
    auto it = std::upper_bound(keys.begin(), keys.end(), f,
                               [](float v, const K& k) { return v < static_cast<float>(k.frame); });
    if (it == keys.begin())
        return 0;
    return static_cast<std::size_t>(it - keys.begin()) - 1;
}

} // namespace

void Motion::Merge(Motion&& other) {
    for (auto& [name, keys] : other.bones) {
        auto& dst = bones[name];
        dst.insert(dst.end(), keys.begin(), keys.end());
        SortKeys(dst);
    }
    for (auto& [name, keys] : other.morphs) {
        auto& dst = morphs[name];
        dst.insert(dst.end(), keys.begin(), keys.end());
        SortKeys(dst);
    }
    if (!other.camera.empty()) {
        camera.insert(camera.end(), other.camera.begin(), other.camera.end());
        SortKeys(camera);
    }
    if (!other.ik.empty()) {
        ik.insert(ik.end(), other.ik.begin(), other.ik.end());
        SortKeys(ik);
    }
    lastFrame = std::max(lastFrame, other.lastFrame);
}

Motion LoadVMD(const std::string& path) {
    const std::vector<char> data = ReadFile(path);
    BinaryReader r(data.data(), data.size());
    const char* header = r.Take(30);
    if (std::strncmp(header, "Vocaloid Motion Data", 20) != 0)
        throw std::runtime_error("not a VMD file");
    const bool v2 = std::strncmp(header, "Vocaloid Motion Data 0002", 25) == 0;
    r.Skip(v2 ? 20 : 10); // model name

    Motion m;
    m.path = path;
    auto bump = [&m](std::uint32_t f) { m.lastFrame = std::max(m.lastFrame, f); };

    const std::uint32_t boneCount = r.U32();
    for (std::uint32_t i = 0; i < boneCount; ++i) {
        const std::string name = FixedSjis(r.Take(15), 15);
        BoneKey k;
        k.frame = r.U32();
        k.translate = r.Vec3();
        const glm::vec4 q = r.Vec4();
        k.rotate = glm::normalize(glm::quat(q.w, q.x, q.y, q.z));
        const auto* ip = reinterpret_cast<const std::uint8_t*>(r.Take(64));
        k.tx = BoneCurve(ip, 0);
        k.ty = BoneCurve(ip, 1);
        k.tz = BoneCurve(ip, 2);
        k.rot = BoneCurve(ip, 3);
        m.bones[name].push_back(k);
        bump(k.frame);
    }

    if (r.Remaining() >= 4) {
        const std::uint32_t morphCount = r.U32();
        for (std::uint32_t i = 0; i < morphCount; ++i) {
            const std::string name = FixedSjis(r.Take(15), 15);
            MorphKey k;
            k.frame = r.U32();
            k.weight = r.F32();
            m.morphs[name].push_back(k);
            bump(k.frame);
        }
    }

    if (r.Remaining() >= 4) {
        const std::uint32_t cameraCount = r.U32();
        for (std::uint32_t i = 0; i < cameraCount; ++i) {
            CameraKey k;
            k.frame = r.U32();
            k.distance = r.F32();
            k.target = r.Vec3();
            k.rotation = r.Vec3();
            const auto* ip = reinterpret_cast<const std::uint8_t*>(r.Take(24));
            k.x = CameraCurve(ip, 0);
            k.y = CameraCurve(ip, 1);
            k.z = CameraCurve(ip, 2);
            k.rot = CameraCurve(ip, 3);
            k.dist = CameraCurve(ip, 4);
            k.view = CameraCurve(ip, 5);
            k.fov = static_cast<float>(r.U32());
            k.orthographic = r.U8() != 0;
            m.camera.push_back(k);
            bump(k.frame);
        }
    }

    // light (28 bytes each) and self shadow (9 bytes each) are skipped
    if (r.Remaining() >= 4) {
        const std::uint32_t n = r.U32();
        r.Skip(static_cast<std::size_t>(n) * 28);
    }
    if (r.Remaining() >= 4) {
        const std::uint32_t n = r.U32();
        r.Skip(static_cast<std::size_t>(n) * 9);
    }
    if (r.Remaining() >= 4) {
        const std::uint32_t n = r.U32();
        for (std::uint32_t i = 0; i < n; ++i) {
            IkKey k;
            k.frame = r.U32();
            r.U8(); // model visible
            const std::uint32_t count = r.U32();
            for (std::uint32_t c = 0; c < count; ++c) {
                const std::string name = FixedSjis(r.Take(20), 20);
                k.enabled[name] = r.U8() != 0;
            }
            m.ik.push_back(std::move(k));
        }
    }

    for (auto& [name, keys] : m.bones)
        SortKeys(keys);
    for (auto& [name, keys] : m.morphs)
        SortKeys(keys);
    SortKeys(m.camera);
    SortKeys(m.ik);
    return m;
}

BonePose SampleBone(const std::vector<BoneKey>& keys, float frame) {
    if (keys.empty())
        return {};
    const std::size_t i = FindKey(keys, frame);
    const BoneKey& a = keys[i];
    if (i + 1 >= keys.size() || frame <= static_cast<float>(a.frame))
        return {a.translate, a.rotate};
    const BoneKey& b = keys[i + 1];
    const float t = (frame - static_cast<float>(a.frame)) /
                    static_cast<float>(b.frame - a.frame);
    BonePose p;
    p.translate.x = glm::mix(a.translate.x, b.translate.x, b.tx.Evaluate(t));
    p.translate.y = glm::mix(a.translate.y, b.translate.y, b.ty.Evaluate(t));
    p.translate.z = glm::mix(a.translate.z, b.translate.z, b.tz.Evaluate(t));
    p.rotate = glm::slerp(a.rotate, b.rotate, b.rot.Evaluate(t));
    return p;
}

float SampleMorph(const std::vector<MorphKey>& keys, float frame) {
    if (keys.empty())
        return 0.0f;
    const std::size_t i = FindKey(keys, frame);
    const MorphKey& a = keys[i];
    if (i + 1 >= keys.size() || frame <= static_cast<float>(a.frame))
        return a.weight;
    const MorphKey& b = keys[i + 1];
    const float t = (frame - static_cast<float>(a.frame)) /
                    static_cast<float>(b.frame - a.frame);
    return glm::mix(a.weight, b.weight, t);
}

CameraKey SampleCamera(const std::vector<CameraKey>& keys, float frame) {
    if (keys.empty())
        return {};
    const std::size_t i = FindKey(keys, frame);
    const CameraKey& a = keys[i];
    if (i + 1 >= keys.size() || frame <= static_cast<float>(a.frame))
        return a;
    const CameraKey& b = keys[i + 1];
    // MMD treats adjacent camera keys as a cut: hold the earlier key.
    if (b.frame - a.frame <= 1)
        return a;
    const float t = (frame - static_cast<float>(a.frame)) /
                    static_cast<float>(b.frame - a.frame);
    CameraKey c = a;
    c.target.x = glm::mix(a.target.x, b.target.x, b.x.Evaluate(t));
    c.target.y = glm::mix(a.target.y, b.target.y, b.y.Evaluate(t));
    c.target.z = glm::mix(a.target.z, b.target.z, b.z.Evaluate(t));
    c.rotation = glm::mix(a.rotation, b.rotation, b.rot.Evaluate(t));
    c.distance = glm::mix(a.distance, b.distance, b.dist.Evaluate(t));
    c.fov = glm::mix(a.fov, b.fov, b.view.Evaluate(t));
    return c;
}

bool SampleIk(const std::vector<IkKey>& keys, const std::string& name, float frame) {
    if (keys.empty())
        return true;
    const std::size_t i = FindKey(keys, frame);
    if (frame < static_cast<float>(keys[i].frame))
        return true;
    auto it = keys[i].enabled.find(name);
    return it == keys[i].enabled.end() ? true : it->second;
}

} // namespace mds

namespace mds {
namespace {

class Writer {
public:
    void Bytes(const void* p, std::size_t n) {
        const auto* b = static_cast<const char*>(p);
        data.insert(data.end(), b, b + n);
    }
    template <typename T> void Put(T v) { Bytes(&v, sizeof v); }
    void Fixed(const std::string& s, std::size_t n) {
        std::string f = s.substr(0, n);
        f.resize(n, '\0');
        Bytes(f.data(), n);
    }
    void Vec3(const glm::vec3& v) { Put(v.x); Put(v.y); Put(v.z); }
    std::vector<char> data;
};

} // namespace

void SaveVMD(const Motion& motion, const std::string& path, const std::string& modelName) {
    Writer w;
    w.Fixed("Vocaloid Motion Data 0002", 30);
    w.Fixed(modelName, 20);

    std::uint32_t boneKeys = 0;
    for (const auto& [name, keys] : motion.bones)
        boneKeys += static_cast<std::uint32_t>(keys.size());
    w.Put(boneKeys);
    for (const auto& [name, keys] : motion.bones) {
        for (const BoneKey& k : keys) {
            w.Fixed(name, 15);
            w.Put(k.frame);
            w.Vec3(k.translate);
            w.Put(k.rotate.x);
            w.Put(k.rotate.y);
            w.Put(k.rotate.z);
            w.Put(k.rotate.w);
            // First row: x1[X,Y,Z,R] y1[...] x2[...] y2[...]; the three
            // following rows are the same bytes shifted by one, as MMD writes.
            const Bezier* c[4] = {&k.tx, &k.ty, &k.tz, &k.rot};
            std::uint8_t row[16];
            for (int ch = 0; ch < 4; ++ch) {
                row[ch] = c[ch]->x1;
                row[4 + ch] = c[ch]->y1;
                row[8 + ch] = c[ch]->x2;
                row[12 + ch] = c[ch]->y2;
            }
            std::uint8_t full[64];
            for (int r = 0; r < 4; ++r) {
                for (int i = 0; i < 16; ++i) {
                    const int src = i + r;
                    full[r * 16 + i] = src < 16 ? row[src] : (src == 16 ? 1 : 0);
                }
            }
            w.Bytes(full, sizeof full);
        }
    }

    std::uint32_t morphKeys = 0;
    for (const auto& [name, keys] : motion.morphs)
        morphKeys += static_cast<std::uint32_t>(keys.size());
    w.Put(morphKeys);
    for (const auto& [name, keys] : motion.morphs) {
        for (const MorphKey& k : keys) {
            w.Fixed(name, 15);
            w.Put(k.frame);
            w.Put(k.weight);
        }
    }

    w.Put(static_cast<std::uint32_t>(motion.camera.size()));
    for (const CameraKey& k : motion.camera) {
        w.Put(k.frame);
        w.Put(k.distance);
        w.Vec3(k.target);
        w.Vec3(k.rotation);
        const Bezier* c[6] = {&k.x, &k.y, &k.z, &k.rot, &k.dist, &k.view};
        for (const Bezier* b : c) {
            const std::uint8_t bytes[4] = {b->x1, b->x2, b->y1, b->y2};
            w.Bytes(bytes, 4);
        }
        w.Put(static_cast<std::uint32_t>(k.fov + 0.5f));
        w.Put(static_cast<std::uint8_t>(k.orthographic ? 1 : 0));
    }
    w.Put(std::uint32_t{0}); // light
    w.Put(std::uint32_t{0}); // self shadow
    w.Put(std::uint32_t{0}); // IK / visibility

    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out)
        throw std::runtime_error("cannot write " + path);
    out.write(w.data.data(), static_cast<std::streamsize>(w.data.size()));
    if (!out)
        throw std::runtime_error("write failed: " + path);
}

} // namespace mds
