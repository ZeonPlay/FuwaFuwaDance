#include "physics.hpp"

#include <cstring>

namespace mds {
namespace {
PhysicsEngine g_engine = PhysicsEngine::Bullet275;
} // namespace

const char* PhysicsEngineName(PhysicsEngine engine) {
    return engine == PhysicsEngine::Bullet3 ? "Bullet 3.25" : "Bullet 2.75";
}

bool ParsePhysicsEngine(const char* text, PhysicsEngine& engine) {
    if (!std::strcmp(text, "bullet275") || !std::strcmp(text, "2.75")) {
        engine = PhysicsEngine::Bullet275;
        return true;
    }
    if (!std::strcmp(text, "bullet3") || !std::strcmp(text, "3")) {
        engine = PhysicsEngine::Bullet3;
        return true;
    }
    return false;
}

PhysicsEngine CurrentPhysicsEngine() { return g_engine; }
void SetCurrentPhysicsEngine(PhysicsEngine engine) { g_engine = engine; }

std::unique_ptr<ModelPhysics> CreateModelPhysics(ModelInstance& instance, PhysicsEngine engine) {
    return engine == PhysicsEngine::Bullet3 ? CreateBullet3Physics(instance)
                                            : CreateBullet275Physics(instance);
}

} // namespace mds
