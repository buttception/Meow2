/// @file
/// @brief runChildProcess() off Windows (ChildProcess.h): not supported, because only the Windows installer needs it.

#include "Core/ChildProcess.h"

namespace Meow2
{
Result<ChildProcessResult> runChildProcess(const std::filesystem::path& /*executable*/,
                                           std::span<const std::filesystem::path> /*arguments*/,
                                           const std::atomic<bool>& /*cancelled*/)
{
    return fail(ErrorCode::Unsupported, "running other programs is only supported on Windows");
}
} // namespace Meow2
