// MikuMikuDance project (.pmm, "Polygon Movie maker 0002") loader.
//
// The record layout follows the reconstruction in src/io/pmm_load_v2.cpp
// and pmm_io_common.hpp.  Everything the player / editor understands is
// taken over (models with their bone, morph and IK keys, visibility, the
// camera track, accessories with their keys, the current frame and the
// music); lights, backgrounds and the many UI settings are parsed and skipped.
//
// Keys are stored per track as one initial key followed by a pool of
// sparse keys; each key carries previous/next pool indices, so a bone's
// keys are found by walking the chain from its initial key.
#include "pmm.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

#include "app.hpp"
#include "fs.hpp"
#include "text.hpp"

namespace mds {
namespace {

namespace fsys = std::filesystem;

std::string ShortString(BinaryReader& r) {
    const std::uint8_t len = r.U8();
    return std::string(r.Take(len), len);
}

std::string FixedString(BinaryReader& r, std::size_t n) {
    const char* p = r.Take(n);
    return std::string(p, strnlen(p, n));
}

Bezier Curve(std::uint8_t x1, std::uint8_t y1, std::uint8_t x2, std::uint8_t y2) {
    Bezier b;
    b.x1 = x1;
    b.y1 = y1;
    b.x2 = x2;
    b.y2 = y2;
    return b;
}

struct RawBoneKey {
    std::uint32_t frame, previous, next;
    BoneKey key;
};

RawBoneKey ReadBoneKey(BinaryReader& r) {
    RawBoneKey k{};
    k.frame = r.U32();
    k.previous = r.U32();
    k.next = r.U32();
    std::uint8_t ip[16];
    r.Read(ip, 16); // per channel X, Y, Z, R: x1, y1, x2, y2
    k.key.frame = k.frame;
    k.key.tx = Curve(ip[0], ip[1], ip[2], ip[3]);
    k.key.ty = Curve(ip[4], ip[5], ip[6], ip[7]);
    k.key.tz = Curve(ip[8], ip[9], ip[10], ip[11]);
    k.key.rot = Curve(ip[12], ip[13], ip[14], ip[15]);
    k.key.translate = r.Vec3();
    const glm::vec4 q = r.Vec4();
    const glm::quat rot(q.w, q.x, q.y, q.z);
    // normalize only real drift, so saving again gives the same bytes
    const float len = glm::length(q);
    k.key.rotate = len < 1e-6f ? glm::quat(1, 0, 0, 0) : std::fabs(len - 1.0f) > 1e-4f ? glm::normalize(rot) : rot;
    r.Skip(2); // selected, physics disabled
    return k;
}

struct RawMorphKey {
    std::uint32_t frame, previous, next;
    float weight;
};

RawMorphKey ReadMorphKey(BinaryReader& r) {
    RawMorphKey k{};
    k.frame = r.U32();
    k.previous = r.U32();
    k.next = r.U32();
    k.weight = r.F32();
    r.Skip(1);
    return k;
}

CameraKey ReadCameraKey(BinaryReader& r) {
    CameraKey k;
    k.frame = r.U32();
    r.Skip(8); // previous, next
    k.distance = r.F32();
    k.target = r.Vec3();
    k.rotation = r.Vec3();
    r.Skip(8); // parent model / bone
    std::uint8_t ip[24];
    r.Read(ip, 24); // per channel: x1, y1, x2, y2
    Bezier* c[6] = {&k.x, &k.y, &k.z, &k.rot, &k.dist, &k.view};
    for (int i = 0; i < 6; ++i)
        *c[i] = Curve(ip[i * 4], ip[i * 4 + 1], ip[i * 4 + 2], ip[i * 4 + 3]);
    k.orthographic = r.U8() != 1;
    std::uint32_t fovBits = r.U32();
    std::int32_t fovInt;
    std::memcpy(&fovInt, &fovBits, 4);
    float fovFloat;
    std::memcpy(&fovFloat, &fovBits, 4);
    k.fov = (fovInt > 0 && fovInt < 180) ? static_cast<float>(fovInt) : fovFloat;
    r.Skip(1); // selected
    return k;
}

// Collects keys from the "initial + count + (index, key)" layout.
template <typename Raw, typename ReadFn>
void ReadTrackPool(BinaryReader& r, int initialCount, std::unordered_map<std::uint32_t, Raw>& pool,
                   ReadFn read) {
    for (int i = 0; i < initialCount; ++i)
        pool[static_cast<std::uint32_t>(i)] = read(r);
    const std::int32_t count = r.I32();
    if (count < 0 || count > 10'000'000)
        throw std::runtime_error("corrupt key count");
    for (std::int32_t i = 0; i < count; ++i) {
        const std::uint32_t index = r.U32();
        pool[index] = read(r);
    }
}

// Walks the next-chain from `start`; returns the visited keys.
template <typename Raw>
std::vector<const Raw*> Chain(const std::unordered_map<std::uint32_t, Raw>& pool, std::uint32_t start) {
    std::vector<const Raw*> out;
    std::unordered_set<std::uint32_t> seen;
    std::uint32_t index = start;
    while (true) {
        auto it = pool.find(index);
        if (it == pool.end() || !seen.insert(index).second)
            break;
        out.push_back(&it->second);
        if (it->second.next == 0)
            break;
        index = it->second.next;
    }
    return out;
}

struct PmmModel {
    std::string name;     // UTF-8
    std::string path;     // as stored (UTF-8, Windows separators)
    Motion motion;
    bool visible = true;
};

void ReadDisplayKeys(BinaryReader& r, int ikCount, int selectorCount,
                     const std::vector<std::string>& ikNames, PmmModel& out) {
    std::map<std::uint32_t, IkKey> keys;
    bool firstVisible = true;
    auto readKey = [&](bool initial) {
        IkKey k;
        k.frame = r.U32();
        r.Skip(8);
        const bool visible = r.U8() == 1;
        for (int i = 0; i < ikCount; ++i) {
            const bool on = r.U8() == 1;
            if (static_cast<std::size_t>(i) < ikNames.size() && !ikNames[static_cast<std::size_t>(i)].empty())
                k.enabled[ikNames[static_cast<std::size_t>(i)]] = on;
        }
        r.Skip(static_cast<std::size_t>(selectorCount) * 8);
        r.Skip(1);
        if (initial)
            firstVisible = visible;
        keys[k.frame] = std::move(k);
    };
    readKey(true);
    const std::int32_t count = r.I32();
    if (count < 0 || count > 10'000'000)
        throw std::runtime_error("corrupt display key count");
    for (std::int32_t i = 0; i < count; ++i) {
        r.Skip(4);
        readKey(false);
    }
    out.visible = firstVisible;
    if (ikCount > 0) {
        for (auto& [frame, k] : keys)
            out.motion.ik.push_back(std::move(k));
    }
}

PmmModel ReadModel(BinaryReader& r) {
    PmmModel m;
    r.Skip(1); // slot
    { const std::string n = ShortString(r); m.name = SjisToUtf8(n.data(), n.size()); }
    ShortString(r); // English name
    { const std::string p = FixedString(r, 0x100); m.path = SjisToUtf8(p.data(), p.size()); }
    const int groupCount = r.U8();

    const std::int32_t boneCount = r.I32();
    if (boneCount < 0 || boneCount > 100000)
        throw std::runtime_error("corrupt bone count");
    std::vector<std::string> boneNames(static_cast<std::size_t>(boneCount));
    for (auto& n : boneNames)
        n = ShortString(r);
    const std::int32_t morphCount = r.I32();
    if (morphCount < 0 || morphCount > 100000)
        throw std::runtime_error("corrupt morph count");
    std::vector<std::string> morphNames(static_cast<std::size_t>(morphCount));
    for (auto& n : morphNames)
        n = ShortString(r);
    const std::int32_t ikCount = r.I32();
    if (ikCount < 0 || ikCount > 100000)
        throw std::runtime_error("corrupt IK count");
    std::vector<std::string> ikNames;
    for (std::int32_t i = 0; i < ikCount; ++i) {
        const std::int32_t bone = r.I32();
        ikNames.push_back(bone >= 0 && bone < boneCount ? boneNames[static_cast<std::size_t>(bone)].substr(0, 20) : "");
    }
    const std::int32_t selectorCount = r.I32();
    if (selectorCount < 0 || selectorCount > 100000)
        throw std::runtime_error("corrupt parent count");
    r.Skip(static_cast<std::size_t>(selectorCount) * 4);

    // UI state: display order, panel flag, selected bone, 4 selected morphs,
    // flag, per-group open flags, list scroll, last frame
    r.Skip(1 + 1 + 4 + 16 + 1 + static_cast<std::size_t>(groupCount) + 4 + 4);

    std::unordered_map<std::uint32_t, RawBoneKey> bonePool;
    ReadTrackPool(r, boneCount, bonePool, ReadBoneKey);
    std::unordered_map<std::uint32_t, RawMorphKey> morphPool;
    ReadTrackPool(r, morphCount, morphPool, ReadMorphKey);

    for (std::int32_t b = 0; b < boneCount; ++b) {
        auto chain = Chain(bonePool, static_cast<std::uint32_t>(b));
        // MikuMikuDance keeps a frame-0 key for every bone; an untouched one
        // is not a key the user made
        if (chain.empty() || (chain.size() == 1 && chain[0]->key.translate == glm::vec3(0) &&
                              chain[0]->key.rotate == glm::quat(1, 0, 0, 0)))
            continue;
        std::vector<BoneKey>& keys = m.motion.bones[boneNames[static_cast<std::size_t>(b)].substr(0, 15)];
        for (const RawBoneKey* k : chain)
            keys.push_back(k->key);
    }
    for (std::int32_t i = 0; i < morphCount; ++i) {
        auto chain = Chain(morphPool, static_cast<std::uint32_t>(i));
        if (chain.empty() || (chain.size() == 1 && chain[0]->weight == 0.0f))
            continue;
        std::vector<MorphKey>& keys = m.motion.morphs[morphNames[static_cast<std::size_t>(i)].substr(0, 15)];
        for (const RawMorphKey* k : chain) {
            MorphKey mk;
            mk.frame = k->frame;
            mk.weight = k->weight;
            keys.push_back(mk);
        }
    }

    ReadDisplayKeys(r, ikCount, selectorCount, ikNames, m);

    // current (unregistered) pose, morph values, IK and parent states
    r.Skip(static_cast<std::size_t>(boneCount) * (28 + 3));
    r.Skip(static_cast<std::size_t>(morphCount) * 4);
    r.Skip(static_cast<std::size_t>(ikCount));
    r.Skip(static_cast<std::size_t>(selectorCount) * 16);
    r.Skip(1 + 4 + 1 + 1); // blend, edge width, self shadow, calc order

    // tidy: sort, dedupe by frame, compute the last frame
    auto finish = [&m](auto& keys) {
        std::stable_sort(keys.begin(), keys.end(), [](const auto& a, const auto& b) { return a.frame < b.frame; });
        keys.erase(std::unique(keys.begin(), keys.end(),
                               [](const auto& a, const auto& b) { return a.frame == b.frame; }),
                   keys.end());
        if (!keys.empty())
            m.motion.lastFrame = std::max(m.motion.lastFrame, keys.back().frame);
    };
    for (auto& [name, keys] : m.motion.bones)
        finish(keys);
    for (auto& [name, keys] : m.motion.morphs)
        finish(keys);
    return m;
}

std::size_t LightKeySize() { return 12 + 12 + 12 + 1; }

// pmm_io_common.hpp ReadPmmAccessoryKey (frame / prev / next first).
struct PmmAccessoryKey {
    std::uint32_t frame, prev, next;
    Accessory::Key key;
};

void ReadAccessoryKeyBody(BinaryReader& r, Accessory::Key& k) {
    const std::uint8_t b = r.U8();
    k.visible = (b & 1) != 0;
    k.opacity = static_cast<float>(100 - (b >> 1)) / 100.0f;
    k.parentModel = r.I32();
    k.parentBone = r.I32();
    k.position = r.Vec3();
    k.rotation = r.Vec3();
    k.scale = r.F32();
    k.shadow = r.U8() == 1;
    r.Skip(1); // selected
}

PmmAccessoryKey ReadAccessoryKey(BinaryReader& r) {
    PmmAccessoryKey k;
    k.frame = r.U32();
    k.prev = r.U32();
    k.next = r.U32();
    k.key.frame = k.frame;
    ReadAccessoryKeyBody(r, k.key);
    return k;
}

// pmm_save.cpp ScaleQuirkByte: visibility in bit 0, (1 - opacity) * 200 above.
std::uint8_t OpacityByte(float opacity, bool visible) {
    const int v = static_cast<int>(static_cast<double>(opacity) * 100.0);
    auto b = static_cast<std::uint8_t>((-0x1C - v) * 2);
    return static_cast<std::uint8_t>(b + (visible ? 1 : 0));
}

struct PmmAccessory {
    std::string name, path;
    int order = 0;
    std::size_t fileIndex = 0; // position in the file (= in the UTF-8 trailer)
    Accessory placement;
    std::vector<Accessory::Key> keys;
};

void SkipSparseTrack(BinaryReader& r, std::size_t keySize) {
    r.Skip(keySize);
    const std::int32_t count = r.I32();
    if (count < 0 || count > 10'000'000)
        throw std::runtime_error("corrupt key count");
    r.Skip(static_cast<std::size_t>(count) * (4 + keySize));
}

// Finds a file referenced by a Windows path stored in the project: tries
// the path itself, then ever shorter tails of it against the project
// folder and its parents, then a search by file name.
std::string FindProjectFile(const std::string& stored, const std::string& projectDir) {
    if (stored.empty())
        return "";
    std::string p = stored;
    std::replace(p.begin(), p.end(), '\\', '/');
    std::error_code ec;
    if (fsys::is_regular_file(p, ec))
        return p;
    // Wine maps Z: to the Linux root
    if (p.size() > 3 && (p[0] == 'Z' || p[0] == 'z') && p[1] == ':' && p[2] == '/' &&
        fsys::is_regular_file(p.substr(2), ec))
        return p.substr(2);

    std::vector<std::string> parts;
    {
        std::size_t start = 0;
        while (start <= p.size()) {
            const std::size_t end = p.find('/', start);
            const std::string part = p.substr(start, end == std::string::npos ? std::string::npos : end - start);
            if (!part.empty() && !(part.size() == 2 && part[1] == ':'))
                parts.push_back(part);
            if (end == std::string::npos)
                break;
            start = end + 1;
        }
    }
    if (parts.empty())
        return "";

    std::vector<std::string> bases;
    fsys::path base = fsys::path(projectDir);
    for (int i = 0; i < 4 && !base.empty(); ++i) {
        bases.push_back(base.string());
        if (base == base.parent_path())
            break;
        base = base.parent_path();
    }
    for (std::size_t skip = 0; skip < parts.size(); ++skip) {
        std::string tail;
        for (std::size_t i = skip; i < parts.size(); ++i)
            tail += (tail.empty() ? "" : "/") + parts[i];
        for (const auto& b : bases) {
            const std::string found = ResolvePath(b, tail);
            if (!found.empty())
                return found;
        }
    }

    // search by name below the project's parent folder
    std::string wanted = parts.back();
    std::transform(wanted.begin(), wanted.end(), wanted.begin(), ::tolower);
    const fsys::path root = bases.size() > 1 ? fsys::path(bases[1]) : fsys::path(projectDir);
    int visited = 0;
    for (auto it = fsys::recursive_directory_iterator(root, fsys::directory_options::skip_permission_denied, ec);
         !ec && it != fsys::recursive_directory_iterator(); it.increment(ec)) {
        if (++visited > 200000)
            break;
        if (it.depth() > 6) {
            it.disable_recursion_pending();
            continue;
        }
        std::string name = it->path().filename().string();
        std::transform(name.begin(), name.end(), name.begin(), ::tolower);
        if (name == wanted && it->is_regular_file(ec))
            return it->path().string();
    }
    return "";
}

} // namespace

void LoadPMM(App& app, const std::string& path) {
    const std::vector<char> data = ReadFile(path);
    // UTF-8 paths this program appends after the MikuMikuDance data
    std::vector<std::string> utf8Models, utf8Accessories;
    std::string utf8Music;
    if (data.size() >= 12 && std::memcmp(data.data() + data.size() - 8, "MDSUTF8", 8) == 0) {
        std::uint32_t len;
        std::memcpy(&len, data.data() + data.size() - 12, 4);
        if (len <= data.size() - 12) {
            const std::string text(data.data() + data.size() - 12 - len, len);
            std::size_t start = 0;
            while (start < text.size()) {
                std::size_t end = text.find('\n', start);
                if (end == std::string::npos)
                    end = text.size();
                const std::string line = text.substr(start, end - start);
                if (line.rfind("model\t", 0) == 0)
                    utf8Models.push_back(line.substr(6));
                else if (line.rfind("accessory\t", 0) == 0)
                    utf8Accessories.push_back(line.substr(10));
                else if (line.rfind("music\t", 0) == 0)
                    utf8Music = line.substr(6);
                start = end + 1;
            }
        }
    }
    BinaryReader r(data.data(), data.size());
    const std::string header = FixedString(r, 30);
    const std::size_t sig = header.find("Polygon Movie maker");
    if (sig == std::string::npos)
        throw std::runtime_error("not a MikuMikuDance project");
    const std::string version = header.substr(sig + 20, 4);
    if (version == "0001")
        throw std::runtime_error("old MMD project format (0001) is not supported yet; "
                                 "re-save it with MikuMikuDance 7.40 or newer");
    if (version != "0002")
        throw std::runtime_error("unknown project version " + version);

    r.Skip(4 + 4 + 4); // output size, sidebar width
    r.Skip(4);         // camera FOV slider
    r.Skip(7);         // view flags
    r.Skip(1);         // selected model
    const int modelCount = r.U8();
    std::vector<PmmModel> models;
    for (int i = 0; i < modelCount; ++i)
        models.push_back(ReadModel(r));

    // camera track
    Motion camera;
    {
        camera.camera.push_back(ReadCameraKey(r));
        const std::int32_t count = r.I32();
        if (count < 0 || count > 10'000'000)
            throw std::runtime_error("corrupt camera key count");
        for (std::int32_t i = 0; i < count; ++i) {
            r.Skip(4);
            camera.camera.push_back(ReadCameraKey(r));
        }
        std::stable_sort(camera.camera.begin(), camera.camera.end(),
                         [](const CameraKey& a, const CameraKey& b) { return a.frame < b.frame; });
        camera.camera.erase(std::unique(camera.camera.begin(), camera.camera.end(),
                                        [](const CameraKey& a, const CameraKey& b) { return a.frame == b.frame; }),
                            camera.camera.end());
        camera.lastFrame = camera.camera.back().frame;
    }
    ViewCamera view;
    {
        view.target = r.Vec3();
        r.Skip(8); // view offset
        view.distance = r.F32();
        view.rotation = r.Vec3();
        r.Skip(1); // perspective
    }
    // light track + current light
    SkipSparseTrack(r, LightKeySize());
    RenderOptions options = app.options;
    options.lightColor = r.Vec3();
    options.lightDirection = r.Vec3();
    r.Skip(1 + 4); // selected accessory, list scroll

    // accessories
    const int accCount = r.U8();
    r.Skip(static_cast<std::size_t>(accCount) * 0x64); // names in display order
    std::vector<PmmAccessory> accessories;
    for (int i = 0; i < accCount; ++i) {
        PmmAccessory pa;
        pa.fileIndex = static_cast<std::size_t>(i);
        r.Skip(1); // slot
        { const std::string n = FixedString(r, 0x64); pa.name = SjisToUtf8(n.data(), n.size()); }
        { const std::string p = FixedString(r, 0x100); pa.path = SjisToUtf8(p.data(), p.size()); }
        pa.order = r.U8();
        // track: initial key + sparse pool, linked by prev / next
        std::unordered_map<std::uint32_t, PmmAccessoryKey> pool;
        const PmmAccessoryKey initial = ReadAccessoryKey(r);
        const std::int32_t count = r.I32();
        if (count < 0 || count > 10'000'000)
            throw std::runtime_error("corrupt accessory key count");
        for (std::int32_t k = 0; k < count; ++k) {
            const std::uint32_t index = r.U32();
            pool[index] = ReadAccessoryKey(r);
        }
        pa.keys.push_back(initial.key);
        std::unordered_set<std::uint32_t> seen;
        for (std::uint32_t next = initial.next; next != 0 && seen.insert(next).second;) {
            auto it = pool.find(next);
            if (it == pool.end())
                break;
            pa.keys.push_back(it->second.key);
            next = it->second.next;
        }
        std::stable_sort(pa.keys.begin(), pa.keys.end(),
                         [](const auto& a, const auto& b) { return a.frame < b.frame; });
        // current state: opacity/visible byte, parent, rotation, scale, position
        Accessory& a = pa.placement;
        const std::uint8_t b = r.U8();
        a.visible = (b & 1) != 0;
        a.opacity = static_cast<float>(100 - (b >> 1)) / 100.0f;
        a.parentModel = r.I32();
        a.parentBone = r.I32();
        a.rotation = r.Vec3();
        a.scale = r.F32();
        a.position = r.Vec3();
        a.shadow = r.U8() == 1;
        a.additive = r.U8() == 1;
        accessories.push_back(std::move(pa));
    }

    // timeline and media
    const std::int32_t currentFrame = r.I32();
    r.Skip(4 + 4 + 4); // timeline start, last registered, edit mode
    r.Skip(1);         // camera reference
    const bool loop = r.U8() != 0;
    r.Skip(1 + 1 + 4 + 4); // play options, start/stop frame
    const bool musicOn = r.U8() != 0;
    const std::string musicRaw = FixedString(r, 0x100);
    const std::string musicPath = SjisToUtf8(musicRaw.data(), musicRaw.size());

    // ---- build the scene --------------------------------------------------
    const std::string dir = DirectoryOf(path);
    UnloadAll(app);
    std::vector<std::string> problems;
    for (std::size_t mi = 0; mi < models.size(); ++mi) {
        PmmModel& pm = models[mi];
        std::error_code fec;
        std::string file;
        if (utf8Models.size() == models.size() && fsys::is_regular_file(utf8Models[mi], fec))
            file = utf8Models[mi];
        else
            file = FindProjectFile(pm.path, dir);
        if (file.empty()) {
            problems.push_back("model not found: " + pm.name + " (" + pm.path + ")");
            continue;
        }
        try {
            auto inst = std::make_unique<ModelInstance>(LoadModel(file));
            inst->AddMotion(std::move(pm.motion));
            inst->visible = pm.visible;
            app.models.push_back(std::move(inst));
        } catch (const std::exception& e) {
            problems.push_back(pm.name + ": " + e.what());
        }
    }
    // accessories, drawn in their display order
    std::stable_sort(accessories.begin(), accessories.end(),
                     [](const PmmAccessory& a, const PmmAccessory& b) { return a.order < b.order; });
    int accLoaded = 0;
    for (PmmAccessory& pa : accessories) {
        std::error_code fec;
        std::string file;
        if (utf8Accessories.size() == accessories.size() &&
            fsys::is_regular_file(utf8Accessories[pa.fileIndex], fec))
            file = utf8Accessories[pa.fileIndex];
        if (file.empty())
            file = FindProjectFile(pa.path, dir);
        if (file.empty()) {
            problems.push_back("accessory not found: " + pa.name + " (" + pa.path + ")");
            continue;
        }
        try {
            auto acc = std::make_unique<Accessory>(LoadAccessory(file));
            Accessory& a = *acc;
            const Accessory& p = pa.placement;
            a.position = p.position;
            a.rotation = p.rotation;
            a.scale = p.scale;
            a.opacity = p.opacity;
            a.visible = p.visible;
            a.shadow = p.shadow;
            a.additive = p.additive;
            a.parentModel = p.parentModel < static_cast<int>(app.models.size()) ? p.parentModel : -1;
            a.parentBone = p.parentBone;
            a.keys = std::move(pa.keys);
            app.accessories.push_back(std::move(acc));
            ++accLoaded;
        } catch (const std::exception& e) {
            problems.push_back(pa.name + ": " + e.what());
        }
    }
    app.cameraMotion = std::move(camera);
    app.motionCamera = true;
    view.fov = app.cameraMotion.camera.front().fov;
    app.freeCamera = view;
    app.options.lightColor = options.lightColor;
    app.options.lightDirection = options.lightDirection;
    app.loop = loop;
    if (musicOn && !musicPath.empty()) {
        std::error_code fec;
        const std::string file = !utf8Music.empty() && fsys::is_regular_file(utf8Music, fec)
                                     ? utf8Music
                                     : FindProjectFile(musicPath, dir);
        std::string error;
        if (file.empty())
            problems.push_back("music not found: " + musicPath);
        else if (!app.audio.Load(file, &error))
            problems.push_back("music: " + error);
    }
    app.selectedModel = app.models.empty() ? -1 : 0;
    app.frame = std::max(0, currentFrame);
    app.projectPath = path;
    UpdateWindowTitle(app);

    std::string status = "Loaded project " + FileNameOf(path) + ": " + std::to_string(app.models.size()) + "/" +
                         std::to_string(models.size()) + " models";
    if (accCount > 0)
        status += ", " + std::to_string(accLoaded) + "/" + std::to_string(accCount) + " accessories";
    SetStatus(app, status);
    if (!problems.empty()) {
        Seek(app, app.frame);
        std::string msg = "Some project files could not be loaded:\n";
        for (const auto& p : problems)
            msg += "\n" + p;
        throw std::runtime_error(msg);
    }
}

// ---------------------------------------------------------------------------
// Writer
// ---------------------------------------------------------------------------
//
// Follows upstream MikuDanceStudio src/io/pmm_save.cpp (MikuMikuDance 9.32 SaveSceneFile) field by
// field.  What this program does not model (accessories, light / gravity /
// self-shadow keys, background media, external parents) is written with
// MikuMikuDance's defaults for a new scene.  Paths are stored as CP932 in
// Wine's Z: form; a UTF-8 trailer after the MMD data keeps paths that
// CP932 cannot spell (MikuMikuDance stops reading before it).
namespace {

constexpr char kTrailerMagic[8] = {'M', 'D', 'S', 'U', 'T', 'F', '8', '\0'};
constexpr std::uint32_t kBoneKeyCapacity = 300000; // x86 MikuMikuDance limits
constexpr std::uint32_t kMorphKeyCapacity = 20000;
constexpr std::uint32_t kDisplayKeyCapacity = 1000;
constexpr std::uint32_t kCameraKeyCapacity = 10000;

class Writer {
public:
    void Bytes(const void* p, std::size_t n) {
        const char* c = static_cast<const char*>(p);
        out.insert(out.end(), c, c + n);
    }
    void U8(std::uint8_t v) { Bytes(&v, 1); }
    void Bool(bool v) { U8(v ? 1 : 0); }
    void I32(std::int32_t v) { Bytes(&v, 4); }
    void U32(std::uint32_t v) { Bytes(&v, 4); }
    void F32(float v) { Bytes(&v, 4); }
    void Vec3(const glm::vec3& v) { F32(v.x); F32(v.y); F32(v.z); }
    void Short(const std::string& s) { // length byte + bytes
        const std::size_t n = std::min<std::size_t>(s.size(), 255);
        U8(static_cast<std::uint8_t>(n));
        Bytes(s.data(), n);
    }
    void Fixed(const std::string& s, std::size_t n) {
        std::string f = s.substr(0, n - 1);
        f.resize(n, '\0');
        Bytes(f.data(), n);
    }
    std::vector<char> out;
};

std::string AbsolutePath(const std::string& path) {
    std::error_code ec;
    const std::string p = fsys::absolute(path, ec).lexically_normal().string();
    return ec ? path : p;
}

// Absolute Linux path -> "Z:\..." (what MikuMikuDance under Wine sees).
std::string StoredPath(const std::string& path) {
    if (path.empty())
        return "";
    std::string p = AbsolutePath(path);
    std::replace(p.begin(), p.end(), '/', '\\');
    if (!p.empty() && p[0] == '\\')
        p = "Z:" + p;
    return Utf8ToSjis(p);
}

void WriteBoneKey(Writer& w, std::uint32_t prev, std::uint32_t next, const BoneKey& k) {
    w.U32(k.frame);
    w.U32(prev);
    w.U32(next);
    const Bezier* c[4] = {&k.tx, &k.ty, &k.tz, &k.rot};
    for (const Bezier* b : c) {
        w.U8(b->x1);
        w.U8(b->y1);
        w.U8(b->x2);
        w.U8(b->y2);
    }
    w.Vec3(k.translate);
    w.F32(k.rotate.x);
    w.F32(k.rotate.y);
    w.F32(k.rotate.z);
    w.F32(k.rotate.w);
    w.U8(0); // selected
    w.U8(0); // physics disabled
}

void WriteMorphKey(Writer& w, std::uint32_t prev, std::uint32_t next, std::uint32_t frame, float weight) {
    w.U32(frame);
    w.U32(prev);
    w.U32(next);
    w.F32(weight);
    w.U8(0); // selected
}

void WriteCameraKey(Writer& w, std::uint32_t prev, std::uint32_t next, const CameraKey& k) {
    w.U32(k.frame);
    w.U32(prev);
    w.U32(next);
    w.F32(k.distance);
    w.Vec3(k.target);
    w.Vec3(k.rotation);
    w.I32(-1); // parent model
    w.I32(0);  // parent bone
    const Bezier* c[6] = {&k.x, &k.y, &k.z, &k.rot, &k.dist, &k.view};
    for (const Bezier* b : c) {
        w.U8(b->x1);
        w.U8(b->y1);
        w.U8(b->x2);
        w.U8(b->y2);
    }
    w.U8(k.orthographic ? 0 : 1); // perspective
    w.I32(static_cast<std::int32_t>(std::lround(k.fov)));
    w.U8(0); // selected
}

// Lays one track out the way MikuMikuDance keeps it: the first key is the
// dense record `initial` (always frame 0), the others go to the sparse pool
// from `nextIndex` on, linked by previous / next.  `emit(prev, next, key)`
// writes one key; the dense record is written by the caller in order, so
// this returns the chain for the sparse part.
template <typename K>
struct Laid {
    K initial;
    std::uint32_t initialNext = 0;
    struct Sparse {
        std::uint32_t index, prev, next;
        K key;
    };
    std::vector<Sparse> sparse;
};

template <typename K>
Laid<K> Lay(std::uint32_t initialIndex, std::vector<K> keys, std::uint32_t& nextIndex, std::uint32_t capacity,
            bool& overflow) {
    Laid<K> out;
    if (keys.empty()) {
        out.initial.frame = 0;
        return out;
    }
    // MikuMikuDance always has a key at frame 0; holding the first key back
    // to 0 matches how this program samples before the first key.
    if (keys.front().frame != 0) {
        K first = keys.front();
        first.frame = 0;
        keys.insert(keys.begin(), first);
    }
    out.initial = keys.front();
    std::uint32_t prev = initialIndex;
    for (std::size_t i = 1; i < keys.size(); ++i) {
        if (nextIndex >= capacity) {
            overflow = true;
            break;
        }
        const std::uint32_t index = nextIndex++;
        if (out.sparse.empty())
            out.initialNext = index;
        else
            out.sparse.back().next = index;
        out.sparse.push_back({index, prev, 0, keys[i]});
        prev = index;
    }
    return out;
}

// MikuMikuDance's external-parent table: a root dummy, then every bone it
// types as "move" or "IK" (InitBoneSortOrder after the PMX loader's typing).
std::vector<int> ParentSelectors(const Model& model) {
    enum { kOther, kMove, kIk, kEffector };
    std::vector<int> type(model.bones.size(), kOther);
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        const auto f = model.bones[i].flags;
        if ((f & kBoneTranslatable) && !(f & kBoneFixedAxis) && (f & kBoneVisible))
            type[i] = kMove;
    }
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        const Bone& b = model.bones[i];
        if (!(b.flags & kBoneIK))
            continue;
        type[i] = kIk;
        if (b.ikTarget >= 0 && static_cast<std::size_t>(b.ikTarget) < type.size())
            type[static_cast<std::size_t>(b.ikTarget)] = kEffector;
    }
    std::vector<int> out{-1};
    for (std::size_t i = 0; i < type.size(); ++i) {
        if (type[i] == kMove || type[i] == kIk)
            out.push_back(static_cast<int>(i));
    }
    return out;
}

