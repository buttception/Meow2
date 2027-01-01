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
#include <cfloat>
#include <cmath>
#include <map>
#include <tuple>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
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

/// @brief A character: its description, where it is, and what its last move found.
struct CharacterRecord
{
    CharacterDesc desc{};
    b2Capsule capsule{};         ///< Relative to its feet.
    b2QueryFilter sweepFilter{}; ///< For b2World_CastMover: solid shapes that block its layer (the upper mask bits).
    b2QueryFilter shapeFilter{}; ///< For everything else: every shape its layer collides with (callbacks sort them).
    float minGroundY = 0.0F;     ///< cos(maxSlope): the least a normal's Y may be to stand on.
    Math::Vec2 position{};       ///< Its feet.
    Math::Vec2 velocity{};       ///< What the last move achieved.
    GroundState ground = GroundState::InAir;
    Math::Vec2 groundVelocity{};
};

/// @brief The most planes a character gathers in one place; more are rare (a corner of a few shapes).
constexpr int c_maxMoverPlanes = 16;

/// @brief The collision planes gathered around a character, for b2SolvePlanes, and the shapes they came from.
struct MoverPlanes
{
    std::array<b2CollisionPlane, c_maxMoverPlanes> planes{};
    std::array<b2ShapeId, c_maxMoverPlanes> shapes{};
    int count = 0;
};

/// @brief What's under a character's feet. Plain data.
struct GroundProbe
{
    GroundState state = GroundState::InAir;
    b2ShapeId shape = b2_nullShapeId; ///< What it stands on (OnGround or OnSteepGround).
    Math::Vec2 feet{};                ///< Where the feet were probed from.
    Math::Vec2 rest{};                ///< OnGround: where the feet just touch the ground, straight above or below.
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
    std::unordered_set<std::uint64_t> joints;            ///< Our joints, packed; a body's leave with it.
    b2BodyId worldAnchor{};                              ///< A static body with no shapes: joints' "world" end.
    std::map<std::uint64_t, CharacterRecord> characters; ///< By CharacterId::value.
    std::uint64_t nextCharacter = 1;                     ///< Never reused, so an old id stays refused.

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

    /// @brief The static body joints to the world hold on to, made the first time one is asked for.
    b2BodyId anchorBody()
    {
        if (!b2Body_IsValid(worldAnchor))
        {
            const b2BodyDef def = b2DefaultBodyDef(); // static, at the origin, no shapes: nothing collides with it
            worldAnchor = b2CreateBody(world, &def);
        }
        return worldAnchor;
    }

    [[nodiscard]] CharacterRecord& character(CharacterId id)
    {
        const auto found = characters.find(id.value);
        MEOW2_ASSERT(found != characters.end(), "the character isn't in this world");
        return found->second;
    }

    [[nodiscard]] const CharacterRecord& character(CharacterId id) const
    {
        const auto found = characters.find(id.value);
        MEOW2_ASSERT(found != characters.end(), "the character isn't in this world");
        return found->second;
    }

