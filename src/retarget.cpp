#include "retarget.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <unordered_map>

#include <glm/gtx/quaternion.hpp>

#include "text.hpp"

namespace mds {
namespace {

// The standard (and common semi-standard) MMD bones a dance motion keys,
// with their parents.  Twist bones sit in the arm chain as in semi-standard
// models; a motion without twist keys gives the same result.
struct SourceDef {
    std::string name, parent;
};

std::vector<SourceDef> MakeSourceDefs() {
    std::vector<SourceDef> d = {
        {"全ての親", ""}, {"センター", "全ての親"}, {"グルーブ", "センター"}, {"腰", "グルーブ"},
        {"上半身", "腰"}, {"上半身2", "上半身"}, {"首", "上半身2"}, {"頭", "首"},
        {"両目", "頭"}, {"左目", "頭"}, {"右目", "頭"}, {"下半身", "腰"},
    };
    for (const std::string side : {"左", "右"}) {
        d.push_back({side + "肩", "上半身2"});
        d.push_back({side + "腕", side + "肩"});
        d.push_back({side + "腕捩", side + "腕"});
        d.push_back({side + "ひじ", side + "腕捩"});
        d.push_back({side + "手捩", side + "ひじ"});
        d.push_back({side + "手首", side + "手捩"});
        d.push_back({side + "親指０", side + "手首"});
        d.push_back({side + "親指１", side + "親指０"});
        d.push_back({side + "親指２", side + "親指１"});
        for (const std::string finger : {"人指", "中指", "薬指", "小指"}) {
            d.push_back({side + finger + "１", side + "手首"});
            d.push_back({side + finger + "２", side + finger + "１"});
            d.push_back({side + finger + "３", side + finger + "２"});
        }
        d.push_back({side + "足", "下半身"});
        d.push_back({side + "ひざ", side + "足"});
        d.push_back({side + "足首", side + "ひざ"});
    }
    return d;
}

struct SourceTable {
    std::vector<std::string> names;
    std::vector<int> parents;
    std::unordered_map<std::string, int> index;
};

const SourceTable& Sources() {
    static const SourceTable table = [] {
        SourceTable t;
        const std::vector<SourceDef> defs = MakeSourceDefs();
        for (const SourceDef& d : defs) {
            t.index[d.name] = static_cast<int>(t.names.size());
            t.names.push_back(d.name);
        }
        for (const SourceDef& d : defs)
            t.parents.push_back(d.parent.empty() ? -1 : t.index.at(d.parent));
        return t;
    }();
    return table;
}

int SourceIndex(const std::string& name) {
    const auto& index = Sources().index;
    const auto it = index.find(name);
    return it == index.end() ? -1 : it->second;
}

// Umamusume (Unity humanoid names as found in extracted .pmx files).  The
// upper body chain is Hip > UpBody_Ctrl > Waist > Spine > Chest > Neck; the
// legs hang from Hip.  Chest (holding the shoulders) follows Spine.
BoneMap UmamusumeMap() {
    BoneMap m;
    m.name = "Umamusume";
    m.pairs = {{"全ての親", "Position"}, {"センター", "Hip"}, {"上半身", "Waist"},
               {"上半身2", "Spine"},     {"首", "Neck"},       {"頭", "Head"}};
    const std::pair<const char*, const char*> sides[] = {{"左", "_L"}, {"右", "_R"}};
    for (const auto& [jp, en] : sides) {
        const std::string s = jp, e = en;
        m.pairs.push_back({s + "肩", "Shoulder" + e});
        m.pairs.push_back({s + "腕", "Arm" + e});
        m.pairs.push_back({s + "ひじ", "Elbow" + e});
        m.pairs.push_back({s + "手首", "Wrist" + e});
        m.pairs.push_back({s + "足", "Thigh" + e});
        m.pairs.push_back({s + "ひざ", "Knee" + e});
        m.pairs.push_back({s + "足首", "Ankle" + e});
        const char* digits[] = {"０", "１", "２"};
        for (int k = 0; k < 3; ++k)
            m.pairs.push_back({s + "親指" + digits[k], "Thumb_0" + std::to_string(k + 1) + e});
        const std::pair<const char*, const char*> fingers[] = {
            {"人指", "Index"}, {"中指", "Middle"}, {"薬指", "Ring"}, {"小指", "Pinky"}};
        const char* joints[] = {"１", "２", "３"};
        for (const auto& [fjp, fen] : fingers) {
            for (int k = 0; k < 3; ++k)
                m.pairs.push_back({s + fjp + joints[k], std::string(fen) + "_0" + std::to_string(k + 1) + e});
        }
    }
    return m;
}

std::string Trim(const std::string& s) {
    const auto b = s.find_first_not_of(" \t\r\n\"");
    if (b == std::string::npos)
        return "";
    const auto e = s.find_last_not_of(" \t\r\n\"");
    return s.substr(b, e - b + 1);
}

void LoadUserMaps(std::vector<BoneMap>& maps) {
    std::filesystem::path dir;
    if (const char* data = std::getenv("XDG_DATA_HOME"); data && data[0])
        dir = std::filesystem::path(data) / "fuwafuwadance/bonemap";
    else if (const char* home = std::getenv("HOME"))
        dir = std::filesystem::path(home) / ".local/share/fuwafuwadance/bonemap";
    std::error_code ec;
    if (dir.empty() || !std::filesystem::is_directory(dir, ec))
        return;
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        if (entry.path().extension() == ".csv")
            files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        std::ifstream in(file);
        BoneMap m;
        m.name = file.stem().string();
        m.user = true;
        std::string line;
        while (std::getline(in, line)) {
            if (line.size() >= 3 && line.compare(0, 3, "\xEF\xBB\xBF") == 0)
                line.erase(0, 3); // UTF-8 BOM
            line = Trim(line);
            if (line.empty() || line[0] == '#')
                continue;
            const auto comma = line.find(',');
            if (comma == std::string::npos)
                continue;
            const std::string mmd = Trim(line.substr(0, comma)), model = Trim(line.substr(comma + 1));
            if (!mmd.empty() && !model.empty())
                m.pairs.emplace_back(mmd, model);
        }
        if (!m.pairs.empty())
            maps.push_back(std::move(m));
    }
}

// MMD models stand with the arms lowered; T-pose rigs get their arm chain
// turned down by this much (the rest of a typical MMD model's arm is 35-45
// degrees below horizontal).
constexpr float kArmAngle = 40.0f * 3.14159265358979f / 180.0f;

} // namespace