void WriteModel(Writer& w, std::uint8_t slot, const ModelInstance& inst, std::vector<std::string>& warnings) {
    const Model& model = inst.GetModel();
    const Motion& motion = inst.GetMotion();
    const std::int32_t boneCount = static_cast<std::int32_t>(model.bones.size());
    const std::int32_t morphCount = static_cast<std::int32_t>(model.morphs.size());
    std::vector<int> ikBones;
    for (std::size_t i = 0; i < model.bones.size(); ++i) {
        if (model.bones[i].flags & kBoneIK)
            ikBones.push_back(static_cast<int>(i));
    }
    const std::vector<int> selectors = ParentSelectors(model);

    w.U8(slot);
    w.Short(Utf8ToSjis(model.name));
    w.Short("");
    const std::string stored = StoredPath(model.path);
    if (stored.size() > 255)
        warnings.push_back("model path too long for MikuMikuDance: " + model.path);
    w.Fixed(stored, 0x100);
    w.U8(0); // display group count (UI open flags only)
    w.I32(boneCount);
    for (const Bone& b : model.bones)
        w.Short(b.sjisName);
    w.I32(morphCount);
    for (const Morph& m : model.morphs)
        w.Short(m.sjisName);
    w.I32(static_cast<std::int32_t>(ikBones.size()));
    for (int b : ikBones)
        w.I32(b);
    w.I32(static_cast<std::int32_t>(selectors.size()));
    for (int b : selectors)
        w.I32(b);
    w.U8(slot);  // display order
    w.U8(1);     // load complete
    w.I32(0);    // selected bone
    for (int i = 0; i < 4; ++i)
        w.I32(0);  // selected morph per panel
    w.U8(0);       // group count again (no group flags)
    w.I32(0);      // bone list scroll
    w.I32(static_cast<std::int32_t>(inst.LastFrame()));

    // bone keys
    bool overflow = false;
    {
        std::uint32_t next = static_cast<std::uint32_t>(boneCount);
        std::vector<Laid<BoneKey>> laid;
        for (std::int32_t b = 0; b < boneCount; ++b) {
            auto it = motion.bones.find(inst.BoneTrackName(b));
            std::vector<BoneKey> keys = it == motion.bones.end() ? std::vector<BoneKey>{} : it->second;
            laid.push_back(Lay(static_cast<std::uint32_t>(b), std::move(keys), next, kBoneKeyCapacity, overflow));
        }
        for (const auto& l : laid)
            WriteBoneKey(w, 0, l.initialNext, l.initial);
        std::int32_t count = 0;
        for (const auto& l : laid)
            count += static_cast<std::int32_t>(l.sparse.size());
        w.I32(count);
        for (const auto& l : laid) {
            for (const auto& s : l.sparse) {
                w.U32(s.index);
                WriteBoneKey(w, s.prev, s.next, s.key);
            }
        }
        if (overflow)
            warnings.push_back(model.name + ": too many bone keys for MikuMikuDance; the rest were dropped");
    }
    // morph keys
    {
        overflow = false;
        std::uint32_t next = static_cast<std::uint32_t>(morphCount);
        std::vector<Laid<MorphKey>> laid;
        for (std::int32_t m = 0; m < morphCount; ++m) {
            auto it = motion.morphs.find(inst.MorphTrackName(m));
            std::vector<MorphKey> keys = it == motion.morphs.end() ? std::vector<MorphKey>{} : it->second;
            laid.push_back(Lay(static_cast<std::uint32_t>(m), std::move(keys), next, kMorphKeyCapacity, overflow));
        }
        for (const auto& l : laid)
            WriteMorphKey(w, 0, l.initialNext, l.initial.frame, l.initial.weight);
        std::int32_t count = 0;
        for (const auto& l : laid)
            count += static_cast<std::int32_t>(l.sparse.size());
        w.I32(count);
        for (const auto& l : laid) {
            for (const auto& s : l.sparse) {
                w.U32(s.index);
                WriteMorphKey(w, s.prev, s.next, s.key.frame, s.key.weight);
            }
        }
        if (overflow)
            warnings.push_back(model.name + ": too many morph keys for MikuMikuDance; the rest were dropped");
    }
    // display / IK keys: frame 0, then every IK key frame
    {
        std::vector<std::uint32_t> frames{0};
        for (const IkKey& k : motion.ik) {
            if (k.frame != 0 && frames.size() < kDisplayKeyCapacity)
                frames.push_back(k.frame);
        }
        auto writeDisplay = [&](std::uint32_t frame, std::uint32_t prev, std::uint32_t next) {
            w.U32(frame);
            w.U32(prev);
            w.U32(next);
            w.Bool(inst.visible);
            for (int b : ikBones) {
                const std::string name = model.bones[static_cast<std::size_t>(b)].sjisName.substr(0, 20);
                w.Bool(SampleIk(motion.ik, name, static_cast<float>(frame)));
            }
            for (std::size_t i = 0; i < selectors.size(); ++i) {
                w.I32(-1); // parent model
                w.I32(0);  // parent bone
            }
            w.U8(0); // selected
        };
        writeDisplay(0, 0, frames.size() > 1 ? 1 : 0);
        w.I32(static_cast<std::int32_t>(frames.size() - 1));
        for (std::size_t i = 1; i < frames.size(); ++i) {
            w.U32(static_cast<std::uint32_t>(i));
            writeDisplay(frames[i], static_cast<std::uint32_t>(i - 1),
                         i + 1 < frames.size() ? static_cast<std::uint32_t>(i + 1) : 0);
        }
    }
    // current pose: unregistered edits are not saved, like a seek would drop them
    for (std::int32_t b = 0; b < boneCount; ++b) {
        const BonePose p = inst.KeyedBonePose(b);
        w.Vec3(p.translate);
        w.F32(p.rotate.x);
        w.F32(p.rotate.y);
        w.F32(p.rotate.z);
        w.F32(p.rotate.w);
        w.U8(0); // physics disabled
        w.U8(0); // physics state
        w.U8(0); // selected
    }
    for (std::int32_t m = 0; m < morphCount; ++m)
        w.F32(inst.KeyedMorphWeight(m));
    for (int b : ikBones)
        w.Bool(SampleIk(motion.ik, model.bones[static_cast<std::size_t>(b)].sjisName.substr(0, 20),
                        inst.CurrentFrame()));
    for (std::size_t i = 0; i < selectors.size(); ++i) {
        w.I32(0);  // window start
        w.I32(0);  // window end
        w.I32(-1); // parent model
        w.I32(0);  // parent bone
    }
    w.U8(1);    // blend
    w.F32(1.0f); // edge width
    w.U8(1);    // self shadow
    w.U8(slot); // calculation order
}

} // namespace

