/// @file
/// @brief PhysicsLibrary2D over Box2D: its allocator, assert and log hooks.

#include <Meow2/Core/Assert.h>
#include <Meow2/Core/Memory/GlobalTracking.h>
#include <Meow2/Core/Memory/MemTag.h>
#include <Meow2/Physics2D/PhysicsLibrary2D.h>

#include <box2d/base.h>

#include <atomic>
#include <cstddef>

namespace Meow2::Physics2D
{
std::string_view physicsBackendName() noexcept
{
    return "Box2D";
}

bool physicsAvailable() noexcept
{
    return true;
}

namespace
{
// GLOBAL: Box2D's log hook is a plain function pointer without a context argument, so the logger it writes to is
// reached through this pointer. Set by the PhysicsLibrary2D while it lives, null otherwise (techstack.md §18).
std::atomic<Log::Logger*> s_log{nullptr};

// GLOBAL: Box2D's hooks are process-wide, so only one PhysicsLibrary2D may exist at a time; this flag checks that.
std::atomic<bool> s_alive{false};

// The allocator hooks: every allocation of Box2D's goes to the process-wide tracker under MemTag::Physics
// (techstack.md §6). Box2D asks for its own alignment (32 bytes) and never for 0 bytes. [[maybe_unused]]: without
// memory tracking (Release, sanitizer builds) Box2D's own aligned malloc is used instead.
[[maybe_unused]] void* box2dAllocate(std::size_t size, int alignment)
{
    return Memory::globalTracker().allocateTagged(size, static_cast<std::size_t>(alignment), Memory::MemTag::Physics);
}

[[maybe_unused]] void box2dFree(void* block, std::size_t /*size*/)
{
    // Box2D passes the size it asked for before rounding it up; the tracker's header knows the real one.
    if (block != nullptr)
    {
        Memory::globalTracker().deallocateUnsized(block);
    }
}

/// @brief Box2D's log output (warnings about its own state): a warning in our log.
void box2dLog(const char* message)
{
    if (Log::Logger* log = s_log.load(); log != nullptr)
    {
        MEOW2_LOG_WARN(*log, "Box2D: {}", message);
    }
}

/// @brief A failed assert inside Box2D, reported through ours (the handler decides: break, continue or abort).
/// @return 1 to break into the debugger at Box2D's assert.
int box2dAssertFailed(const char* condition, const char* file, int line)
{
    return Detail::reportAssertFailure(
               AssertInfo{.expression = condition, .message = "", .file = file, .line = line, .function = "Box2D"})
               ? 1
               : 0;
}
} // namespace

/// @brief Nothing of its own: Box2D's state is its hooks.
struct PhysicsLibrary2D::Impl
{
};

PhysicsLibrary2D::PhysicsLibrary2D(Log::Logger& log)
    : m_impl(std::make_unique<Impl>())
{
    [[maybe_unused]] const bool wasAlive = s_alive.exchange(true);
    MEOW2_ASSERT(!wasAlive, "only one PhysicsLibrary2D may exist at a time");
    s_log.store(&log);
    if constexpr (Memory::c_memoryTrackingAvailable)
    {
        b2SetAllocator(box2dAllocate, box2dFree);
    }
    b2SetAssertCallback(box2dAssertFailed);
    b2SetLogCallback(box2dLog);
}

PhysicsLibrary2D::~PhysicsLibrary2D()
{
    // Box2D's own allocator back: nothing of Box2D's is alive any more (every world is gone before the library).
    // The assert and log hooks stay (Box2D refuses null ones, and its defaults can't be named); without a logger the
    // log hook drops its lines, and the assert hook needs no state.
    b2SetAllocator(nullptr, nullptr);
    s_log.store(nullptr);
    s_alive.store(false);
}
} // namespace Meow2::Physics2D
