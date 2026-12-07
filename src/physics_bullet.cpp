// One implementation of ModelPhysics on Bullet's btDiscreteDynamicsWorld,
// set up the way MikuMikuDance v9.32 does (see upstream MikuDanceStudio
// src/physics in the Windows port): gravity -98, fixed 1/60 s steps (max 10
// substeps), kinematic bone followers for mode 0, 6DOF spring joints, and
// the joint overstretch clamp.
//
// This file is compiled twice: against Bullet 2.75 (the default, as MMD) and
// against Bullet 3.x.  FFD_PHYSICS_NS names the namespace and
// FFD_PHYSICS_FACTORY the factory of each copy; the Bullet 3 copy is linked
// with its Bullet into one object whose other symbols are renamed (see
// cmake/isolate_object.sh), so the two Bullets never meet.
#include "physics.hpp"

#include <cmath>

#include <btBulletDynamicsCommon.h>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "animation.hpp"

#ifndef FFD_PHYSICS_NS
#error "define FFD_PHYSICS_NS and FFD_PHYSICS_FACTORY"
#endif

namespace mds {
namespace FFD_PHYSICS_NS {
namespace {

constexpr float kStep = 1.0f / 60.0f;

btTransform ToBt(const glm::mat4& m) {
    btTransform t;
    t.setFromOpenGLMatrix(glm::value_ptr(m));
    return t;
}

glm::mat4 FromBt(const btTransform& t) {
    glm::mat4 m;
    t.getOpenGLMatrix(glm::value_ptr(m));
    return m;
}

// MMD euler order: D3DX RotZ * RotX * RotY in row-vector form, i.e.
// Ry * Rx * Rz for column vectors.
glm::mat4 EulerMatrix(const glm::vec3& r) {
    glm::mat4 m(1);
    m = glm::rotate(m, r.y, glm::vec3(0, 1, 0));
    m = glm::rotate(m, r.x, glm::vec3(1, 0, 0));
    m = glm::rotate(m, r.z, glm::vec3(0, 0, 1));
    return m;
}

} // namespace

namespace physics_detail {
// Owners that take the object out of the world before deleting it.  The
// world outlives them: BulletPhysics declares it before every member that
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

class BulletPhysics final : public ModelPhysics {
public:
    explicit BulletPhysics(ModelInstance& instance);
    ~BulletPhysics() override;