void SavePMM(const App& app, const std::string& path, std::vector<std::string>* warnings) {
    std::vector<std::string> warn;
    if (app.models.size() > 100)
        throw std::runtime_error("MikuMikuDance projects hold at most 100 models");
    Writer w;
    // ---- header ----------------------------------------------------------
    w.Fixed("Polygon Movie maker 0002", 30);
    w.I32(1920); // output width / height
    w.I32(1080);
    w.I32(250);  // side panel width
    const ViewCamera cam = CurrentCamera(app);
    w.I32(static_cast<std::int32_t>(std::lround(cam.fov)));
    w.U8(1); // camera mode
    for (int i = 1; i < 7; ++i)
        w.U8(1); // panels expanded
    const std::uint8_t selectedSlot =
        app.selectedModel >= 0 ? static_cast<std::uint8_t>(app.selectedModel) : 0;
    w.U8(selectedSlot);
    w.U8(static_cast<std::uint8_t>(app.models.size()));

    // ---- models ----------------------------------------------------------
    for (std::size_t i = 0; i < app.models.size(); ++i)
        WriteModel(w, static_cast<std::uint8_t>(i), *app.models[i], warn);

    // ---- camera track and current view -----------------------------------
    {
        std::vector<CameraKey> keys = app.cameraMotion.camera;
        if (keys.empty()) {
            CameraKey k;
            k.target = app.freeCamera.target;
            k.rotation = app.freeCamera.rotation;
            k.distance = app.freeCamera.distance;
            k.fov = app.freeCamera.fov;
            keys.push_back(k);
        }
        std::uint32_t next = 1;
        bool overflow = false;
        const Laid<CameraKey> laid = Lay(0u, std::move(keys), next, kCameraKeyCapacity, overflow);
        WriteCameraKey(w, 0, laid.initialNext, laid.initial);
        w.I32(static_cast<std::int32_t>(laid.sparse.size()));
        for (const auto& s : laid.sparse) {
            w.U32(s.index);
            WriteCameraKey(w, s.prev, s.next, s.key);
        }
        if (overflow)
            warn.push_back("too many camera keys for MikuMikuDance; the rest were dropped");
    }
    w.Vec3(cam.target);
    w.F32(0); // view offset
    w.F32(0);
    w.F32(cam.distance);
    w.Vec3(cam.rotation);
    w.U8(1); // perspective

    // ---- light (one key at frame 0) --------------------------------------
    w.U32(0);
    w.U32(0);
    w.U32(0);
    w.Vec3(app.options.lightColor);
    w.Vec3(app.options.lightDirection);
    w.U8(0);
    w.I32(0);
    w.Vec3(app.options.lightColor);
    w.Vec3(app.options.lightDirection);
    w.U8(0); // selected accessory
    w.I32(0); // accessory list scroll

    // ---- accessories (pmm_save.cpp WritePmmAccessoryBlocks) ---------------
    {
        const std::size_t count = std::min<std::size_t>(app.accessories.size(), 255);
        if (app.accessories.size() > count)
            warn.push_back("more than 255 accessories; the rest were not saved");
        w.U8(static_cast<std::uint8_t>(count));
        for (std::size_t i = 0; i < count; ++i)
            w.Fixed(Utf8ToSjis(app.accessories[i]->name), 0x64);
        for (std::size_t i = 0; i < count; ++i) {
            const Accessory& a = *app.accessories[i];
            w.U8(static_cast<std::uint8_t>(i)); // slot
            w.Fixed(Utf8ToSjis(a.name), 0x64);
            w.Fixed(StoredPath(a.path), 0x100);
            w.U8(static_cast<std::uint8_t>(i)); // display order
            std::vector<Accessory::Key> keys = a.keys;
            if (keys.size() < 2)
                keys = {CurrentAccessoryKey(a, 0)};
            std::uint32_t next = 1;
            bool overflow = false;
            const Laid<Accessory::Key> laid = Lay(0u, std::move(keys), next, 10000, overflow);
            auto writeKey = [&w](std::uint32_t prev, std::uint32_t nxt, const Accessory::Key& k) {
                w.U32(k.frame);
                w.U32(prev);
                w.U32(nxt);
                w.U8(OpacityByte(k.opacity, k.visible));
                w.I32(k.parentModel);
                w.I32(k.parentBone);
                w.Vec3(k.position);
                w.Vec3(k.rotation);
                w.F32(k.scale);
                w.Bool(k.shadow);
                w.U8(0); // selected
            };
            writeKey(0, laid.initialNext, laid.initial);
            w.I32(static_cast<std::int32_t>(laid.sparse.size()));
            for (const auto& sp : laid.sparse) {
                w.U32(sp.index);
                writeKey(sp.prev, sp.next, sp.key);
            }
            if (overflow)
                warn.push_back("too many keys on accessory " + a.name + "; the rest were dropped");
            w.U8(OpacityByte(a.opacity, a.visible));
            w.I32(a.parentModel);
            w.I32(a.parentBone);
            w.Vec3(a.rotation);
            w.F32(a.scale);
            w.Vec3(a.position);
            w.Bool(a.shadow);
            w.Bool(a.additive);
        }
    }

    // ---- timeline, playback, media ---------------------------------------
    w.I32(static_cast<std::int32_t>(std::floor(app.frame)));
    w.I32(0); // timeline start
    w.I32(0); // last registered frame
    w.I32(0); // edit mode
    w.U8(0);  // camera reference
    w.Bool(app.loop);
    w.U8(0);  // playback returns to the start frame
    w.U8(0);  // playback starts at the current frame
    w.I32(0); // play start / stop frame
    w.I32(0);
    const std::string music = app.audio.Loaded() ? app.audio.Path() : "";
    w.Bool(!music.empty());
    w.Fixed(StoredPath(music), 0x100);
    w.F32(0); // AVI background offset / scale / path / enabled
    w.F32(0);
    w.F32(1);
    w.Fixed("", 0x100);
    w.I32(0);
    w.F32(0); // picture background offset / scale / path / enabled
    w.F32(0);
    w.F32(1);
    w.Fixed("", 0x100);
    w.U8(0);
    w.U8(0); // fps overlay
    w.Bool(app.options.grid);
    w.Bool(app.options.groundShadow);
    w.F32(30.0f); // fps limit
    w.I32(0);     // screen capture mode
    // accessory render split order: accessories drawn before the models
    w.I32(std::max<std::int32_t>(1, static_cast<std::int32_t>(std::min<std::size_t>(app.accessories.size(), 255))));
    w.F32(1.0f);  // ground shadow brightness
    w.U8(1);      // ground shadow translucent
    w.U8(app.physics ? 2 : 0); // physics: 2 = always on, 0 = off
    w.F32(9.8f);  // gravity, noise, direction, noise enabled
    w.I32(10);
    w.Vec3({0, -1, 0});
    w.U8(0);
    // gravity track (one key)
    w.U32(0);
    w.U32(0);
    w.U32(0);
    w.U8(0);    // noise enabled
    w.I32(10);  // noise
    w.F32(9.8f);
    w.Vec3({0, -1, 0});
    w.U8(0);
    w.I32(0);
    // self shadow
    w.Bool(app.options.selfShadow);
    w.F32(0.01125f);
    w.U32(0); // self-shadow track (one key)
    w.U32(0);
    w.U32(0);
    w.U8(1);
    w.F32(0.01125f);
    w.U8(0);
    w.I32(0);
    // edge colour, black background, camera parent, follow camera
    w.F32(0);
    w.F32(0);
    w.F32(0);
    w.U8(0);
    w.I32(-1);
    w.I32(0);
    for (int i = 0; i < 16; ++i)
        w.F32(i % 5 == 0 ? 1.0f : 0.0f);
    w.U8(0);
    w.U8(0);
    w.U8(1); // floor visible
    w.I32(static_cast<std::int32_t>(std::floor(app.frame))); // "go to frame" field
    w.U8(1);
    for (std::size_t i = 0; i < app.models.size(); ++i) {
        w.U8(static_cast<std::uint8_t>(i));
        w.I32(0); // frame registration selection
    }

    // ---- UTF-8 trailer (ignored by MikuMikuDance) -------------------------
    {
        std::string text;
        for (const auto& m : app.models)
            text += "model\t" + AbsolutePath(m->GetModel().path) + "\n";
        for (std::size_t i = 0; i < std::min<std::size_t>(app.accessories.size(), 255); ++i)
            text += "accessory\t" + AbsolutePath(app.accessories[i]->path) + "\n";
        if (!music.empty())
            text += "music\t" + AbsolutePath(music) + "\n";
        w.Bytes(text.data(), text.size());
        w.U32(static_cast<std::uint32_t>(text.size()));
        w.Bytes(kTrailerMagic, sizeof kTrailerMagic);
    }

    // write to a temporary file first so a failed save keeps the old project
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f)
            throw std::runtime_error("cannot write " + tmp);
        f.write(w.out.data(), static_cast<std::streamsize>(w.out.size()));
        if (!f)
            throw std::runtime_error("write failed: " + tmp);
    }
    std::error_code ec;
    fsys::rename(tmp, path, ec);
    if (ec) {
        fsys::remove(tmp, ec);
        throw std::runtime_error("cannot write " + path);
    }
    if (warnings)
        *warnings = std::move(warn);
}

} // namespace mds
