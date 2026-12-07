// Bullet 2.75 rigid-body physics for one model, set up the way
// MikuMikuDance v9.32 does (see upstream MikuDanceStudio src/physics in the Windows port):
// gravity -98, fixed 1/60 s steps (max 10 substeps), kinematic bone
// followers for mode 0, 6DOF spring joints, and the joint overstretch clamp.
#pragma once

#include <memory>
#include <vector>

#include <glm/glm.hpp>

class btDefaultCollisionConfiguration;
class btCollisionDispatcher;
class btBroadphaseInterface;
class btSequentialImpulseConstraintSolver;
class btDiscreteDynamicsWorld;
class btRigidBody;
class btCollisionShape;
class btDefaultMotionState;
class btTypedConstraint;
class btTransform;

namespace mds {

namespace physics_detail {
// Owners that take the object out of the world before deleting it.  The
// world outlives them: ModelPhysics declares it before every member that
// holds one, and members are destroyed in reverse order.
struct RemoveBody {
    btDiscreteDynamicsWorld* world = nullptr;
    void operator()(btRigidBody* body) const;
};
struct RemoveConstraint {
    btDiscreteDynamicsWorld* world = nullptr;
    void operator()(btTypedConstraint* constraint) const;
};
struct DeleteShape {
    void operator()(btCollisionShape* shape) const;
};
struct DeleteMotionState {
    void operator()(btDefaultMotionState* motion) const;
};
} // namespace physics_detail

class ModelInstance;

class ModelPhysics {
public:
    explicit ModelPhysics(ModelInstance& instance);
    ~ModelPhysics();

    // Pushes mode-0 bodies to their bones, steps the world by dt seconds and
    // writes dynamic bodies back into the bone hierarchy.
    void Step(float dt);
    void SyncKinematic();
    // Teleports every body onto the current bone pose with zero velocity
    // and lets the joints settle.
    void Reset();

private:
    using WorldBody = std::unique_ptr<btRigidBody, physics_detail::RemoveBody>;
    using WorldConstraint = std::unique_ptr<btTypedConstraint, physics_detail::RemoveConstraint>;
    using ShapePtr = std::unique_ptr<btCollisionShape, physics_detail::DeleteShape>;
    using MotionPtr = std::unique_ptr<btDefaultMotionState, physics_detail::DeleteMotionState>;

    struct Body {
        // declaration order = construction order; the body (which points
        // at the shape and motion state) is destroyed first
        ShapePtr shape;
        MotionPtr motion;
        WorldBody body;
        int bone = -1;
        int mode = 0;
        glm::mat4 offset{1};    // bone rest frame -> body frame
        glm::mat4 invOffset{1};
    };
    struct Joint {
        WorldConstraint constraint; // refers to two bodies: destroyed before them
        int a = -1, b = -1;
        float radiusBound = 0;
    };

    glm::mat4 FollowTransform(const Body& b) const;
    btTransform BodyTransform(const Body& b) const;
    void Readback();

    ModelInstance& instance_;
    std::unique_ptr<btDefaultCollisionConfiguration> config_;
    std::unique_ptr<btCollisionDispatcher> dispatcher_;
    std::unique_ptr<btBroadphaseInterface> broadphase_;
    std::unique_ptr<btSequentialImpulseConstraintSolver> solver_;
    std::unique_ptr<btDiscreteDynamicsWorld> world_;
    ShapePtr groundShape_;
    MotionPtr groundMotion_;
    WorldBody ground_;
    std::vector<Body> bodies_;
    std::vector<Joint> joints_; // after bodies_: destroyed first
};

} // namespace mds
