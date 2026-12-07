// Rigid-body physics for one model.  Two engines are built in: Bullet 2.75,
// the one MikuMikuDance v9.32 uses (default, closest to MMD), and Bullet 3.x
// for comparison.  Both run the same MMD-style setup (physics_bullet.cpp).
#pragma once

#include <memory>

namespace mds {

class ModelInstance;

enum class PhysicsEngine { Bullet275, Bullet3 };

const char* PhysicsEngineName(PhysicsEngine engine);
// "bullet275" / "bullet3" (also "2.75" / "3"); false if unknown.
bool ParsePhysicsEngine(const char* text, PhysicsEngine& engine);

// The engine new models get.  Switching it does not touch existing models:
// call ModelInstance::RebuildPhysics on each.
PhysicsEngine CurrentPhysicsEngine();
void SetCurrentPhysicsEngine(PhysicsEngine engine);

class ModelPhysics {
public:
    virtual ~ModelPhysics() = default;

    // Pushes mode-0 bodies to their bones, steps the world by dt seconds and
    // writes dynamic bodies back into the bone hierarchy.
    virtual void Step(float dt) = 0;
    virtual void SyncKinematic() = 0;
    // Teleports every body onto the current bone pose with zero velocity
    // and lets the joints settle.
    virtual void Reset() = 0;
};

std::unique_ptr<ModelPhysics> CreateModelPhysics(ModelInstance& instance, PhysicsEngine engine);

// The two implementations (physics_bullet.cpp, compiled once per engine).
std::unique_ptr<ModelPhysics> CreateBullet275Physics(ModelInstance& instance);
std::unique_ptr<ModelPhysics> CreateBullet3Physics(ModelInstance& instance);

} // namespace mds
