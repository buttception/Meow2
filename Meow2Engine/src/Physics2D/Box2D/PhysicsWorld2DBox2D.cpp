/// @file
/// @brief PhysicsWorld2D over Box2D v3: bodies and shapes, the step on our JobSystem, one-way platforms, queries, and
///        contact and sensor events per pair of bodies.

#include "Physics2D/PhysicsValidation2D.h"

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Profiling/Profile.h>
#include <Meow2/Physics2D/PhysicsWorld2D.h>

#include <box2d/box2d.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <map>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <utility>

namespace Meow2::Physics2D
{
namespace
{
/// @brief How far a contact's normal may lean from a one-way platform's up direction and still hold a body up:
///        cos 60Â°. Steeper contacts (a body coming from below or the side) pass through.
constexpr float c_oneWayMinCos = 0.5F;

b2Vec2 toB2(const Math::Vec2& v)
{
    return b2Vec2{v.x, v.y};
}

Math::Vec2 fromB2(b2Vec2 v)
{
    return Math::Vec2{v.x, v.y};
}

/// @brief Packs a Box2D id (index, world, generation) into 64 bits; never 0, since Box2D's index starts at 1.
template <typename Id>
std::uint64_t packId(Id id)
{
    static_assert(sizeof(id.index1) == 4 && sizeof(id.world0) == 2 && sizeof(id.generation) == 2);
    return static_cast<std::uint64_t>(static_cast<std::uint32_t>(id.index1)) |
           (static_cast<std::uint64_t>(id.generation) << 32U) | (static_cast<std::uint64_t>(id.world0) << 48U);
}

b2BodyId unpackBody(BodyId id)
{
    b2BodyId body{};
    body.index1 = static_cast<std::int32_t>(id.value & 0xFFFFFFFFU);
    body.generation = static_cast<std::uint16_t>((id.value >> 32U) & 0xFFFFU);
    body.world0 = static_cast<std::uint16_t>(id.value >> 48U);
    return body;
}

/// @brief Our own record of a body: what Box2D doesn't keep for us, and what its callbacks read (through the shapes'
///        user data) while a step runs on several threads, so it's never written during a step.
struct BodyRecord
{
    b2BodyId handle{};                 ///< Box2D's body.
    BodyId id{};                       ///< Ours.
    std::uint64_t userData = 0;        ///< BodyDesc::userData.
    bool oneWay = false;               ///< BodyDesc::oneWay.
    Math::Vec2 oneWayUp{};             ///< BodyDesc::oneWayUp, normalised, local.
    std::vector<std::uint64_t> shapes; ///< Its shapes, packed.
};

/// @brief Whether a contact between two shapes holds, as far as one-way platforms go (see c_oneWayMinCos).
/// @param normal The contact normal, from a's shape towards b's.
bool oneWayAllows(const BodyRecord* a, const BodyRecord* b, b2Vec2 normal)
{
    if (a == nullptr || b == nullptr || a->oneWay == b->oneWay)
    {
        return true; // two platforms (or none) collide as usual
    }
    const BodyRecord& platform = a->oneWay ? *a : *b;
    // The normal from the platform towards the other body.
    const b2Vec2 out = a->oneWay ? normal : b2Vec2{-normal.x, -normal.y};
    const b2Vec2 up = b2RotateVector(b2Body_GetRotation(platform.handle), toB2(platform.oneWayUp));
    return out.x * up.x + out.y * up.y >= c_oneWayMinCos;
}

/// @brief Box2D's pre-solve hook, on worker threads: drops a one-way platform's contact points that would hold a body
///        from below or the side. Reads only what doesn't change during a step.
void preSolve(b2ShapeId shapeA, b2ShapeId shapeB, b2Manifold* manifold, void* /*context*/)
{
    const auto* a = static_cast<const BodyRecord*>(b2Shape_GetUserData(shapeA));
    const auto* b = static_cast<const BodyRecord*>(b2Shape_GetUserData(shapeB));
    if (!oneWayAllows(a, b, manifold->normal))
    {
        manifold->pointCount = 0;
    }
}

/// @brief The same for continuous collision (a fast body's time of impact): false lets it pass.
bool preContinuous(b2ShapeId shapeA, b2ShapeId shapeB, b2Pos /*point*/, b2Vec2 normal, void* /*context*/)
{
    const auto* a = static_cast<const BodyRecord*>(b2Shape_GetUserData(shapeA));
    const auto* b = static_cast<const BodyRecord*>(b2Shape_GetUserData(shapeB));
    return oneWayAllows(a, b, normal);
}

/// @brief A pair of bodies, the smaller id first.
using PairKey = std::pair<std::uint64_t, std::uint64_t>;

PairKey orderedPair(BodyId a, BodyId b)
{
    return a.value < b.value ? PairKey{a.value, b.value} : PairKey{b.value, a.value};
}

/// @brief A convex shape's points (world space) for a query proxy.
struct ProxyPoints
{
    std::array<b2Vec2, B2_MAX_POLYGON_VERTICES> points{};
    int count = 0;
    float radius = 0.0F;
};
} // namespace

/// @brief The Box2D world and our records around it.
struct PhysicsWorld2D::Impl
{
    Jobs::JobSystem& jobs;
    Log::Logger& log;
    PhysicsWorldDesc desc;
    b2WorldId world{};
    /// Box2D's tasks of the step running: a slot each, so the pointers handed to Box2D stay valid; emptied after it.
    std::vector<Jobs::Job> tasks;
    std::atomic<std::uint32_t> taskCount{0};
    std::unordered_map<std::uint64_t, std::unique_ptr<BodyRecord>> bodies; ///< By BodyId::value.
    std::unordered_map<std::uint64_t, BodyId> shapeBodies;                 ///< Packed shape id â†’ body.
    std::map<PairKey, std::uint32_t> touching; ///< Pairs of bodies touching: how many pairs of their shapes do.
    std::map<PairKey, std::uint32_t> sensing;  ///< (sensor, other): how many shape pairs overlap.
    std::vector<ContactEvent> contactEvents;
    std::vector<SensorEvent> sensorEvents;
    std::vector<ContactEvent> pendingContactEnds; ///< Ends from destroyBody(), reported with the next step.
    std::vector<SensorEvent> pendingSensorEnds;

