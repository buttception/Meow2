#pragma once

/// @file
/// @brief PhysicsLibrary2D: owns the 2D physics library's process-wide state, for as long as 2D physics is used.

#include <Meow2/Core/Log/Logger.h>

#include <memory>
#include <string_view>

namespace Meow2::Physics2D
{
/// @brief The 2D physics library this build was made with: `"Box2D"` or `"None"` (`MEOW2_PHYSICS2D_BACKEND`).
/// @return Its name.
[[nodiscard]] std::string_view physicsBackendName() noexcept;

/// @brief Whether this build has 2D physics at all (`MEOW2_PHYSICS2D_BACKEND` isn't `None`).
/// @return False in a build without it: PhysicsWorld2D::create() then fails with ErrorCode::Unsupported.
[[nodiscard]] bool physicsAvailable() noexcept;

/// @brief Sets up the 2D physics library's process-wide state while it lives, and takes it down after.
///
/// Box2D keeps three hooks for the whole process: its allocator, its assert handler and its log output. This class
/// is their one owner (techstack.md §18, "third-party libraries with process-global state"), created by the
/// composition root before any PhysicsWorld2D:
/// - **Memory:** with memory tracking (Debug, RelWithDebInfo), every allocation of the library is counted under
///   MemTag::Physics, with the 3D physics.
/// - **Messages:** the library's log output goes to the logger as warnings, and its failed asserts are reported as
///   ours (MEOW2_ASSERT's handler).
///
/// Only one may exist at a time (asserted). In a build without 2D physics it does nothing. It's independent of
/// Physics::PhysicsLibrary: a game may use either, or both.
/// @par Thread safety
/// Construct and destroy on the main thread, while no PhysicsWorld2D exists.
/// @par Lifetime
/// Must outlive every PhysicsWorld2D. The Logger must outlive it.
class PhysicsLibrary2D
{
public:
    /// @brief Sets the library up.
    /// @param log Receives its messages.
    explicit PhysicsLibrary2D(Log::Logger& log);

    /// @brief Takes the library down.
    ~PhysicsLibrary2D();

    PhysicsLibrary2D(const PhysicsLibrary2D&) = delete;            ///< Not copyable: owns process-wide state.
    PhysicsLibrary2D& operator=(const PhysicsLibrary2D&) = delete; ///< Not copyable.

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};
} // namespace Meow2::Physics2D