const std::vector<BoneMap>& BoneMaps() {
    static const std::vector<BoneMap> maps = [] {
        std::vector<BoneMap> m{UmamusumeMap()};
        LoadUserMaps(m);
        return m;
    }();
    return maps;
}

int SourceBoneCount() { return static_cast<int>(Sources().names.size()); }
const char* SourceBoneName(int source) { return Sources().names[static_cast<std::size_t>(source)].c_str(); }
int SourceBoneParent(int source) { return Sources().parents[static_cast<std::size_t>(source)]; }

std::unique_ptr<Retarget> BuildRetarget(const Model& model) {
    std::unordered_map<std::string, int> bones;
    for (std::size_t i = 0; i < model.bones.size(); ++i)
        bones.emplace(model.bones[i].name, static_cast<int>(i));
    if (bones.count("センター"))
        return nullptr; // a regular MMD model

    const BoneMap* best = nullptr;
    std::size_t bestHits = 0;
    for (const BoneMap& m : BoneMaps()) {
        std::size_t hits = 0;
        for (const auto& [mmd, name] : m.pairs)
            hits += bones.count(name) && SourceIndex(mmd) >= 0 ? 1 : 0;
        const bool fits = hits >= 8 && hits * 10 >= m.pairs.size() * 6;
        const bool better = !best || (m.user != best->user ? m.user : hits > bestHits);
        if (fits && better) {
            best = &m;
            bestHits = hits;
        }
    }
    if (!best)
        return nullptr;

    const std::size_t count = model.bones.size();
    const int sources = SourceBoneCount();
    auto r = std::make_unique<Retarget>();
    r->mapName = best->name;
    r->source.assign(count, -1);
    r->mappedParent.assign(count, -1);
    r->target.assign(static_cast<std::size_t>(sources), -1);
    for (int k = 0; k < sources; ++k)
        r->sourceKey.push_back(Utf8ToSjis(SourceBoneName(k)).substr(0, 15));
    for (const auto& [mmd, name] : best->pairs) {
        const int k = SourceIndex(mmd);
        const auto it = bones.find(name);
        if (k < 0 || it == bones.end())
            continue;
        const auto bone = static_cast<std::size_t>(it->second);
        if (r->source[bone] >= 0 || r->target[static_cast<std::size_t>(k)] >= 0)
            continue; // first pair wins
        r->source[bone] = k;
        r->target[static_cast<std::size_t>(k)] = it->second;
    }
    for (std::size_t i = 0; i < count; ++i) {
        int p = model.bones[i].parent;
        for (std::size_t guard = 0; p >= 0 && guard < count; ++guard) {
            if (r->source[static_cast<std::size_t>(p)] >= 0)
                break;
            p = model.bones[static_cast<std::size_t>(p)].parent;
        }
        r->mappedParent[i] = p >= 0 && r->source[static_cast<std::size_t>(p)] >= 0 ? p : -1;
    }

    // Automatic rest correction: upper arm and forearm turned from the
    // model's rest direction to MMD's lowered arm; every other bone takes
    // its mapped parent's correction (hands and fingers follow the forearm).
    std::vector<int> fixed(count, 0);
    r->autoRest.assign(count, glm::quat(1, 0, 0, 0));
    for (const std::string side : {"左", "右"}) {
        const float x = side == "左" ? 1.0f : -1.0f;
        const glm::vec3 down(x * std::cos(kArmAngle), -std::sin(kArmAngle), 0.0f);
        const int chain[3] = {r->target[static_cast<std::size_t>(SourceIndex(side + "腕"))],
                              r->target[static_cast<std::size_t>(SourceIndex(side + "ひじ"))],
                              r->target[static_cast<std::size_t>(SourceIndex(side + "手首"))]};
        for (int j = 0; j < 2; ++j) {
            if (chain[j] < 0 || chain[j + 1] < 0)
                continue;
            const glm::vec3 dir = model.bones[static_cast<std::size_t>(chain[j + 1])].position -
                                  model.bones[static_cast<std::size_t>(chain[j])].position;
            if (glm::length(dir) < 1e-4f)
                continue;
            r->autoRest[static_cast<std::size_t>(chain[j])] = glm::rotation(glm::normalize(dir), down);
            fixed[static_cast<std::size_t>(chain[j])] = 1;
        }
    }
    // Inherit down the mapped hierarchy (parents first: walk until fixed).
    for (std::size_t i = 0; i < count; ++i) {
        if (r->source[i] < 0 || fixed[i])
            continue;
        std::vector<std::size_t> path{i};
        int p = r->mappedParent[i];
        while (p >= 0 && !fixed[static_cast<std::size_t>(p)]) {
            path.push_back(static_cast<std::size_t>(p));
            p = r->mappedParent[static_cast<std::size_t>(p)];
        }
        glm::quat q = p >= 0 ? r->autoRest[static_cast<std::size_t>(p)] : glm::quat(1, 0, 0, 0);
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            r->autoRest[*it] = q;
            fixed[*it] = 1;
        }
    }
    r->rest = r->autoRest;
    return r;
}