    // The character mover (moveCharacter()), in the order it uses them.
    void collidePlanes(const CharacterRecord& mover, Math::Vec2 position, MoverPlanes& planes) const;
    [[nodiscard]] float sweep(const CharacterRecord& mover, Math::Vec2 position, Math::Vec2 delta) const;
    [[nodiscard]] Math::Vec2 slide(const CharacterRecord& mover, Math::Vec2 position, Math::Vec2 delta,
                                   MoverPlanes& planes) const;
    [[nodiscard]] bool walkable(const CharacterRecord& mover, Math::Vec2 feet, b2Vec2 normal) const;
    [[nodiscard]] GroundProbe probeGround(const CharacterRecord& mover, Math::Vec2 position) const;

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
    // Characters' sweeps (b2World_CastMover) take no callback, so what they see is chosen by bits: the upper 32 bits
    // of a shape's mask say which layers' characters it blocks (categories use only the lower 32, so bodies never
    // match on them). Sensors and one-way platforms block none there: the character skips sensors, and handles one-way
    // platforms itself, since whether one holds depends on the direction.
    if (!bodyDesc.sensor && !bodyDesc.oneWay)
    {
        def.filter.maskBits |= def.filter.maskBits << 32U;
    }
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
    // Box2D destroys the body's joints with it: forget them.
    std::vector<b2JointId> joints(static_cast<std::size_t>(b2Body_GetJointCount(found->second->handle)));
    b2Body_GetJoints(found->second->handle, joints.data(), static_cast<int>(joints.size()));
    for (const b2JointId joint : joints)
    {
        m_impl->joints.erase(packId(joint));
    }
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

void PhysicsWorld2D::addAngularImpulse(BodyId body, float impulse)
{
    b2Body_ApplyAngularImpulse(m_impl->handle(body), impulse, true);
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

// --- Joints -------------------------------------------------------------------------------------------------------

namespace
{
/// @brief The joint a packed JointId names (packId() backwards).
b2JointId unpackJoint(std::uint64_t value)
{
    b2JointId id{};
    id.index1 = static_cast<std::int32_t>(static_cast<std::uint32_t>(value & 0xFFFFFFFFU));
    id.generation = static_cast<std::uint16_t>((value >> 32U) & 0xFFFFU);
    id.world0 = static_cast<std::uint16_t>((value >> 48U) & 0xFFFFU);
    return id;
}

/// @brief A joint frame on a body: at a world point, turned to a world rotation, in the body's local space.
b2Transform frameOn(b2BodyId body, Math::Vec2 point, b2Rot rotation)
{
    return b2Transform{.p = b2Body_GetLocalPoint(body, b2ToPos(toB2(point))),
                       .q = b2InvMulRot(b2Body_GetRotation(body), rotation)};
}
} // namespace

Result<JointId> PhysicsWorld2D::createJoint(const JointDesc& desc)
{
    if (Result<void> valid = validateJointDesc(desc); !valid)
    {
        return Unexpected<Error>{valid.error()};
    }
    if (!contains(desc.bodyA) || (isSet(desc.bodyB) && !contains(desc.bodyB)))
    {
        return fail(ErrorCode::InvalidArgument, "a joint's body isn't in this world");
    }
    const b2BodyId a = m_impl->handle(desc.bodyA);
    const b2BodyId b = isSet(desc.bodyB) ? m_impl->handle(desc.bodyB) : m_impl->anchorBody();
    if (b2Body_GetType(a) != b2_dynamicBody && b2Body_GetType(b) != b2_dynamicBody)
    {
        return fail(ErrorCode::InvalidArgument, "a joint needs a dynamic body: neither of these is moved by forces");
    }

    // Both frames start lined up in world space, so a hinge's angle and a slider's position count from 0 here. A
    // slider moves along its frames' X axis, so theirs is turned onto the axis.
    b2Rot rotation = b2Rot_identity;
    if (desc.type == JointType::Slider)
    {
        rotation = b2MakeRotFromUnitVector(b2Normalize(toB2(desc.axis)));
    }
    // Each type's defaults fill the rest of its base (event thresholds, draw scale). Box2D measures its body B
    // against its body A, and ours measures body A against body B (or the world), so they go in the other way round:
    // a slider's position is then how far our A has moved along the axis, a hinge's angle how far it has turned.
    const auto place = [&](b2JointDef& base)
    {
        base.bodyIdA = b;
        base.bodyIdB = a;
        base.localFrameA = frameOn(b, desc.type == JointType::Distance ? desc.anchorB : desc.anchor, rotation);
        base.localFrameB = frameOn(a, desc.anchor, rotation);
        base.collideConnected = desc.collideConnected;
    };

    b2JointId joint{};
    switch (desc.type)
    {
        case JointType::Fixed:
        {
            b2WeldJointDef def = b2DefaultWeldJointDef();
            place(def.base); // stiffness 0: rigid
            joint = b2CreateWeldJoint(m_impl->world, &def);
            break;
        }
        case JointType::Hinge:
        {
            b2RevoluteJointDef def = b2DefaultRevoluteJointDef();
            place(def.base);
            def.enableLimit = desc.limited;
            def.lowerAngle = desc.minLimit;
            def.upperAngle = desc.maxLimit;
            joint = b2CreateRevoluteJoint(m_impl->world, &def);
            break;
        }
        case JointType::Slider:
        {
            b2PrismaticJointDef def = b2DefaultPrismaticJointDef();
            place(def.base);
            def.enableLimit = desc.limited;
            def.lowerTranslation = desc.minLimit;
            def.upperTranslation = desc.maxLimit;
            joint = b2CreatePrismaticJoint(m_impl->world, &def);
            break;
        }
        case JointType::Distance:
        {
            b2DistanceJointDef def = b2DefaultDistanceJointDef();
            place(def.base);
            const b2Vec2 apart = b2Sub(toB2(desc.anchorB), toB2(desc.anchor));
            def.length = std::clamp(b2Length(apart), desc.minLimit, desc.maxLimit);
            def.minLength = desc.minLimit;
            def.maxLength = desc.maxLimit;
            def.enableLimit = true;
            // A rod (min = max) is Box2D's rigid distance joint. A range is its spring with no stiffness, which
            // leaves the distance free between the limits: a rope.
            def.enableSpring = desc.minLimit < desc.maxLimit;
            def.hertz = 0.0F;
            def.dampingRatio = 0.0F;
            joint = b2CreateDistanceJoint(m_impl->world, &def);
            break;
        }
    }
    if (!b2Joint_IsValid(joint))
    {
        return fail(ErrorCode::OutOfMemory, "Box2D couldn't make the joint");
    }
    b2Body_SetAwake(a, true);
    if (b2Body_GetType(b) == b2_dynamicBody)
    {
        b2Body_SetAwake(b, true);
    }
    m_impl->joints.insert(packId(joint));
    return JointId{packId(joint)};
}

void PhysicsWorld2D::destroyJoint(JointId joint)
{
    if (!contains(joint))
    {
        return;
    }
    m_impl->joints.erase(joint.value);
    b2DestroyJoint(unpackJoint(joint.value));
}

bool PhysicsWorld2D::contains(JointId joint) const
{
    return joint.value != 0 && m_impl->joints.contains(joint.value) && b2Joint_IsValid(unpackJoint(joint.value));
}

// --- Characters ---------------------------------------------------------------------------------------------------
//
// Box2D's mover functions do the hard part (Erin Catto's "geometric mover", samples/geometric_mover.cpp): gather the
// planes of what the capsule touches (b2World_CollideMover), find the movement closest to the wanted one that
// leaves every plane behind (b2SolvePlanes), then sweep the capsule along it so it can't pass through anything thin
// (b2World_CastMover), a few times over. Around that: ground that's too steep is a wall to walking, steps are
// climbed by trying the move again from higher up, the feet are kept on the ground going down, one-way platforms
// hold only from above, and dynamic bodies walked into get a nudge.

namespace
{
/// @brief How many collide-solve-sweep rounds a move takes at most (the sample's 5).
constexpr int c_moverIterations = 5;

/// @brief A move shorter than this ends the rounds early, metres.
constexpr float c_moverTolerance = 0.01F;

/// @brief How far below its feet a character looks for ground, metres: a little more than the gap Box2D's sweeps
///        leave (a linear slop), so a character standing still stays on the ground.
constexpr float c_groundProbe = 0.05F;

/// @brief A normal whose Y is at most this is a wall or a ceiling, not ground, even steep ground.
constexpr float c_minSteepY = 0.05F;

/// @brief How far inside the edge of a surface the capsule touches at a corner its slope is read, metres.
constexpr float c_edgeInset = 0.02F;

/// @brief How far above and below that point the ray that reads it reaches, metres.
constexpr float c_edgeReach = 0.05F;

/// @brief Whether a one-way platform's shape holds something on that side of it.
/// @param shape  The platform's shape.
/// @param normal From the platform towards the thing.
bool oneWayHolds(b2ShapeId shape, b2Vec2 normal)
{
    const auto* body = static_cast<const BodyRecord*>(b2Shape_GetUserData(shape));
    if (body == nullptr || !body->oneWay)
    {
        return true;
    }
    const b2Vec2 up = b2RotateVector(b2Body_GetRotation(body->handle), toB2(body->oneWayUp));
    return b2Dot(normal, up) >= c_oneWayMinCos;
}

/// @brief Whether a shape is a one-way platform's.
bool isOneWay(b2ShapeId shape)
{
    const auto* body = static_cast<const BodyRecord*>(b2Shape_GetUserData(shape));
    return body != nullptr && body->oneWay;
}
} // namespace

void PhysicsWorld2D::Impl::collidePlanes(const CharacterRecord& mover, Math::Vec2 position, MoverPlanes& planes) const
{
    planes.count = 0;
    const auto gather = [](b2ShapeId shape, const b2PlaneResult* result, void* context) -> bool
    {
        auto& out = *static_cast<MoverPlanes*>(context);
        if (b2Shape_IsSensor(shape) || !oneWayHolds(shape, result->plane.normal))
        {
            return true; // sensors don't block; a one-way platform only from its up side
        }
        if (out.count < c_maxMoverPlanes)
        {
            out.planes[static_cast<std::size_t>(out.count)] =
                b2CollisionPlane{.plane = result->plane, .pushLimit = FLT_MAX, .push = 0.0F, .clipVelocity = true};
            out.shapes[static_cast<std::size_t>(out.count)] = shape;
            ++out.count;
        }
        return true;
    };
    b2World_CollideMover(world, b2ToPos(toB2(position)), &mover.capsule, mover.shapeFilter, gather, &planes);
}

float PhysicsWorld2D::Impl::sweep(const CharacterRecord& mover, Math::Vec2 position, Math::Vec2 delta) const
{
    const b2Pos origin = b2ToPos(toB2(position));
    float fraction = b2World_CastMover(world, origin, &mover.capsule, toB2(delta), mover.sweepFilter);

    // One-way platforms aren't in the sweep's filter: they stop the capsule only coming onto their up side. Shapes
    // it already overlaps are let through, as b2World_CastMover does, so a character halfway up through one carries
    // on (the planes lift it out once it's mostly above).
    struct OneWay
    {
        float fraction;
        b2Vec2 delta;
    };
    OneWay oneWay{.fraction = fraction, .delta = toB2(delta)};
    const auto onto = [](b2ShapeId shape, b2Pos /*point*/, b2Vec2 normal, float hitFraction, void* context) -> float
    {
        auto& self = *static_cast<OneWay*>(context);
        if (!isOneWay(shape) || hitFraction <= 0.0F || b2Shape_IsSensor(shape) || !oneWayHolds(shape, normal) ||
            b2Dot(self.delta, normal) >= 0.0F)
        {
            return -1.0F; // not in the way: keep looking
        }
        self.fraction = std::min(self.fraction, hitFraction);
        return hitFraction;
    };
    const b2Vec2 centres[2] = {mover.capsule.center1, mover.capsule.center2};
    const b2ShapeProxy proxy = b2MakeProxy(centres, 2, mover.capsule.radius);
    b2World_CastShape(world, origin, &proxy, toB2(delta), mover.shapeFilter, onto, &oneWay);
    return oneWay.fraction;
}

Math::Vec2 PhysicsWorld2D::Impl::slide(const CharacterRecord& mover, Math::Vec2 position, Math::Vec2 delta,
                                       MoverPlanes& planes) const
{
    const b2Vec2 start = toB2(position);
    const b2Vec2 target = b2Add(start, toB2(delta));
    b2Vec2 at = start;
    for (int round = 0; round < c_moverIterations; ++round)
    {
        collidePlanes(mover, fromB2(at), planes);
        // Ground too steep to stand on is also a wall to walking: a vertical plane beside it stops the capsule from
        // being pushed up it sideways, while the real plane still lets it slide down.
        std::array<b2CollisionPlane, 2 * c_maxMoverPlanes> solved{};
        int count = 0;
        for (int i = 0; i < planes.count; ++i)
        {
            solved[static_cast<std::size_t>(count++)] = planes.planes[static_cast<std::size_t>(i)];
            const b2Plane plane = planes.planes[static_cast<std::size_t>(i)].plane;
            if (plane.normal.y > c_minSteepY && !walkable(mover, fromB2(at), plane.normal))
            {
                b2CollisionPlane wall = planes.planes[static_cast<std::size_t>(i)];
                wall.plane.normal = b2Normalize(b2Vec2{plane.normal.x, 0.0F});
                wall.clipVelocity = false;
                solved[static_cast<std::size_t>(count++)] = wall;
            }
        }
        const b2PlaneSolverResult result = b2SolvePlanes(b2Sub(target, at), solved.data(), count);
        const float fraction = sweep(mover, fromB2(at), fromB2(result.delta));
        const b2Vec2 moved = b2MulSV(fraction, result.delta);
        at = b2Add(at, moved);
        if (b2LengthSquared(moved) < c_moverTolerance * c_moverTolerance)
        {
            break;
        }
    }
    collidePlanes(mover, fromB2(at), planes); // where it ended, for the caller
    return fromB2(at);
}

bool PhysicsWorld2D::Impl::walkable(const CharacterRecord& mover, Math::Vec2 feet, b2Vec2 normal) const
{
    if (normal.y >= mover.minGroundY)
    {
        return true;
    }
    if (normal.y <= c_minSteepY)
    {
        return false;
    }
    // A round end resting on a corner gets a slanted normal from it whatever the ground beyond is like: the edge of
    // a step, or of a ledge it stands half off. The corner counts as the ground it's the edge of, when it's no higher
    // than a step, so the capsule rolls up over low steps and stands on ledges; a ray just inside the edge reads that
    // ground's own slope. A real slope gives the ray its own steep normal.
    const float radius = mover.desc.radius;
    if (radius * (1.0F - normal.y) > mover.desc.stepHeight + c_moverTolerance)
    {
        return false;
    }
    const float inward = normal.x > 0.0F ? -c_edgeInset : c_edgeInset;
    const b2Vec2 touch{feet.x - normal.x * radius + inward, feet.y + radius - normal.y * radius + c_edgeReach};
    struct Closest
    {
        float fraction = 2.0F;
        b2Vec2 normal{};
    };
    Closest closest;
    const auto keep = [](b2ShapeId shape, b2Pos /*point*/, b2Vec2 hitNormal, float fraction, void* context) -> float
    {
        auto& self = *static_cast<Closest*>(context);
        if (b2Shape_IsSensor(shape) || !oneWayHolds(shape, hitNormal))
        {
            return -1.0F; // not ground: keep looking
        }
        if (fraction < self.fraction)
        {
            self = Closest{.fraction = fraction, .normal = hitNormal};
        }
        return fraction;
    };
    b2World_CastRay(world, b2ToPos(touch), b2Vec2{0.0F, -2.0F * c_edgeReach}, mover.shapeFilter, keep, &closest);
    return closest.fraction <= 1.0F && closest.normal.y >= mover.minGroundY;
}

GroundProbe PhysicsWorld2D::Impl::probeGround(const CharacterRecord& mover, Math::Vec2 position) const
{
    // The planes the capsule would touch a little lower down: ground it can walk on wins over steep ground, and the
    // flattest of each kind says what it stands on.
    const Math::Vec2 lowered{position.x, position.y - c_groundProbe};
    MoverPlanes planes;
    collidePlanes(mover, lowered, planes);
    GroundProbe probe;
    probe.feet = position;
    probe.rest = position;
    float best = c_minSteepY;
    float lift = -FLT_MAX;
    for (int i = 0; i < planes.count; ++i)
    {
        const b2Plane plane = planes.planes[static_cast<std::size_t>(i)].plane;
        if (plane.normal.y <= c_minSteepY)
        {
            continue;
        }
        const GroundState state =
            walkable(mover, lowered, plane.normal) ? GroundState::OnGround : GroundState::OnSteepGround;
        if (state == GroundState::OnGround)
        {
            // How far up from `lowered` the feet must be to just touch it (the offset is how deep it reaches in).
            lift = std::max(lift, plane.offset / plane.normal.y);
        }
        const bool better = (state == GroundState::OnGround && probe.state != GroundState::OnGround) ||
                            (state == probe.state && plane.normal.y > best) || probe.state == GroundState::InAir;
        if (!better)
        {
            continue;
        }
        best = plane.normal.y;
        probe.state = state;
        probe.shape = planes.shapes[static_cast<std::size_t>(i)];
    }
    if (probe.state == GroundState::OnGround)
    {
        probe.rest = Math::Vec2{position.x, lowered.y + lift};
    }
    return probe;
}

Result<CharacterId> PhysicsWorld2D::createCharacter(const CharacterDesc& desc)
{
    if (Result<void> valid = validateCharacterDesc(desc, m_impl->desc.layerCount); !valid)
    {
        return Unexpected<Error>{valid.error()};
    }
    CharacterRecord record;
    record.desc = desc;
    record.capsule = b2Capsule{.center1 = b2Vec2{0.0F, desc.radius},
                               .center2 = b2Vec2{0.0F, desc.height - desc.radius},
                               .radius = desc.radius};
    const std::uint64_t layers = m_impl->filterOf(desc.layer).maskBits;
    record.sweepFilter = b2QueryFilter{.categoryBits = std::uint64_t{1} << (32U + desc.layer), .maskBits = layers};
    record.shapeFilter = b2QueryFilter{.categoryBits = std::uint64_t{1} << desc.layer, .maskBits = layers};
    record.minGroundY = std::cos(desc.maxSlope);
    record.position = desc.position;
    const CharacterId id{m_impl->nextCharacter++};
    m_impl->characters.emplace(id.value, record);
    return id;
}

void PhysicsWorld2D::destroyCharacter(CharacterId character)
{
    m_impl->characters.erase(character.value);
}

bool PhysicsWorld2D::contains(CharacterId character) const
{
    return m_impl->characters.contains(character.value);
}

void PhysicsWorld2D::moveCharacter(CharacterId character, Math::Vec2 velocity, float seconds)
{
    MEOW2_ASSERT(seconds > 0.0F, "a move must be longer than 0");
    Impl& impl = *m_impl;
    CharacterRecord& mover = impl.character(character);
    const Math::Vec2 start = mover.position;
    const bool wasOnGround = mover.ground == GroundState::OnGround;
    const Math::Vec2 delta{velocity.x * seconds, velocity.y * seconds};
    MoverPlanes planes;
    Math::Vec2 at = impl.slide(mover, start, delta, planes);

    // A step: walking on the ground got blocked. Try the same walk from up to the step height higher, then down
    // again; keep it if that lands on ground and gets further.
    const float stepHeight = mover.desc.stepHeight;
    if (wasOnGround && stepHeight > 0.0F && std::abs(delta.x) > 1e-4F &&
        std::abs(at.x - start.x) < std::abs(delta.x) * 0.9F)
    {
        const float up = stepHeight * impl.sweep(mover, start, Math::Vec2{0.0F, stepHeight});
        MoverPlanes stepPlanes;
        const Math::Vec2 across =
            impl.slide(mover, Math::Vec2{start.x, start.y + up}, Math::Vec2{delta.x, 0.0F}, stepPlanes);
        const float drop = up + c_groundProbe;
        const float down = drop * impl.sweep(mover, across, Math::Vec2{0.0F, -drop});
        const Math::Vec2 landed{across.x, across.y - down};
        if (down < drop && impl.probeGround(mover, landed).state == GroundState::OnGround &&
            std::abs(landed.x - start.x) > std::abs(at.x - start.x) + 1e-3F)
        {
            at = landed;
            impl.collidePlanes(mover, at, planes);
        }
    }

    GroundProbe ground = impl.probeGround(mover, at);
    // Keeping to the ground: walking off the top of a slope or down a step, it follows the ground down (up to the
    // step height) rather than flying off and landing a moment later.
    if (wasOnGround && ground.state != GroundState::OnGround && velocity.y <= 0.0F && stepHeight > 0.0F)
    {
        const float down = stepHeight * impl.sweep(mover, at, Math::Vec2{0.0F, -stepHeight});
        const Math::Vec2 lower{at.x, at.y - down};
        if (const GroundProbe below = impl.probeGround(mover, lower); below.state == GroundState::OnGround)
        {
            at = lower;
            ground = below;
            impl.collidePlanes(mover, at, planes);
        }
    }

    // Nudging dynamic bodies it walked into: an impulse as if its mass bumped them at the speed it was faster than
    // them by, through their centre (Box2D's mover planes carry no world contact point). A crate it keeps walking
    // into ends up going its speed, not faster.
    for (int i = 0; i < planes.count; ++i)
    {
        const b2ShapeId shape = planes.shapes[static_cast<std::size_t>(i)];
        const b2BodyId body = b2Shape_GetBody(shape);
        const b2Vec2 normal = planes.planes[static_cast<std::size_t>(i)].plane.normal;
        if (b2Body_GetType(body) != b2_dynamicBody)
        {
            continue;
        }
        const float into = -b2Dot(b2Sub(toB2(velocity), b2Body_GetLinearVelocity(body)), normal);
        if (into > 0.0F)
        {
            b2Body_ApplyLinearImpulseToCenter(body, b2MulSV(-mover.desc.mass * into, normal), true);
        }
    }

    mover.ground = ground.state;
    mover.groundVelocity = Math::Vec2{};
    if (ground.state != GroundState::InAir && b2Shape_IsValid(ground.shape))
    {
        const b2BodyId body = b2Shape_GetBody(ground.shape);
        if (b2Body_GetType(body) != b2_staticBody)
        {
            mover.groundVelocity = fromB2(b2Body_GetWorldPointVelocity(body, b2ToPos(toB2(ground.feet))));
        }
    }
    // Moving up faster than the ground under it (a jump, or rising up through a one-way platform) leaves the ground,
    // even with it still in reach of the probe.
    if (ground.state != GroundState::InAir && velocity.y > mover.groundVelocity.y + c_moverTolerance)
    {
        mover.ground = GroundState::InAir;
        mover.groundVelocity = Math::Vec2{};
    }
    // Standing, the feet are put down on the ground: the sweeps stop short of it by a varying gap, and a landing
    // leaves it hovering by up to the probe distance.
    if (mover.ground == GroundState::OnGround)
    {
        at = ground.rest;
    }
    mover.position = at;
    mover.velocity = Math::Vec2{(at.x - start.x) / seconds, (at.y - start.y) / seconds};
}

Math::Vec2 PhysicsWorld2D::characterPosition(CharacterId character) const
{
    return m_impl->character(character).position;
}

void PhysicsWorld2D::setCharacterPosition(CharacterId character, Math::Vec2 position)
{
    m_impl->character(character).position = position;
}

Math::Vec2 PhysicsWorld2D::characterVelocity(CharacterId character) const
{
    return m_impl->character(character).velocity;
}

GroundState PhysicsWorld2D::characterGround(CharacterId character) const
{
    return m_impl->character(character).ground;
}

Math::Vec2 PhysicsWorld2D::characterGroundVelocity(CharacterId character) const
{
    return m_impl->character(character).groundVelocity;
}
} // namespace Meow2::Physics2D