    // Pushes mode-0 bodies to their bones, steps the world by dt seconds and
    // writes dynamic bodies back into the bone hierarchy.
    void Step(float dt) override;
    void SyncKinematic() override;
    // Teleports every body onto the current bone pose with zero velocity
    // and lets the joints settle.
    void Reset() override;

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


BulletPhysics::BulletPhysics(ModelInstance& instance) : instance_(instance) {
    config_ = std::make_unique<btDefaultCollisionConfiguration>();
    dispatcher_ = std::make_unique<btCollisionDispatcher>(config_.get());
    broadphase_ = std::make_unique<bt32BitAxisSweep3>(btVector3(-10000, -10000, -10000),
                                                      btVector3(10000, 10000, 10000), 1500000);
    solver_ = std::make_unique<btSequentialImpulseConstraintSolver>();
    world_ = std::make_unique<btDiscreteDynamicsWorld>(dispatcher_.get(), broadphase_.get(),
                                                       solver_.get(), config_.get());
    world_->getSolverInfo().m_solverMode &= ~1;
    world_->setGravity(btVector3(0, -98.0f, 0));

    // Static ground plane at y = 0 (group 0x8000, collides with everything).
    groundShape_.reset(new btStaticPlaneShape(btVector3(0, 1, 0), 0));
    groundMotion_.reset(new btDefaultMotionState(btTransform::getIdentity()));
    btRigidBody::btRigidBodyConstructionInfo gci(0, groundMotion_.get(), groundShape_.get());
    ground_ = WorldBody(new btRigidBody(gci), physics_detail::RemoveBody{});
    world_->addRigidBody(ground_.get(), static_cast<short>(0x8000), static_cast<short>(-1));
    ground_.get_deleter().world = world_.get(); // in the world from here on
    ground_->setRestitution(0.88f);

    const Model& model = instance_.GetModel();
    const int boneCount = static_cast<int>(model.bones.size());
    for (const RigidBodyDef& def : model.rigidBodies) {
        Body b;
        b.bone = def.bone >= 0 && def.bone < boneCount ? def.bone : -1;
        b.mode = def.mode;
        switch (def.shape) {
        case 0: b.shape.reset(new btSphereShape(def.size.x)); break;
        case 1: b.shape.reset(new btBoxShape(btVector3(def.size.x, def.size.y, def.size.z))); break;
        case 2: b.shape.reset(new btCapsuleShape(def.size.x, def.size.y)); break;
        default: b.shape.reset(new btSphereShape(std::max(def.size.x, 0.01f))); break;
        }
        const glm::mat4 rest = glm::translate(glm::mat4(1), def.position) * EulerMatrix(def.rotation);
        const glm::vec3 bonePos = b.bone >= 0 ? model.bones[static_cast<std::size_t>(b.bone)].position
                                              : glm::vec3(0);
        b.offset = glm::translate(glm::mat4(1), -bonePos) * rest;
        b.invOffset = glm::inverse(b.offset);

        const float mass = def.mode == 0 ? 0.0f : def.mass;
        btVector3 inertia(0, 0, 0);
        if (mass != 0.0f)
            b.shape->calculateLocalInertia(mass, inertia);
        b.motion.reset(new btDefaultMotionState(ToBt(rest)));
        btRigidBody::btRigidBodyConstructionInfo ci(mass, b.motion.get(), b.shape.get(), inertia);
        b.body = WorldBody(new btRigidBody(ci), physics_detail::RemoveBody{});
        world_->addRigidBody(b.body.get(), static_cast<short>(1 << (def.group & 15)),
                             static_cast<short>(def.collisionMask));
        b.body.get_deleter().world = world_.get();
        b.body->setDamping(def.linearDamping, def.angularDamping);
        b.body->setRestitution(def.restitution);
        b.body->setFriction(def.friction);
        if (def.mode == 0)
            b.body->setCollisionFlags(b.body->getCollisionFlags() |
                                      btCollisionObject::CF_KINEMATIC_OBJECT);
        b.body->setActivationState(DISABLE_DEACTIVATION);
        bodies_.push_back(std::move(b));
    }

    const int bodyCount = static_cast<int>(bodies_.size());
    for (const JointDef& def : model.joints) {
        if (def.rigidA < 0 || def.rigidB < 0 || def.rigidA >= bodyCount ||
            def.rigidB >= bodyCount || def.rigidA == def.rigidB)
            continue;
        const RigidBodyDef& ra = model.rigidBodies[static_cast<std::size_t>(def.rigidA)];
        const RigidBodyDef& rb = model.rigidBodies[static_cast<std::size_t>(def.rigidB)];
        const glm::mat4 joint = glm::translate(glm::mat4(1), def.position) * EulerMatrix(def.rotation);
        const glm::mat4 restA = glm::translate(glm::mat4(1), ra.position) * EulerMatrix(ra.rotation);
        const glm::mat4 restB = glm::translate(glm::mat4(1), rb.position) * EulerMatrix(rb.rotation);
        const glm::mat4 frameA = glm::inverse(restA) * joint;
        const glm::mat4 frameB = glm::inverse(restB) * joint;

        auto* c = new btGeneric6DofSpringConstraint(
            *bodies_[static_cast<std::size_t>(def.rigidA)].body,
            *bodies_[static_cast<std::size_t>(def.rigidB)].body, ToBt(frameA), ToBt(frameB), true);
        Joint j;
        j.constraint = WorldConstraint(c, physics_detail::RemoveConstraint{});
        c->setLinearLowerLimit(btVector3(def.linearMin.x, def.linearMin.y, def.linearMin.z));
        c->setLinearUpperLimit(btVector3(def.linearMax.x, def.linearMax.y, def.linearMax.z));
        c->setAngularLowerLimit(btVector3(def.angularMin.x, def.angularMin.y, def.angularMin.z));
        c->setAngularUpperLimit(btVector3(def.angularMax.x, def.angularMax.y, def.angularMax.z));
        world_->addConstraint(c, false);
        j.constraint.get_deleter().world = world_.get();
        const float springs[6] = {def.springLinear.x,  def.springLinear.y,  def.springLinear.z,
                                  def.springAngular.x, def.springAngular.y, def.springAngular.z};
        bool anySpring = false;
        for (int axis = 0; axis < 6; ++axis) {
            if (springs[axis] > 0.0f) {
                c->enableSpring(axis, true);
                c->setStiffness(axis, springs[axis]);
                anySpring = true;
            }
        }
        if (anySpring)
            c->setEquilibriumPoint();

        j.a = def.rigidA;
        j.b = def.rigidB;
        const float distA = glm::length(glm::vec3(frameA[3]));
        const float distB = glm::length(glm::vec3(frameB[3]));
        glm::vec3 maxAbs;
        for (int k = 0; k < 3; ++k)
            maxAbs[k] = std::max(std::fabs(def.linearMin[k]), std::fabs(def.linearMax[k]));
        j.radiusBound = distA + distB + glm::length(maxAbs);
        joints_.push_back(std::move(j));
    }
}

// Members release everything in reverse order: joints, bodies, the ground,
// then the world and its parts.
BulletPhysics::~BulletPhysics() = default;

void physics_detail::RemoveBody::operator()(btRigidBody* body) const {
    if (world)
        world->removeRigidBody(body);
    delete body;
}

void physics_detail::RemoveConstraint::operator()(btTypedConstraint* constraint) const {
    if (world)
        world->removeConstraint(constraint);
    delete constraint;
}

void physics_detail::DeleteShape::operator()(btCollisionShape* shape) const { delete shape; }

void physics_detail::DeleteMotionState::operator()(btDefaultMotionState* motion) const { delete motion; }

// The body's state after the last fixed 1/60 s step, as MikuMikuDance reads
// it.  Not the motion state: Bullet extrapolates that along the velocity by
// the leftover time, which differs every frame, so bodies resting against
// their joints (whose velocity is never quite zero) visibly tremble.
btTransform BulletPhysics::BodyTransform(const Body& b) const { return b.body->getWorldTransform(); }

glm::mat4 BulletPhysics::FollowTransform(const Body& b) const {
    if (b.bone < 0)
        return b.offset; // unlinked: stays at its rest pose
    return instance_.Nodes()[static_cast<std::size_t>(b.bone)].global * b.offset;
}

void BulletPhysics::SyncKinematic() {
    for (auto& b : bodies_) {
        if (b.mode != 0)
            continue;
        b.motion->setWorldTransform(ToBt(FollowTransform(b)));
    }
}

void BulletPhysics::Step(float dt) {
    SyncKinematic();
    world_->stepSimulation(dt, 10, kStep);
    Readback();
}

void BulletPhysics::Readback() {
    // Joint overstretch clamp: pull a body that flew away back in range.
    for (const Joint& j : joints_) {
        btRigidBody* a = bodies_[static_cast<std::size_t>(j.a)].body.get();
        btRigidBody* b = bodies_[static_cast<std::size_t>(j.b)].body.get();
        const btVector3 pa = a->getWorldTransform().getOrigin();
        const btVector3 pb = b->getWorldTransform().getOrigin();
        const float dist = (pb - pa).length();
        if (dist - j.radiusBound < 2.0f || dist <= 0.0f)
            continue;
        btTransform t = b->getWorldTransform();
        t.setOrigin(pa + (pb - pa) * (j.radiusBound / dist));
        b->setWorldTransform(t);
        b->setLinearVelocity(btVector3(0, 0, 0));
        b->setAngularVelocity(btVector3(0, 0, 0));
        if (b->getMotionState())
            b->getMotionState()->setWorldTransform(t);
    }

    std::vector<Node>& nodes = instance_.MutableNodes();
    const Model& model = instance_.GetModel();
    // 1) body transforms become bone world transforms (MMD 0x4B25D0 part 2)
    for (auto& b : bodies_) {
        if (b.mode == 0 || b.bone < 0)
            continue;
        nodes[static_cast<std::size_t>(b.bone)].global = FromBt(BodyTransform(b)) * b.invOffset;
    }
    // 2) local transforms relative to the parent (part 3).  Mode 2 keeps the
    // physics rotation but sits at its rest offset from the parent, so it
    // follows a swinging parent instead of the animated position.
    for (auto& b : bodies_) {
        if (b.mode == 0 || b.bone < 0)
            continue;
        Node& n = nodes[static_cast<std::size_t>(b.bone)];
        const int parent = model.bones[static_cast<std::size_t>(b.bone)].parent;
        n.local = parent >= 0 ? glm::inverse(nodes[static_cast<std::size_t>(parent)].global) * n.global : n.global;
        if (b.mode == 2) {
            const glm::quat r = glm::normalize(glm::quat_cast(glm::mat3(n.local)));
            n.local = glm::translate(glm::mat4(1), n.offset) * glm::mat4_cast(r);
        }
    }
    instance_.UpdateAllGlobals();
}

void BulletPhysics::Reset() {
    for (auto& b : bodies_) {
        const btTransform t = ToBt(FollowTransform(b));
        b.motion->setWorldTransform(t);
        b.body->setWorldTransform(t);
        b.body->setInterpolationWorldTransform(t);
        b.body->setLinearVelocity(btVector3(0, 0, 0));
        b.body->setAngularVelocity(btVector3(0, 0, 0));
        b.body->setInterpolationLinearVelocity(btVector3(0, 0, 0));
        b.body->setInterpolationAngularVelocity(btVector3(0, 0, 0));
        b.body->clearForces();
    }
    world_->getBroadphase()->resetPool(dispatcher_.get());
    solver_->reset();
    for (int i = 0; i < 3; ++i) {
        SyncKinematic();
        world_->stepSimulation(kStep, 1, kStep);
    }
    Readback();
}

} // namespace FFD_PHYSICS_NS

std::unique_ptr<ModelPhysics> FFD_PHYSICS_FACTORY(ModelInstance& instance) {
    return std::make_unique<FFD_PHYSICS_NS::BulletPhysics>(instance);
}

} // namespace mds
