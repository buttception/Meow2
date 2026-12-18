/// @file
/// @brief Running another program and reading what it prints (internal).

#pragma once

#include "Meow2/Core/Result.h"

#include <atomic>
#include <filesystem>
#include <span>
#include <string>

namespace Meow2
{
/// @brief How a program ended. Plain data.
struct ChildProcessResult
{
    int exitCode = 0;   ///< What it returned.
    std::string output; ///< What it printed, output and errors together, as bytes.
};

/// @brief Runs a program without a window or input, and waits for it.
///
/// The program and everything it started end with the call: they're killed when it's cancelled. No shell is involved,
/// so arguments are passed on exactly as given. Blocks; not for the main thread.
/// @param executable The program, a full path.
/// @param arguments  Its arguments, without quotes.
/// @param cancelled  Set to true (from any thread) to stop it.
/// @return How it ended; Cancelled, IoError when it can't be started, or Unsupported off Windows, where nothing needs
///         it.
/// @par Thread safety
/// Thread-safe: no shared state.
Result<ChildProcessResult> runChildProcess(const std::filesystem::path& executable,
                                           std::span<const std::filesystem::path> arguments,
                                           const std::atomic<bool>& cancelled);
} // namespace Meow2