void ComputeSourcePose(const std::vector<BonePose>& local, SourcePose& out) {
    const int n = SourceBoneCount();
    out.rotate.resize(static_cast<std::size_t>(n));
    out.displace.resize(static_cast<std::size_t>(n));
    for (int k = 0; k < n; ++k) { // parents come first in the table
        const auto ku = static_cast<std::size_t>(k);
        const int p = SourceBoneParent(k);
        if (p < 0) {
            out.rotate[ku] = local[ku].rotate;
            out.displace[ku] = local[ku].translate;
        } else {
            const auto pu = static_cast<std::size_t>(p);
            out.rotate[ku] = out.rotate[pu] * local[ku].rotate;
            out.displace[ku] = out.displace[pu] + out.rotate[pu] * local[ku].translate;
        }
    }
}

void ApplyRetarget(const Retarget& r, const SourcePose& source, std::vector<glm::quat>& localRotate,
                   std::vector<glm::vec3>& localTranslate) {
    static const int kRoot = SourceIndex("全ての親");
    static const int kCenter = SourceIndex("センター");
    static const int kWaist = SourceIndex("腰"); // センター + グルーブ + 腰 move the hips
    for (std::size_t i = 0; i < r.source.size(); ++i) {
        const int k = r.source[i];
        if (k < 0)
            continue;
        const glm::quat global = source.rotate[static_cast<std::size_t>(k)] * r.rest[i];
        const int mp = r.mappedParent[i];
        glm::quat parent(1, 0, 0, 0);
        glm::vec3 parentDisplace(0);
        if (mp >= 0) {
            const int pk = r.source[static_cast<std::size_t>(mp)];
            parent = source.rotate[static_cast<std::size_t>(pk)] * r.rest[static_cast<std::size_t>(mp)];
            parentDisplace = source.displace[static_cast<std::size_t>(pk == kCenter ? kWaist : pk)];
        }
        const glm::quat inv = glm::inverse(parent);
        localRotate[i] = glm::normalize(inv * global);
        if (k == kRoot || k == kCenter) {
            const glm::vec3 d = source.displace[static_cast<std::size_t>(k == kCenter ? kWaist : k)];
            localTranslate[i] = inv * (d - parentDisplace);
        } else {
            localTranslate[i] = glm::vec3(0);
        }
    }
}

} // namespace mds
