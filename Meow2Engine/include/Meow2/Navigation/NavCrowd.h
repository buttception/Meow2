#pragma once

/// @file
/// @brief NavCrowd: characters walking to their targets on a NavMesh, around each other.

#include <Meow2/Core/Result.h>
#include <Meow2/Math/Types.h>
#include <Meow2/Navigation/NavMesh.h>

#include <cstdint>
#include <memory>
#include <optional>

namespace Meow2::Navigation
{
/// @brief How one member of a NavCrowd moves. Plain data.
struct NavCrowdAgentDesc
{
    float radius = 0.4F;        ///< The room it takes among the others, metres; > 0.
    float height = 1.8F;        ///< Metres; > 0.
    float speed = 3.5F;         ///< Its fastest, m/s; ≥ 0.
    float acceleration = 12.0F; ///< How fast it changes speed and direction, m/s²; > 0.
    bool avoid = true;          ///< Whether it steers around the others (they steer around it either way).

    /// @brief Descriptions are equal when every value is.
    friend bool operator==(const NavCrowdAgentDesc&, const NavCrowdAgentDesc&) = default;
};

/// @brief What a member of a NavCrowd is doing. Plain data.
struct NavCrowdAgent
{
    Math::Vec3 position{};        ///< Where it is, on the mesh (or in the air over a connection).
    Math::Vec3 velocity{};        ///< Where to and how fast, m/s, level.
    bool hasTarget = false;       ///< Whether it's going somewhere.
    bool searching = false;       ///< Its way is still being looked for (it already sets off).
    bool unreachable = false;     ///< Its target can't be reached: it goes to the nearest point to it.
    float remaining = 0.0F;       ///< Straight to the end of its way, metres.
    std::int32_t connection = -1; ///< The connection it's crossing; −1: walking.
    bool backwards = false;       ///< Crossing it from its end to its start.
    float progress = 0.0F;        ///< How far across, 0 to 1.
};

/// @brief Moves a group of characters over a NavMesh: each follows its own path and steers around the others.
///
/// step() works out where everyone goes; whoever moves the real bodies uses `velocity`, and says with setPosition()
/// where the body really got (it may have been pushed, or stopped by something the mesh doesn't know).
/// Paths stay valid when tiles are rebuilt; members look for a new one when theirs broke.
/// @par Thread safety
/// Not thread-safe, and it uses the mesh's search memory: use both from the same thread.
/// @par Lifetime
/// The NavMesh must outlive it. After a rebuild() that changed NavMesh::generation(), make a new crowd.
class NavCrowd
{
public:
    /// @brief An empty crowd.
    /// @param mesh      Where it walks.
    /// @param maxAgents Its most members; ≥ 1.
    /// @param maxRadius The largest radius a member may have, metres; > 0.
    /// @return The crowd, or Unsupported (no navigation library) or OutOfMemory.
    [[nodiscard]] static Result<std::unique_ptr<NavCrowd>> create(NavMesh& mesh, std::uint32_t maxAgents,
                                                                  float maxRadius);

    /// @brief Frees it.
    ~NavCrowd();

    NavCrowd(const NavCrowd&) = delete;            ///< Not copyable.
    NavCrowd& operator=(const NavCrowd&) = delete; ///< Not copyable.

    /// @brief Adds a member.
    /// @param position Where it stands.
    /// @param desc     How it moves.
    /// @return Its number, or nothing when the crowd is full or it doesn't stand near the mesh.
    [[nodiscard]] std::optional<std::uint32_t> add(const Math::Vec3& position, const NavCrowdAgentDesc& desc);

    /// @brief Removes a member; its number may be used again.
    /// @param agent Its number.
    void remove(std::uint32_t agent);

    /// @brief Changes how a member moves.
    /// @param agent Its number.
    /// @param desc  How.
    void setDesc(std::uint32_t agent, const NavCrowdAgentDesc& desc);

    /// @brief Says where a member's body is; does nothing while it crosses a connection.
    /// @param agent    Its number.
    /// @param position Where; far from where it was means it was moved there, and it looks for its way again.
    void setPosition(std::uint32_t agent, const Math::Vec3& position);

    /// @brief Sends a member somewhere.
    /// @param agent  Its number.
    /// @param target Where.
    /// @return False when nothing near the target can be walked on; it then keeps doing what it did.
    bool setTarget(std::uint32_t agent, const Math::Vec3& target);

    /// @brief Makes a member stop.
    /// @param agent Its number.
    void clearTarget(std::uint32_t agent);

    /// @brief Moves everyone on.
    /// @param seconds The step, > 0.
    void step(float seconds);

    /// @brief What a member is doing.
    /// @param agent Its number.
    /// @return It.
    [[nodiscard]] NavCrowdAgent agent(std::uint32_t agent) const;

    /// @brief Backend state, defined in `src/Navigation/<Backend>/`.
    struct Impl;

    /// @brief Wraps a backend's state; for create().
    /// @param impl The state.
    explicit NavCrowd(std::unique_ptr<Impl> impl);

private:
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Navigation