    Impl(const PhysicsWorldDeps& deps, const PhysicsWorldDesc& worldDesc)
        : jobs(deps.jobs)
        , log(deps.log)
        , desc(worldDesc)
        , tasks(B2_MAX_TASKS)
    {
    }

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    ~Impl()
    {
        if (b2World_IsValid(world))
        {
            b2DestroyWorld(world);
        }
    }

    /// @brief Box2D starts a task: on any job thread, or here at once if every slot is taken (Box2D never asks for
    ///        more than B2_MAX_TASKS in a step).
    static void* enqueueTask(b2TaskCallbackFcn* task, void* taskContext, void* userContext)
    {
        Impl& self = *static_cast<Impl*>(userContext);
        const std::uint32_t slot = self.taskCount.fetch_add(1);
        if (slot >= self.tasks.size())
        {
            task(taskContext);
            return nullptr; // done: Box2D won't ask to finish it
        }
        self.tasks[slot] = self.jobs.run([task, taskContext] { task(taskContext); });
        return &self.tasks[slot];
    }

    /// @brief Box2D waits for a task: the calling thread runs other jobs meanwhile.
    static void finishTask(void* userTask, void* userContext)
    {
        Impl& self = *static_cast<Impl*>(userContext);
        self.jobs.wait(*static_cast<Jobs::Job*>(userTask));
    }

    [[nodiscard]] const BodyRecord& record(BodyId body) const
    {
        const auto found = bodies.find(body.value);
        MEOW2_ASSERT(found != bodies.end(), "the body isn't in this world");
        return *found->second;
    }

    [[nodiscard]] b2BodyId handle(BodyId body) const
    {
        return record(body).handle;
    }

    /// @brief The body a shape belongs to, or an empty id for a shape that's gone (a destroyed body's).
    [[nodiscard]] BodyId bodyOf(b2ShapeId shape) const
    {
        const auto found = shapeBodies.find(packId(shape));
        return found != shapeBodies.end() ? found->second : BodyId{};
    }

    /// @brief The collision filter of a layer: one category bit, and the layers it collides with both ways.
    [[nodiscard]] b2Filter filterOf(CollisionLayer layer) const
    {
        b2Filter filter = b2DefaultShapeDef().filter;
        filter.categoryBits = std::uint64_t{1} << layer;
        filter.maskBits = 0;
        for (std::uint32_t other = 0; other < desc.layerCount; ++other)
        {
            if (layersCollide(desc, layer, other))
            {
                filter.maskBits |= std::uint64_t{1} << other;
            }
        }
        return filter;
    }

    /// @brief A query's filter: every category the query looks at, seen by every shape.
    static b2QueryFilter queryFilterOf(const QueryFilter& filter)
    {
        return b2QueryFilter{.categoryBits = ~std::uint64_t{0}, .maskBits = filter.layerMask};
    }

