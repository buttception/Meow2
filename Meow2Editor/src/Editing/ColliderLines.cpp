/// @file
/// @brief colliderLines() (ColliderLines.h).

#include "Editing/ColliderLines.h"

#include "Editing/TilemapCommands.h"

#include <Meow2/Math/Scalar.h>
#include <Meow2/Math/Transform.h>
#include <Meow2/Physics2D/PhysicsComponents2D.h>
#include <Meow2/Scene/TransformHierarchy.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace Meow2::Editor
{
namespace
{
/// @brief Segments per full circle: smooth enough at any size on screen, cheap enough for many colliders.
constexpr int c_circleSegments = 32;

/// @brief Turns points in a collider's frame (the entity's position and rotation, sizes already scaled) into world
///        lines.
class Pen
{
public:
    Pen(const Math::Transform& world, std::vector<Renderer::DebugLine>& out)
        : m_position(DirectX::XMLoadFloat3(&world.position))
        , m_rotation(DirectX::XMLoadFloat4(&world.rotation))
        , m_out(out)
    {
    }

    /// @brief A line between two points of the collider's frame.
    void line(const Math::Vec3& from, const Math::Vec3& to)
    {
        m_out.push_back({.from = place(from), .to = place(to), .color = c_colliderColor});
    }

    /// @brief An arc around `center` in the plane of the unit axes `u` and `v`, from angle `from` to `to` (radians).
    void arc(const Math::Vec3& center, const Math::Vec3& u, const Math::Vec3& v, float radius, float from, float to)
    {
        const int segments = std::max(
            4, static_cast<int>(std::ceil(c_circleSegments * (to - from) / (2.0F * std::numbers::pi_v<float>))));
        const auto at = [&](float angle)
        {
            const float c = std::cos(angle) * radius;
            const float s = std::sin(angle) * radius;
            return Math::Vec3{center.x + u.x * c + v.x * s, center.y + u.y * c + v.y * s, center.z + u.z * c + v.z * s};
        };
        Math::Vec3 previous = at(from);
        for (int i = 1; i <= segments; ++i)
        {
            const Math::Vec3 next = at(from + (to - from) * static_cast<float>(i) / static_cast<float>(segments));
            line(previous, next);
            previous = next;
        }
    }

    /// @brief The twelve edges of a box between two corners of the collider's frame.
    void box(const Math::Vec3& low, const Math::Vec3& high)
    {
        const auto corner = [&](int i)
        {
            return Math::Vec3{(i & 1) != 0 ? high.x : low.x, (i & 2) != 0 ? high.y : low.y,
                              (i & 4) != 0 ? high.z : low.z};
        };
        for (int i = 0; i < 8; ++i)
        {
            for (const int bit : {1, 2, 4})
            {
                if ((i & bit) == 0)
                {
                    line(corner(i), corner(i | bit));
                }
            }
        }
    }

private:
    Math::Vec3 place(const Math::Vec3& point) const
    {
        Math::Vec3 out;
        DirectX::XMStoreFloat3(
            &out,
            DirectX::XMVectorAdd(DirectX::XMVector3Rotate(DirectX::XMLoadFloat3(&point), m_rotation), m_position));
        return out;
    }

    DirectX::XMVECTOR m_position;
    DirectX::XMVECTOR m_rotation;
    std::vector<Renderer::DebugLine>& m_out;
};

Math::Vec3 multiply(const Math::Vec3& a, const Math::Vec3& b)
{
    return {a.x * b.x, a.y * b.y, a.z * b.z};
}

/// @brief One Collider's outline (see colliderLines()).
void outline(const Physics::Collider& collider, const Math::Transform& world, const Physics::CollisionMesh* mesh,
             std::vector<Renderer::DebugLine>& out)
{
    Pen pen{world, out};
    const Math::Vec3& s = world.scale;
    const Math::Vec3 center = multiply(collider.center, s);
    constexpr float c_pi = std::numbers::pi_v<float>;
    const Math::Vec3 x{1.0F, 0.0F, 0.0F};
    const Math::Vec3 y{0.0F, 1.0F, 0.0F};
    const Math::Vec3 z{0.0F, 0.0F, 1.0F};
    switch (collider.shape)
    {
        case Physics::ColliderShape::Box:
        {
            const Math::Vec3 half = multiply(collider.size, s);
            const Math::Vec3 h{std::abs(half.x) * 0.5F, std::abs(half.y) * 0.5F, std::abs(half.z) * 0.5F};
            pen.box({center.x - h.x, center.y - h.y, center.z - h.z}, {center.x + h.x, center.y + h.y, center.z + h.z});
            return;
        }
        case Physics::ColliderShape::Sphere:
        {
            const float radius = collider.radius * std::max({std::abs(s.x), std::abs(s.y), std::abs(s.z)});
            pen.arc(center, x, y, radius, 0.0F, 2.0F * c_pi);
            pen.arc(center, y, z, radius, 0.0F, 2.0F * c_pi);
            pen.arc(center, z, x, radius, 0.0F, 2.0F * c_pi);
            return;
        }
        case Physics::ColliderShape::Capsule:
        {
            const float radius = collider.radius * std::max(std::abs(s.x), std::abs(s.z));
            const float half = std::max(0.0F, collider.height * std::abs(s.y) * 0.5F - radius);
            const Math::Vec3 top{center.x, center.y + half, center.z};
            const Math::Vec3 bottom{center.x, center.y - half, center.z};
            pen.arc(top, x, z, radius, 0.0F, 2.0F * c_pi);
            pen.arc(bottom, x, z, radius, 0.0F, 2.0F * c_pi);
            for (const Math::Vec3& side : {x, z})
            {
                const Math::Vec3 offset{side.x * radius, 0.0F, side.z * radius};
                pen.line({top.x + offset.x, top.y, top.z + offset.z},
                         {bottom.x + offset.x, bottom.y, bottom.z + offset.z});
                pen.line({top.x - offset.x, top.y, top.z - offset.z},
                         {bottom.x - offset.x, bottom.y, bottom.z - offset.z});
                pen.arc(top, side, y, radius, 0.0F, c_pi);           // the top cap
                pen.arc(bottom, side, y, radius, c_pi, 2.0F * c_pi); // the bottom cap
            }
            return;
        }
        case Physics::ColliderShape::HeightField:
        {
            // The box the terrain lies in: its footprint, from its base up to the height of white.
            const Math::Vec3 size = multiply(collider.size, s);
            const float hx = std::abs(size.x) * 0.5F;
            const float hz = std::abs(size.z) * 0.5F;
            pen.box({center.x - hx, center.y, center.z - hz},
                    {center.x + hx, center.y + std::abs(size.y), center.z + hz});
            return;
        }
        case Physics::ColliderShape::Mesh:
        {
            if (mesh == nullptr || mesh->positions.empty())
            {
                return;
            }
            Math::Vec3 low = multiply(mesh->positions.front(), s);
            Math::Vec3 high = low;
            for (const Math::Vec3& position : mesh->positions)
            {
                const Math::Vec3 p = multiply(position, s);
                low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
                high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
            }
            pen.box({low.x + center.x, low.y + center.y, low.z + center.z},
                    {high.x + center.x, high.y + center.y, high.z + center.z});
            return;
        }
    }
}
} // namespace

std::vector<Renderer::DebugLine> colliderLines(const Scene::Scene& scene, std::span<const entt::entity> selected,
                                               const Physics::CollisionMeshes& meshes,
                                               const std::function<std::optional<AssetId>(entt::entity)>& meshOf)
{
    std::vector<Renderer::DebugLine> lines;
    if (selected.empty())
    {
        return lines;
    }
    const auto& registry = scene.registry();
    const auto isSelected = [&](entt::entity entity)
    {
        for (entt::entity at = entity; at != entt::null && registry.valid(at);)
        {
            if (std::ranges::find(selected, at) != selected.end())
            {
                return true;
            }
            const auto* parent = registry.try_get<Scene::Parent>(at);
            at = parent != nullptr ? parent->entity : entt::null;
        }
        return false;
    };
    for (const auto [entity, collider] : registry.view<Physics::Collider>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !isSelected(entity))
        {
            continue;
        }
        const std::optional<Math::Transform> split = Math::fromMatrix(DirectX::XMLoadFloat4x4(&world->matrix));
        if (!split)
        {
            continue;
        }
        const Physics::CollisionMesh* mesh = nullptr;
        if (collider.shape == Physics::ColliderShape::Mesh && meshOf)
        {
            if (const std::optional<AssetId> id = meshOf(entity))
            {
                mesh = meshes.find(*id);
            }
        }
        outline(collider, *split, mesh, lines);
    }

    // 2D colliders: their outline in the entity's XY plane (its world matrix places and scales it).
    for (const auto [entity, collider] : registry.view<Physics2D::Collider2D>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !isSelected(entity))
        {
            continue;
        }
        const DirectX::XMMATRIX matrix = DirectX::XMLoadFloat4x4(&world->matrix);
        const auto at = [&matrix, &collider](float x, float y)
        {
            Math::Vec3 out;
            DirectX::XMStoreFloat3(
                &out, DirectX::XMVector3TransformCoord(
                          DirectX::XMVectorSet(collider.offsetX + x, collider.offsetY + y, 0.0F, 1.0F), matrix));
            return out;
        };
        std::vector<std::array<float, 2>> loop; // the outline, closed
        constexpr int c_segments = 32;
        const auto arc = [&loop](float cx, float cy, float radius, float from, float to)
        {
            for (int i = 0; i <= c_segments / 2; ++i)
            {
                const float angle = from + (to - from) * static_cast<float>(i) / static_cast<float>(c_segments / 2);
                loop.push_back({cx + radius * std::cos(angle), cy + radius * std::sin(angle)});
            }
        };
        constexpr float c_pi = std::numbers::pi_v<float>;
        switch (collider.shape)
        {
            case Physics2D::ColliderShape2D::Box:
            {
                const float w = collider.width * 0.5F;
                const float h = collider.height * 0.5F;
                loop = {{-w, -h}, {w, -h}, {w, h}, {-w, h}};
                break;
            }
            case Physics2D::ColliderShape2D::Circle:
                arc(0.0F, 0.0F, collider.radius, 0.0F, c_pi);
                arc(0.0F, 0.0F, collider.radius, c_pi, 2.0F * c_pi);
                break;
            case Physics2D::ColliderShape2D::Capsule:
            {
                const float straight = std::max(collider.height * 0.5F - collider.radius, 0.0F);
                arc(0.0F, straight, collider.radius, 0.0F, c_pi);         // the top cap
                arc(0.0F, -straight, collider.radius, c_pi, 2.0F * c_pi); // the bottom cap
                break;
            }
            case Physics2D::ColliderShape2D::Polygon:
            case Physics2D::ColliderShape2D::Chain:
                for (std::size_t i = 0; i + 1 < collider.points.size(); i += 2)
                {
                    loop.push_back({collider.points[i], collider.points[i + 1]});
                }
                break;
            case Physics2D::ColliderShape2D::Tilemap:
                // Each outline of the entity's Tilemap, as the colliders Play builds (offset included by at()).
                if (const auto* map = registry.try_get<Renderer::Tilemap>(entity))
                {
                    for (const std::vector<Math::Vec2>& outline : Physics2D::tileOutlines(tileGridOf(*map)))
                    {
                        for (std::size_t i = 0; i < outline.size(); ++i)
                        {
                            const Math::Vec2& from = outline[i];
                            const Math::Vec2& to = outline[(i + 1) % outline.size()];
                            lines.push_back(
                                {.from = at(from.x, from.y), .to = at(to.x, to.y), .color = c_colliderColor});
                        }
                    }
                }
                break;
        }
        // An open chain isn't closed back to its first point; everything else is.
        const bool closed = collider.shape != Physics2D::ColliderShape2D::Chain || collider.loop;
        for (std::size_t i = 0; i + 1 < loop.size() || (closed && i < loop.size() && loop.size() > 1); ++i)
        {
            const auto& from = loop[i];
            const auto& to = loop[(i + 1) % loop.size()];
            lines.push_back({.from = at(from[0], from[1]), .to = at(to[0], to[1]), .color = c_colliderColor});
        }
    }

    // Characters: their capsule, standing on the entity's origin, upright whatever the entity's rotation.
    for (const auto [entity, controller] : registry.view<Physics::CharacterController>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !isSelected(entity))
        {
            continue;
        }
        const Math::Transform upright{.position = {world->matrix._41, world->matrix._42, world->matrix._43},
                                      .rotation = {},
                                      .scale = {1.0F, 1.0F, 1.0F}};
        const Physics::Collider capsule{.shape = Physics::ColliderShape::Capsule,
                                        .center = {0.0F, controller.height * 0.5F, 0.0F},
                                        .radius = controller.radius,
                                        .height = controller.height};
        outline(capsule, upright, nullptr, lines);
    }

    // Joints: a cross at the anchor, the axis through it (hinges, sliders), and a line to the connected entity.
    for (const auto [entity, joint] : registry.view<Physics::Joint>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !isSelected(entity))
        {
            continue;
        }
        const DirectX::XMMATRIX matrix = DirectX::XMLoadFloat4x4(&world->matrix);
        const auto at = [&matrix](const Math::Vec3& local)
        {
            Math::Vec3 out;
            DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(DirectX::XMLoadFloat3(&local), matrix));
            return out;
        };
        const Math::Vec3 anchor = at(joint.anchor);
        constexpr float c_cross = 0.15F;
        const auto line = [&lines](const Math::Vec3& from, const Math::Vec3& to)
        {
            lines.push_back({.from = from, .to = to, .color = c_jointColor});
        };
        line({anchor.x - c_cross, anchor.y, anchor.z}, {anchor.x + c_cross, anchor.y, anchor.z});
        line({anchor.x, anchor.y - c_cross, anchor.z}, {anchor.x, anchor.y + c_cross, anchor.z});
        line({anchor.x, anchor.y, anchor.z - c_cross}, {anchor.x, anchor.y, anchor.z + c_cross});
        if (joint.type == Physics::JointType::Hinge || joint.type == Physics::JointType::Slider)
        {
            Math::Vec3 axis;
            DirectX::XMStoreFloat3(&axis, DirectX::XMVector3Normalize(DirectX::XMVector3TransformNormal(
                                              DirectX::XMLoadFloat3(&joint.axis), matrix)));
            line({anchor.x - axis.x * 0.5F, anchor.y - axis.y * 0.5F, anchor.z - axis.z * 0.5F},
                 {anchor.x + axis.x * 0.5F, anchor.y + axis.y * 0.5F, anchor.z + axis.z * 0.5F});
        }
        if (joint.connected != entt::null && registry.valid(joint.connected))
        {
            if (const auto* other = registry.try_get<Scene::WorldTransform>(joint.connected))
            {
                line(anchor, {other->matrix._41, other->matrix._42, other->matrix._43});
            }
        }
    }

    // 2D characters: their capsule in the XY plane, feet on the entity's origin, upright.
    for (const auto [entity, controller] : registry.view<Physics2D::CharacterController2D>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !isSelected(entity))
        {
            continue;
        }
        const float x = world->matrix._41;
        const float y = world->matrix._42;
        const float z = world->matrix._43;
        const float r = controller.radius;
        const float top = std::max(controller.height - r, r);
        constexpr int c_half = 16;
        constexpr float c_pi = std::numbers::pi_v<float>;
        std::vector<Math::Vec3> loop;
        for (int i = 0; i <= c_half; ++i) // the top cap, right to left
        {
            const float angle = c_pi * static_cast<float>(i) / c_half;
            loop.push_back({x + r * std::cos(angle), y + top + r * std::sin(angle), z});
        }
        for (int i = 0; i <= c_half; ++i) // the bottom cap, left to right
        {
            const float angle = c_pi + c_pi * static_cast<float>(i) / c_half;
            loop.push_back({x + r * std::cos(angle), y + r + r * std::sin(angle), z});
        }
        for (std::size_t i = 0; i < loop.size(); ++i)
        {
            lines.push_back({.from = loop[i], .to = loop[(i + 1) % loop.size()], .color = c_colliderColor});
        }
    }

    // 2D joints: a cross at the anchor in the XY plane, the slider's axis, and a line to the connected entity (or the
    // distance joint's other anchor).
    for (const auto [entity, joint] : registry.view<Physics2D::Joint2D>().each())
    {
        const auto* world = registry.try_get<Scene::WorldTransform>(entity);
        if (world == nullptr || !isSelected(entity))
        {
            continue;
        }
        const auto at = [](const Scene::WorldTransform& transform, float px, float py)
        {
            Math::Vec3 out;
            DirectX::XMStoreFloat3(&out, DirectX::XMVector3TransformCoord(DirectX::XMVectorSet(px, py, 0.0F, 1.0F),
                                                                          DirectX::XMLoadFloat4x4(&transform.matrix)));
            return out;
        };
        const Math::Vec3 anchor = at(*world, joint.anchorX, joint.anchorY);
        constexpr float c_cross = 0.15F;
        const auto line = [&lines](const Math::Vec3& from, const Math::Vec3& to)
        {
            lines.push_back({.from = from, .to = to, .color = c_jointColor});
        };
        line({anchor.x - c_cross, anchor.y, anchor.z}, {anchor.x + c_cross, anchor.y, anchor.z});
        line({anchor.x, anchor.y - c_cross, anchor.z}, {anchor.x, anchor.y + c_cross, anchor.z});
        if (joint.type == Physics2D::JointType::Slider)
        {
            const float angle = joint.axisAngle * std::numbers::pi_v<float> / 180.0F;
            const Math::Vec3 tip = at(*world, joint.anchorX + std::cos(angle), joint.anchorY + std::sin(angle));
            Math::Vec3 axis{tip.x - anchor.x, tip.y - anchor.y, tip.z - anchor.z};
            const float length = std::sqrt(axis.x * axis.x + axis.y * axis.y + axis.z * axis.z);
            if (length > 1e-6F)
            {
                const float half = 0.5F / length;
                line({anchor.x - axis.x * half, anchor.y - axis.y * half, anchor.z - axis.z * half},
                     {anchor.x + axis.x * half, anchor.y + axis.y * half, anchor.z + axis.z * half});
            }
        }
        const Scene::WorldTransform* other = joint.connected != entt::null && registry.valid(joint.connected)
                                                 ? registry.try_get<Scene::WorldTransform>(joint.connected)
                                                 : nullptr;
        if (joint.type == Physics2D::JointType::Distance)
        {
            line(anchor, other != nullptr ? at(*other, joint.connectedAnchorX, joint.connectedAnchorY)
                                          : Math::Vec3{joint.connectedAnchorX, joint.connectedAnchorY, anchor.z});
        }
        else if (other != nullptr)
        {
            line(anchor, {other->matrix._41, other->matrix._42, other->matrix._43});
        }
    }
    return lines;
}
} // namespace Meow2::Editor
