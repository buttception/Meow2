/// @file
/// @brief The `None` navigation backend (`MEOW2_NAVIGATION_BACKEND=None`): the engine without a navigation library.
///
/// NavMesh::build() and load() report ErrorCode::Unsupported, so no NavMesh or NavCrowd ever exists in this build;
/// their other member functions are only defined so the program links, and assert if reached.

#include <Meow2/Core/Assert.h>
#include <Meow2/Navigation/NavCrowd.h>
#include <Meow2/Navigation/NavMesh.h>

namespace Meow2::Navigation
{
namespace
{
/// @brief The error of everything that would need a library.
Unexpected<Error> unsupported()
{
    return fail(ErrorCode::Unsupported, "this build has no navigation (MEOW2_NAVIGATION_BACKEND=None)");
}

/// @brief Reached only through an object that can't exist.
void unreachable()
{
    MEOW2_ASSERT(false, "no navigation object can exist in this build");
}

/// @brief What settings() refers to; never read.
constexpr NavMeshSettings c_settings{};
} // namespace

bool navigationAvailable() noexcept
{
    return false;
}

std::string_view navigationBackendName() noexcept
{
    return "None";
}

/// @brief Never made.
struct NavMesh::Impl
{
};

/// @brief Never made.
struct NavCrowd::Impl
{
};

NavMesh::NavMesh(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
    unreachable();
}

NavMesh::~NavMesh() = default;

Result<std::unique_ptr<NavMesh>> NavMesh::build(const NavMeshSettings& /*settings*/,
                                                std::span<const NavPiece> /*pieces*/,
                                                std::span<const NavConnection> /*connections*/,
                                                Jobs::JobSystem& /*jobs*/)
{
    return unsupported();
}

Result<std::unique_ptr<NavMesh>> NavMesh::load(std::span<const std::byte> /*data*/)
{
    return unsupported();
}

std::vector<std::byte> NavMesh::save() const
{
    unreachable();
    return {};
}

Result<std::uint32_t> NavMesh::rebuild(std::span<const NavPiece> /*pieces*/,
                                       std::span<const NavConnection> /*connections*/,
                                       std::span<const Math::Aabb> /*changed*/, Jobs::JobSystem& /*jobs*/)
{
    return unsupported();
}

const NavMeshSettings& NavMesh::settings() const noexcept
{
    return c_settings;
}

std::uint64_t NavMesh::sourceHash() const noexcept
{
    return 0;
}

std::uint32_t NavMesh::generation() const noexcept
{
    return 0;
}

std::uint32_t NavMesh::tileCount() const noexcept
{
    return 0;
}

std::uint32_t NavMesh::polygonCount() const noexcept
{
    return 0;
}

float NavMesh::tileSize() const noexcept
{
    return 0.0F;
}

std::span<const NavConnection> NavMesh::connections() const noexcept
{
    return {};
}

void NavMesh::setConnectionEnabled(std::uint32_t /*index*/, bool /*enabled*/)
{
    unreachable();
}

bool NavMesh::connectionAttached(std::uint32_t /*index*/) const
{
    return false;
}

std::optional<Math::Vec3> NavMesh::nearestPoint(const Math::Vec3& /*position*/, float /*reach*/) const
{
    return std::nullopt;
}

Result<NavPath> NavMesh::findPath(const Math::Vec3& /*from*/, const Math::Vec3& /*to*/) const
{
    return unsupported();
}

Result<NavRaycast> NavMesh::raycast(const Math::Vec3& /*from*/, const Math::Vec3& /*to*/) const
{
    return unsupported();
}

std::optional<Math::Vec3> NavMesh::randomPoint(Math::Random& /*random*/) const
{
    return std::nullopt;
}

std::optional<Math::Vec3> NavMesh::randomPointAround(const Math::Vec3& /*around*/, float /*radius*/,
                                                     Math::Random& /*random*/) const
{
    return std::nullopt;
}

NavMeshShape NavMesh::shape() const
{
    return {};
}

NavCrowd::NavCrowd(std::unique_ptr<Impl> impl)
    : m_impl(std::move(impl))
{
    unreachable();
}

NavCrowd::~NavCrowd() = default;

Result<std::unique_ptr<NavCrowd>> NavCrowd::create(NavMesh& /*mesh*/, std::uint32_t /*maxAgents*/, float /*maxRadius*/)
{
    return unsupported();
}

std::optional<std::uint32_t> NavCrowd::add(const Math::Vec3& /*position*/, const NavCrowdAgentDesc& /*desc*/)
{
    return std::nullopt;
}

void NavCrowd::remove(std::uint32_t /*agent*/)
{
    unreachable();
}

void NavCrowd::setDesc(std::uint32_t /*agent*/, const NavCrowdAgentDesc& /*desc*/)
{
    unreachable();
}

void NavCrowd::setPosition(std::uint32_t /*agent*/, const Math::Vec3& /*position*/)
{
    unreachable();
}

bool NavCrowd::setTarget(std::uint32_t /*agent*/, const Math::Vec3& /*target*/)
{
    return false;
}

void NavCrowd::clearTarget(std::uint32_t /*agent*/)
{
    unreachable();
}

void NavCrowd::step(float /*seconds*/)
{
    unreachable();
}

NavCrowdAgent NavCrowd::agent(std::uint32_t /*agent*/) const
{
    return {};
}
} // namespace Meow2::Navigation