    /// @brief Whether a query's filter lets a shape through (the ignored body, sensors).
    [[nodiscard]] bool queryAccepts(b2ShapeId shape, const QueryFilter& filter) const
    {
        const BodyId body = bodyOf(shape);
        return isSet(body) && body != filter.ignore && (filter.sensors || !b2Shape_IsSensor(shape));
    }

    void addShapes(const BodyDesc& bodyDesc, BodyRecord& body);
    void collectEvents();
    void endTouches(BodyId body);
};

namespace
{
/// @brief A convex shape placed at (position, rotation) as Box2D's polygon, for bodies and compound parts. Fails only
///        for a polygon whose points Box2D can't make a hull of.
Result<b2Polygon> polygonOf(const CompoundPartShape& shape, b2Vec2 position, b2Rot rotation)
{
    if (const auto* box = std::get_if<BoxShape>(&shape))
    {
        return b2MakeOffsetBox(box->halfExtents.x, box->halfExtents.y, position, rotation);
    }
    const auto& polygon = std::get<PolygonShape>(shape);
    std::array<b2Vec2, c_maxPolygonPoints> points{};
    for (std::size_t i = 0; i < polygon.points.size(); ++i)
    {
        points[i] = toB2(polygon.points[i]);
    }
    const b2Hull hull = b2ComputeHull(points.data(), static_cast<int>(polygon.points.size()));
    if (hull.count == 0)
    {
        return fail(ErrorCode::InvalidArgument, "the polygon's points don't make a convex hull (too close together)");
    }
    return b2MakeOffsetRoundedPolygon(&hull, position, rotation, polygon.radius);
}

/// @brief Creates one convex shape on a body.
Result<void> createConvex(b2BodyId body, const b2ShapeDef& def, const CompoundPartShape& shape, b2Vec2 position,
                          b2Rot rotation)
{
    if (const auto* circle = std::get_if<CircleShape>(&shape))
    {
        const b2Circle geometry{.center = position, .radius = circle->radius};
        b2CreateCircleShape(body, &def, &geometry);
        return {};
    }
    if (const auto* capsule = std::get_if<CapsuleShape>(&shape))
    {
        const b2Vec2 axis = b2RotateVector(rotation, b2Vec2{0.0F, capsule->halfHeight});
        const b2Capsule geometry{.center1 = b2Vec2{position.x - axis.x, position.y - axis.y},
                                 .center2 = b2Vec2{position.x + axis.x, position.y + axis.y},
                                 .radius = capsule->radius};
        b2CreateCapsuleShape(body, &def, &geometry);
        return {};
    }
    Result<b2Polygon> polygon = polygonOf(shape, position, rotation);
    if (!polygon)
    {
        return Unexpected<Error>{polygon.error()};
    }
    b2CreatePolygonShape(body, &def, &*polygon);
    return {};
}

/// @brief A convex query shape's points in world space.
Result<ProxyPoints> proxyOf(const ShapeDesc& shape, Math::Vec2 position, float angle)
{
    const b2Rot rotation = b2MakeRot(angle);
    const b2Vec2 origin = toB2(position);
    ProxyPoints proxy;
    if (const auto* circle = std::get_if<CircleShape>(&shape))
    {
        proxy.points[0] = origin;
        proxy.count = 1;
        proxy.radius = circle->radius;
        return proxy;
    }
    if (const auto* capsule = std::get_if<CapsuleShape>(&shape))
    {
        const b2Vec2 axis = b2RotateVector(rotation, b2Vec2{0.0F, capsule->halfHeight});
        proxy.points[0] = b2Vec2{origin.x - axis.x, origin.y - axis.y};
        proxy.points[1] = b2Vec2{origin.x + axis.x, origin.y + axis.y};
        proxy.count = 2;
        proxy.radius = capsule->radius;
        return proxy;
    }
    const CompoundPartShape convex = std::holds_alternative<BoxShape>(shape)
                                         ? CompoundPartShape{std::get<BoxShape>(shape)}
                                         : CompoundPartShape{std::get<PolygonShape>(shape)};
    Result<b2Polygon> polygon = polygonOf(convex, origin, rotation);
    if (!polygon)
    {
        return Unexpected<Error>{polygon.error()};
    }
    for (int i = 0; i < polygon->count; ++i)
    {
        proxy.points[static_cast<std::size_t>(i)] = polygon->vertices[i];
    }
    proxy.count = polygon->count;
    proxy.radius = polygon->radius;
    return proxy;
}
} // namespace

void PhysicsWorld2D::Impl::addShapes(const BodyDesc& bodyDesc, BodyRecord& body)
{
    b2ShapeDef def = b2DefaultShapeDef();
    def.userData = &body;
    def.material.friction = bodyDesc.friction;
    def.material.restitution = bodyDesc.restitution;
    def.density = bodyDesc.density;
    def.filter = filterOf(bodyDesc.layer);
    def.isSensor = bodyDesc.sensor;
    def.enableSensorEvents = true; // seen by sensors (and, on a sensor, reporting what it sees)
    def.enableContactEvents = !bodyDesc.sensor;
    def.enablePreSolveEvents = bodyDesc.oneWay;

    std::visit(
        [&](const auto& shape)
        {
            using Shape = std::decay_t<decltype(shape)>;
            if constexpr (std::is_same_v<Shape, SegmentShape>)
            {
                const b2Segment geometry{.point1 = toB2(shape.start), .point2 = toB2(shape.end)};
                b2CreateSegmentShape(body.handle, &def, &geometry);
            }
            else if constexpr (std::is_same_v<Shape, ChainShape>)
            {
                // Box2D's chains are solid on the right of their direction; ours on the left (ground listed left to
                // right has its top solid), so the points go to Box2D backwards.
                std::vector<b2Vec2> points;
                points.reserve(shape.points.size());
                for (auto it = shape.points.rbegin(); it != shape.points.rend(); ++it)
                {
                    points.push_back(toB2(*it));
                }
                b2ChainDef chain = b2DefaultChainDef();
                chain.userData = &body;
                chain.points = points.data();
                chain.pointCount = static_cast<int>(points.size());
                chain.isLoop = shape.loop;
                // An open chain's ghosts (the neighbours Box2D smooths its ends against): straight on from each end.
                const b2Vec2 first = points.front();
                const b2Vec2 second = points[1];
                const b2Vec2 last = points.back();
                const b2Vec2 beforeLast = points[points.size() - 2];
                chain.ghost1 = b2Vec2{2.0F * first.x - second.x, 2.0F * first.y - second.y};
                chain.ghost2 = b2Vec2{2.0F * last.x - beforeLast.x, 2.0F * last.y - beforeLast.y};
                chain.materials = &def.material;
                chain.materialCount = 1;
                chain.filter = def.filter;
                chain.enableSensorEvents = true;
                b2CreateChain(body.handle, &chain);
            }
            else if constexpr (std::is_same_v<Shape, CompoundShape>)
            {
                for (const CompoundPart& part : shape.parts)
                {
                    // Checked when the body was validated, before anything was created.
                    [[maybe_unused]] const Result<void> made =
                        createConvex(body.handle, def, part.shape, toB2(part.position), b2MakeRot(part.angle));
                    MEOW2_ASSERT(made, "a compound part was validated");
                }
            }
            else
            {
                [[maybe_unused]] const Result<void> made =
                    createConvex(body.handle, def, CompoundPartShape{shape}, b2Vec2{0.0F, 0.0F}, b2Rot_identity);
                MEOW2_ASSERT(made, "the shape was validated");
            }
        },
        bodyDesc.shape);

    // Every shape the body now has (a chain makes one per segment), so events and queries find their body, and
    // Box2D's callbacks find the record (chain segments get the chain's user data from Box2D already).
    std::vector<b2ShapeId> shapes(static_cast<std::size_t>(b2Body_GetShapeCount(body.handle)));
    b2Body_GetShapes(body.handle, shapes.data(), static_cast<int>(shapes.size()));
    body.shapes.reserve(shapes.size());
    for (const b2ShapeId shape : shapes)
    {
        b2Shape_SetUserData(shape, &body);
        body.shapes.push_back(packId(shape));
        shapeBodies.emplace(packId(shape), body.id);
    }
}

void PhysicsWorld2D::Impl::endTouches(BodyId body)
{
    for (auto it = touching.begin(); it != touching.end();)
    {
        if (it->first.first == body.value || it->first.second == body.value)
        {
            pendingContactEnds.push_back(
                {.type = EventType::End, .bodyA = BodyId{it->first.first}, .bodyB = BodyId{it->first.second}});
            it = touching.erase(it);
            continue;
        }
        ++it;
    }
    for (auto it = sensing.begin(); it != sensing.end();)
    {
        if (it->first.first == body.value || it->first.second == body.value)
        {
            pendingSensorEnds.push_back(
                {.type = EventType::End, .sensor = BodyId{it->first.first}, .other = BodyId{it->first.second}});
            it = sensing.erase(it);
            continue;
        }
        ++it;
    }
}

void PhysicsWorld2D::Impl::collectEvents()
{
    contactEvents.clear();
    sensorEvents.clear();
    contactEvents.swap(pendingContactEnds);
    sensorEvents.swap(pendingSensorEnds);

    // Box2D reports pairs of shapes, in the same order on every run; we report pairs of bodies. Begins before ends:
    // a pair that swaps which shapes touch within a step keeps touching instead of ending and beginning again.
    const b2ContactEvents contacts = b2World_GetContactEvents(world);
    for (int i = 0; i < contacts.beginCount; ++i)
    {
        const b2ContactBeginTouchEvent& begin = contacts.beginEvents[i];
        const BodyId a = bodyOf(begin.shapeIdA);
        const BodyId b = bodyOf(begin.shapeIdB);
        if (!isSet(a) || !isSet(b) || a == b)
        {
            continue;
        }
        const PairKey key = orderedPair(a, b);
        if (touching[key]++ != 0)
        {
            continue;
        }
        ContactEvent event{.type = EventType::Begin, .bodyA = BodyId{key.first}, .bodyB = BodyId{key.second}};
        if (b2Contact_IsValid(begin.contactId))
        {
            const b2ContactData data = b2Contact_GetData(begin.contactId);
            const bool flipped = bodyOf(data.shapeIdA) != event.bodyA; // Box2D's A is our B
            b2Vec2 normal = data.manifold.normal;
            if (flipped)
            {
                normal = b2Vec2{-normal.x, -normal.y};
            }
            event.normal = fromB2(normal);
            if (data.manifold.pointCount > 0)
            {
                const b2Pos centre = b2Body_GetWorldCenter(b2Shape_GetBody(data.shapeIdA));
                event.point = fromB2(b2OffsetPos(centre, data.manifold.points[0].anchorA));
            }
        }
        contactEvents.push_back(event);
    }
    for (int i = 0; i < contacts.endCount; ++i)
    {
        const b2ContactEndTouchEvent& end = contacts.endEvents[i];
        const BodyId a = bodyOf(end.shapeIdA);
        const BodyId b = bodyOf(end.shapeIdB);
        const auto found = isSet(a) && isSet(b) ? touching.find(orderedPair(a, b)) : touching.end();
        if (found == touching.end())
        {
            continue; // a destroyed body's, already ended by destroyBody()
        }
        if (--found->second == 0)
        {
            contactEvents.push_back(
                {.type = EventType::End, .bodyA = BodyId{found->first.first}, .bodyB = BodyId{found->first.second}});
            touching.erase(found);
        }
    }

    const b2SensorEvents sensors = b2World_GetSensorEvents(world);
    for (int i = 0; i < sensors.beginCount; ++i)
    {
        const BodyId sensor = bodyOf(sensors.beginEvents[i].sensorShapeId);
        const BodyId other = bodyOf(sensors.beginEvents[i].visitorShapeId);
        if (!isSet(sensor) || !isSet(other) || sensor == other)
        {
            continue;
        }
        if (sensing[PairKey{sensor.value, other.value}]++ == 0)
        {
            sensorEvents.push_back({.type = EventType::Begin, .sensor = sensor, .other = other});
        }
    }
    for (int i = 0; i < sensors.endCount; ++i)
    {
        const BodyId sensor = bodyOf(sensors.endEvents[i].sensorShapeId);
        const BodyId other = bodyOf(sensors.endEvents[i].visitorShapeId);
        const auto found =
            isSet(sensor) && isSet(other) ? sensing.find(PairKey{sensor.value, other.value}) : sensing.end();
        if (found == sensing.end())
        {
            continue;
        }
        if (--found->second == 0)
        {
            sensorEvents.push_back({.type = EventType::End, .sensor = sensor, .other = other});
            sensing.erase(found);
        }
    }

    std::ranges::sort(contactEvents,
                      [](const ContactEvent& a, const ContactEvent& b)
                      {
                          return std::tuple(a.bodyA.value, a.bodyB.value, a.type) <
                                 std::tuple(b.bodyA.value, b.bodyB.value, b.type);
                      });
    std::ranges::sort(sensorEvents,
                      [](const SensorEvent& a, const SensorEvent& b)
                      {
                          return std::tuple(a.sensor.value, a.other.value, a.type) <
                                 std::tuple(b.sensor.value, b.other.value, b.type);
                      });
}

Result<std::unique_ptr<PhysicsWorld2D>> PhysicsWorld2D::create(const PhysicsWorldDeps& deps,
                                                               const PhysicsWorldDesc& desc)
{
    if (Result<void> valid = validateWorldDesc(desc); !valid)
    {
        return Unexpected<Error>{valid.error()};
    }
    auto impl = std::make_unique<Impl>(deps, desc);
    b2WorldDef def = b2DefaultWorldDef();
    def.gravity = toB2(desc.gravity);
    def.workerCount = static_cast<int>(std::min<std::uint32_t>(deps.jobs.threadCount(), B2_MAX_WORKERS));
    def.enqueueTask = &Impl::enqueueTask;
    def.finishTask = &Impl::finishTask;
    def.userTaskContext = impl.get();
    impl->world = b2CreateWorld(&def);
    if (!b2World_IsValid(impl->world))
    {
        return fail(ErrorCode::OutOfMemory, "Box2D has no room for another world (it holds 128 at most)");
    }
    b2World_SetPreSolveCallback(impl->world, preSolve, preContinuous, nullptr);
    return std::make_unique<PhysicsWorld2D>(std::move(impl));
}

PhysicsWorld2D::PhysicsWorld2D(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
}

PhysicsWorld2D::~PhysicsWorld2D() = default;

Result<BodyId> PhysicsWorld2D::createBody(const BodyDesc& desc)
{
    if (Result<void> valid = validateBodyDesc(desc, m_impl->desc.layerCount); !valid)
    {
        return Unexpected<Error>{valid.error()};
    }
    // Polygons are checked against Box2D's own hull up front, so a refused one leaves no half-made body behind.
    const auto polygonFails = [](const CompoundPartShape& shape)
    {
        return std::holds_alternative<PolygonShape>(shape) && !polygonOf(shape, b2Vec2{}, b2Rot_identity);
    };
    if (const auto* polygon = std::get_if<PolygonShape>(&desc.shape); polygon != nullptr && polygonFails(*polygon))
    {
        return Unexpected<Error>{polygonOf(*polygon, b2Vec2{}, b2Rot_identity).error()};
    }
    if (const auto* compound = std::get_if<CompoundShape>(&desc.shape))
    {
        for (const CompoundPart& part : compound->parts)
        {
            if (polygonFails(part.shape))
            {
                return fail(ErrorCode::InvalidArgument, "a compound part's polygon points don't make a convex hull");
            }
        }
    }
    if (m_impl->bodies.size() >= m_impl->desc.maxBodies)
    {
        return fail(ErrorCode::OutOfMemory, "the world holds its maxBodies already");
    }

    b2BodyDef def = b2DefaultBodyDef();
    def.type = desc.motion == MotionType::Static      ? b2_staticBody
               : desc.motion == MotionType::Kinematic ? b2_kinematicBody
                                                      : b2_dynamicBody;
    def.position = toB2(desc.position);
    def.rotation = b2MakeRot(desc.angle);
    if (desc.motion != MotionType::Static)
    {
        def.linearVelocity = toB2(desc.linearVelocity);
        def.angularVelocity = desc.angularVelocity;
    }
    def.linearDamping = desc.linearDamping;
    def.angularDamping = desc.angularDamping;
    def.gravityScale = desc.gravityScale;
    def.enableSleep = desc.allowSleep;
    def.isBullet = desc.continuous && desc.motion == MotionType::Dynamic;
    def.motionLocks.angularZ = desc.fixedRotation;

    auto record = std::make_unique<BodyRecord>();
    def.userData = record.get();
    record->handle = b2CreateBody(m_impl->world, &def);
    record->id = BodyId{packId(record->handle)};
    record->userData = desc.userData;
    record->oneWay = desc.oneWay;
    if (desc.oneWay)
    {
        const float length = std::sqrt(desc.oneWayUp.x * desc.oneWayUp.x + desc.oneWayUp.y * desc.oneWayUp.y);
        record->oneWayUp = Math::Vec2{desc.oneWayUp.x / length, desc.oneWayUp.y / length};
    }
    m_impl->addShapes(desc, *record);

    if (desc.motion == MotionType::Dynamic && desc.mass > 0.0F)
    {
        // A chosen mass: the shapes' distribution, scaled to it.
        b2MassData massData = b2Body_GetMassData(record->handle);
        const float scale = massData.mass > 0.0F ? desc.mass / massData.mass : 1.0F;
        massData.mass = desc.mass;
        massData.rotationalInertia *= scale;
        b2Body_SetMassData(record->handle, massData);
    }

    const BodyId id = record->id;
    m_impl->bodies.emplace(id.value, std::move(record));
    return id;
}

Result<void> PhysicsWorld2D::destroyBody(BodyId body)
{
    const auto found = m_impl->bodies.find(body.value);
    if (!isSet(body) || found == m_impl->bodies.end())
    {
        return fail(ErrorCode::NotFound, "the body isn't in this world");
    }
    m_impl->endTouches(body);
    for (const std::uint64_t shape : found->second->shapes)
    {
        m_impl->shapeBodies.erase(shape);
    }
    b2DestroyBody(found->second->handle);
    m_impl->bodies.erase(found);
    return {};
}

bool PhysicsWorld2D::contains(BodyId body) const
{
    return isSet(body) && m_impl->bodies.contains(body.value);
}

std::uint32_t PhysicsWorld2D::bodyCount() const
{
    return static_cast<std::uint32_t>(m_impl->bodies.size());
}

void PhysicsWorld2D::step(float seconds)
{
    MEOW2_ASSERT(seconds > 0.0F, "a step must be longer than 0");
    MEOW2_PROFILE_ZONE_NAMED("Physics2D step");
    b2World_Step(m_impl->world, seconds, static_cast<int>(m_impl->desc.subSteps));
    // Every task has been waited for: empty the slots for the next step.
    const std::uint32_t used =
        std::min<std::uint32_t>(m_impl->taskCount.exchange(0), static_cast<std::uint32_t>(m_impl->tasks.size()));
    for (std::uint32_t i = 0; i < used; ++i)
    {
        m_impl->tasks[i] = Jobs::Job{};
    }
    m_impl->collectEvents();
}

Math::Vec2 PhysicsWorld2D::position(BodyId body) const
{
    return fromB2(b2Body_GetPosition(m_impl->handle(body)));
}

float PhysicsWorld2D::angle(BodyId body) const
{
    return b2Rot_GetAngle(b2Body_GetRotation(m_impl->handle(body)));
}

void PhysicsWorld2D::setTransform(BodyId body, Math::Vec2 position, float angle)
{
    const b2BodyId handle = m_impl->handle(body);
    b2Body_SetTransform(handle, toB2(position), b2MakeRot(angle));
    b2Body_SetAwake(handle, true);
}

void PhysicsWorld2D::moveKinematic(BodyId body, Math::Vec2 position, float angle, float seconds)
{
    const b2BodyId handle = m_impl->handle(body);
    MEOW2_ASSERT(b2Body_GetType(handle) == b2_kinematicBody, "moveKinematic() takes a kinematic body");
    MEOW2_ASSERT(seconds > 0.0F, "the step must be longer than 0");
    b2WorldTransform target{};
    target.p = toB2(position);
    target.q = b2MakeRot(angle);
    b2Body_SetTargetTransform(handle, target, seconds, true);
}

Math::Vec2 PhysicsWorld2D::linearVelocity(BodyId body) const
{
    return fromB2(b2Body_GetLinearVelocity(m_impl->handle(body)));
}

void PhysicsWorld2D::setLinearVelocity(BodyId body, Math::Vec2 velocity)
{
    const b2BodyId handle = m_impl->handle(body);
    b2Body_SetLinearVelocity(handle, toB2(velocity));
    b2Body_SetAwake(handle, true);
}

float PhysicsWorld2D::angularVelocity(BodyId body) const
{
    return b2Body_GetAngularVelocity(m_impl->handle(body));
}

void PhysicsWorld2D::setAngularVelocity(BodyId body, float velocity)
{
    const b2BodyId handle = m_impl->handle(body);
    b2Body_SetAngularVelocity(handle, velocity);
    b2Body_SetAwake(handle, true);
}

void PhysicsWorld2D::addForce(BodyId body, Math::Vec2 force)
{
    b2Body_ApplyForceToCenter(m_impl->handle(body), toB2(force), true);
}

void PhysicsWorld2D::addTorque(BodyId body, float torque)
{
    b2Body_ApplyTorque(m_impl->handle(body), torque, true);
}

void PhysicsWorld2D::addImpulse(BodyId body, Math::Vec2 impulse)
{
    b2Body_ApplyLinearImpulseToCenter(m_impl->handle(body), toB2(impulse), true);
}

float PhysicsWorld2D::mass(BodyId body) const
{
    return b2Body_GetMass(m_impl->handle(body));
}

bool PhysicsWorld2D::isAwake(BodyId body) const
{
    const b2BodyId handle = m_impl->handle(body);
    return b2Body_GetType(handle) != b2_staticBody && b2Body_IsAwake(handle);
}

Math::Vec2 PhysicsWorld2D::gravity() const
{
    return fromB2(b2World_GetGravity(m_impl->world));
}

void PhysicsWorld2D::setGravity(Math::Vec2 gravity)
{
    b2World_SetGravity(m_impl->world, toB2(gravity));
}

std::optional<RayHit> PhysicsWorld2D::castRay(Math::Vec2 origin, Math::Vec2 translation,
                                              const QueryFilter& filter) const
{
    struct Closest
    {
        const Impl* impl;
        const QueryFilter* filter;
        std::optional<RayHit> hit;
    };
    Closest closest{.impl = m_impl.get(), .filter = &filter, .hit = std::nullopt};
    const auto callback = [](b2ShapeId shape, b2Pos point, b2Vec2 normal, float fraction, void* context) -> float
    {
        auto& self = *static_cast<Closest*>(context);
        if (!self.impl->queryAccepts(shape, *self.filter))
        {
            return -1.0F; // skip it, keep going
        }
        const BodyId body = self.impl->bodyOf(shape);
        // Shapes come in no fixed order: the nearest wins, and the smaller id when two are as near.
        if (!self.hit || fraction < self.hit->fraction ||
            (fraction == self.hit->fraction && body.value < self.hit->body.value))
        {
            self.hit = RayHit{.body = body,
                              .fraction = fraction,
                              .point = fromB2(point),
                              .normal = fromB2(normal),
                              .userData = self.impl->record(body).userData};
        }
        return fraction; // only nearer hits from now on
    };
    b2World_CastRay(m_impl->world, toB2(origin), toB2(translation), Impl::queryFilterOf(filter), callback, &closest);
    return closest.hit;
}

Result<std::optional<ShapeHit>> PhysicsWorld2D::castShape(const ShapeDesc& shape, Math::Vec2 position, float angle,
                                                          Math::Vec2 translation, const QueryFilter& filter) const
{
    if (Result<void> valid = validateQueryShape(shape); !valid)
    {
        return Unexpected<Error>{valid.error()};
    }
    Result<ProxyPoints> points = proxyOf(shape, position, angle);
    if (!points)
    {
        return Unexpected<Error>{points.error()};
    }
    const b2ShapeProxy proxy = b2MakeProxy(points->points.data(), points->count, points->radius);
    struct First
    {
        const Impl* impl;
        const QueryFilter* filter;
        std::optional<ShapeHit> hit;
    };
    First first{.impl = m_impl.get(), .filter = &filter, .hit = std::nullopt};
    const auto callback = [](b2ShapeId hitShape, b2Pos point, b2Vec2 normal, float fraction, void* context) -> float
    {
        auto& self = *static_cast<First*>(context);
        if (!self.impl->queryAccepts(hitShape, *self.filter))
        {
            return -1.0F;
        }
        const BodyId body = self.impl->bodyOf(hitShape);
        if (!self.hit || fraction < self.hit->fraction ||
            (fraction == self.hit->fraction && body.value < self.hit->body.value))
        {
            self.hit = ShapeHit{.body = body,
                                .fraction = fraction,
                                .point = fromB2(point),
                                .normal = fromB2(normal),
                                .userData = self.impl->record(body).userData};
        }
        return fraction;
    };
    b2World_CastShape(m_impl->world, b2Pos_zero, &proxy, toB2(translation), Impl::queryFilterOf(filter), callback,
                      &first);
    return first.hit;
}

Result<std::vector<BodyId>> PhysicsWorld2D::overlap(const ShapeDesc& shape, Math::Vec2 position, float angle,
                                                    const QueryFilter& filter) const
{
    if (Result<void> valid = validateQueryShape(shape); !valid)
    {
        return Unexpected<Error>{valid.error()};
    }
    Result<ProxyPoints> points = proxyOf(shape, position, angle);
    if (!points)
    {
        return Unexpected<Error>{points.error()};
    }
    const b2ShapeProxy proxy = b2MakeProxy(points->points.data(), points->count, points->radius);
    struct Found
    {
        const Impl* impl;
        const QueryFilter* filter;
        std::vector<BodyId> bodies;
    };
    Found found{.impl = m_impl.get(), .filter = &filter, .bodies = {}};
    const auto callback = [](b2ShapeId hitShape, void* context) -> bool
    {
        auto& self = *static_cast<Found*>(context);
        if (self.impl->queryAccepts(hitShape, *self.filter))
        {
            self.bodies.push_back(self.impl->bodyOf(hitShape));
        }
        return true; // all of them
    };
    b2World_OverlapShape(m_impl->world, b2Pos_zero, &proxy, Impl::queryFilterOf(filter), callback, &found);
    std::ranges::sort(found.bodies, [](BodyId a, BodyId b) { return a.value < b.value; });
    const auto [first, last] = std::ranges::unique(found.bodies);
    found.bodies.erase(first, last);
    return std::move(found.bodies);
}

std::span<const ContactEvent> PhysicsWorld2D::contactEvents() const
{
    return m_impl->contactEvents;
}

std::span<const SensorEvent> PhysicsWorld2D::sensorEvents() const
{
    return m_impl->sensorEvents;
}

std::uint64_t PhysicsWorld2D::userData(BodyId body) const
{
    return m_impl->record(body).userData;
}
} // namespace Meow2::Physics2D
