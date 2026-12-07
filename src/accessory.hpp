// Accessories (.x / .vac): static meshes such as stages and props, placed
// like MikuMikuDance places them (upstream MikuDanceStudio src/render/accessory.cpp).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "xfile.hpp"

namespace mds {

class ModelInstance;

struct Accessory {
    // How a material is textured (MikuMikuDance's texture types).
    enum TextureType : std::uint8_t {
        Plain = 0,      // texture * lighting
        Sphere = 1,     // sphere map (camera-space normal) * lighting
        SphereAdd = 2,  // sphere map + lighting
        Screen = 3,     // "screen.bmp": the screen capture (none here: untextured)
        SubSphere = 4,  // texture, then sphere map multiplied
        SubSphereAdd = 5,
    };
    struct MaterialInfo {
        TextureType type = Plain;
        std::string texture, sphere; // resolved paths ("" = none)
    };

    std::string path; // the .x (or .vac) file
    std::string name; // file name shown in the UI
    XMesh mesh;
    std::vector<MaterialInfo> materials;

    // placement (MikuMikuDance's accessory panel)
    glm::vec3 position{0};
    glm::vec3 rotation{0}; // radians
    float scale = 1.0f;    // Si; the mesh is drawn at scale * 10
    float opacity = 1.0f;  // Tr
    bool visible = true;
    bool shadow = false;   // ground shadow, self shadow (MMD's default: off)
    bool additive = false; // additive blending
    // Attached to a model's bone (parentModel -1 = not attached).
    int parentModel = -1;
    int parentBone = 0;

    // Keys from a project (MikuMikuDance always keeps one at frame 0).  With
    // more than one key the placement follows them on every frame change:
    // scale and opacity are interpolated linearly, everything else steps.
    struct Key {
        std::uint32_t frame = 0;
        bool visible = true, shadow = false;
        int parentModel = -1, parentBone = 0;
        glm::vec3 position{0}, rotation{0};
        float scale = 1.0f, opacity = 1.0f;
    };
    std::vector<Key> keys; // sorted by frame
    double appliedFrame = -1;
    // The placement was changed in the panel and not registered yet.  With
    // keys driving the accessory (>= 2) moving the frame drops the change,
    // like a pose edit; a static accessory keeps it (and saves it).
    bool edited = false;
};

// Everything an edit of an accessory can change, for undo.
struct AccessoryState {
    std::vector<Accessory::Key> keys;
    Accessory::Key placement;
    bool additive = false;
    bool edited = false;
    double appliedFrame = -1;
};
AccessoryState SaveAccessoryState(const Accessory& a);
void RestoreAccessoryState(Accessory& a, const AccessoryState& s);
bool SamePlacement(const Accessory::Key& x, const Accessory::Key& y);

// Applies the keys at `frame` if the frame changed since the last call.
void ApplyAccessoryKeys(Accessory& a, double frame);
// The current placement as a key (for saving).
Accessory::Key CurrentAccessoryKey(const Accessory& a, std::uint32_t frame);

// MikuMikuDance's RegisterAccessoryKey (0x413CB0): the current placement at
// `frame`, overwriting a key there.  An accessory without keys first gets
// its frame-0 key (MMD always has one) from the current placement.
void RegisterAccessoryKey(Accessory& a, std::uint32_t frame);
// Deletes the key at `frame`; the frame-0 key cannot be deleted.
bool DeleteAccessoryKey(Accessory& a, std::uint32_t frame);
// Drops an unregistered change: back to the keys (static: the frame-0 key).
void RevertAccessoryEdit(Accessory& a);
bool AccessoryHasKeyAt(const Accessory& a, std::uint32_t frame);

// Loads a .x file, or a .vac (an .x path plus placement).  Throws on error.
Accessory LoadAccessory(const std::string& path);

// Placement matrix (local to MMD world).  `parent` is the model the
// accessory is attached to (nullptr = none).
glm::mat4 AccessoryWorld(const Accessory& a, const ModelInstance* parent);

} // namespace mds
