/// @file
/// @brief Windows implementation of runChildProcess() (ChildProcess.h).

#include "Core/ChildProcess.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <memory>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <utility>
#include <vector>

namespace Meow2
{
namespace
{
/// @brief Closes a Windows handle.
struct CloseHandleDeleter
{
    /// @brief Closes it.
    void operator()(HANDLE handle) const noexcept
    {
        CloseHandle(handle);
    }
};

/// @brief An owned Windows handle; null when there is none.
using UniqueHandle = std::unique_ptr<std::remove_pointer_t<HANDLE>, CloseHandleDeleter>;

/// @brief IoError with what failed and the system's reason for the last error.
Unexpected<Error> lastError(std::string_view what)
{
    const std::error_code code{static_cast<int>(GetLastError()), std::system_category()};
    return fail(ErrorCode::IoError, std::format("{}: {}", what, code.message()));
}

/// @brief Adds an argument to a command line, quoted so the program's C runtime reads it back as it was: backslashes
///        are only special before a quote, where each is doubled.
void appendArgument(std::wstring& line, std::wstring_view argument)
{
    if (!line.empty())
    {
        line += L' ';
    }
    line += L'"';
    std::size_t backslashes = 0;
    for (const wchar_t c : argument)
    {
        if (c == L'\\')
        {
            ++backslashes;
            continue;
        }
        line.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
        backslashes = 0;
        line += c;
    }
    line.append(backslashes * 2, L'\\'); // before the closing quote
    line += L'"';
}

/// @brief Frees what a process attribute list holds; its bytes belong to a vector.
struct AttributeListDeleter
{
    /// @brief Frees it.
    void operator()(LPPROC_THREAD_ATTRIBUTE_LIST list) const noexcept
    {
        DeleteProcThreadAttributeList(list);
    }
};
} // namespace

Result<ChildProcessResult> runChildProcess(const std::filesystem::path& executable,
                                           std::span<const std::filesystem::path> arguments,
                                           const std::atomic<bool>& cancelled)
{
    SECURITY_ATTRIBUTES inheritable{
        .nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr, .bInheritHandle = TRUE};
    HANDLE readEnd = nullptr;
    HANDLE writeEnd = nullptr;
    if (CreatePipe(&readEnd, &writeEnd, &inheritable, 0) == FALSE)
    {
        return lastError("can't make a pipe");
    }
    const UniqueHandle output{readEnd};
    UniqueHandle childOutput{writeEnd};
    SetHandleInformation(readEnd, HANDLE_FLAG_INHERIT, 0); // ours alone

    // A job that kills what's in it when its handle closes: programs the program started end with it.
    const UniqueHandle job{CreateJobObjectW(nullptr, nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits)) == FALSE)
    {
        return lastError("can't make a job object");
    }

    // Only the pipe is inherited: by default the program would get every inheritable handle of this process, such as a
    // pipe another thread made for its own program, which would then never see its end.
    SIZE_T listSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &listSize);
    std::vector<std::byte> listBytes(listSize);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(listBytes.data());
    if (InitializeProcThreadAttributeList(attributes, 1, 0, &listSize) == FALSE)
    {
        return lastError("can't prepare a process");
    }
    const std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, AttributeListDeleter> list{attributes};
    if (UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &writeEnd, sizeof(writeEnd),
                                  nullptr, nullptr) == FALSE)
    {
        return lastError("can't prepare a process");
    }

    std::wstring commandLine;
    appendArgument(commandLine, executable.native());
    for (const std::filesystem::path& argument : arguments)
    {
        appendArgument(commandLine, argument.native());
    }
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdOutput = writeEnd;
    startup.StartupInfo.hStdError = writeEnd;
    startup.lpAttributeList = attributes;
    PROCESS_INFORMATION started{};
    // Suspended until it's in the job, so it can't start anything outside it.
    if (CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, TRUE,
                       CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr,
                       &startup.StartupInfo, &started) == FALSE)
    {
        return lastError("can't start the program");
    }
    const UniqueHandle process{started.hProcess};
    const UniqueHandle thread{started.hThread};
    if (AssignProcessToJobObject(job.get(), process.get()) == FALSE)
    {
        Unexpected<Error> error = lastError("can't start the program");
        TerminateProcess(process.get(), 1);
        return error;
    }
    ResumeThread(thread.get());
    childOutput.reset(); // the program has its own copy; the pipe ends with that one

    ChildProcessResult result;
    const auto readAvailable = [&]
    {
        std::array<char, 4096> buffer{};
        DWORD available = 0;
        while (PeekNamedPipe(output.get(), nullptr, 0, nullptr, &available, nullptr) != FALSE && available > 0)
        {
            DWORD read = 0;
            const DWORD wanted = std::min(available, static_cast<DWORD>(buffer.size()));
            if (ReadFile(output.get(), buffer.data(), wanted, &read, nullptr) == FALSE || read == 0)
            {
                return;
            }
            result.output.append(buffer.data(), read);
        }
    };
    // Reading while waiting: a program that prints more than the pipe holds would otherwise stop and never end.
    constexpr DWORD c_pollMilliseconds = 30;
    while (WaitForSingleObject(process.get(), c_pollMilliseconds) == WAIT_TIMEOUT)
    {
        readAvailable();
        if (cancelled)
        {
            TerminateJobObject(job.get(), 1);
            WaitForSingleObject(process.get(), INFINITE); // its files are closed once it's gone
            return fail(ErrorCode::Cancelled, "cancelled");
        }
    }
    readAvailable();
    DWORD exitCode = 1;
    GetExitCodeProcess(process.get(), &exitCode);
    result.exitCode = static_cast<int>(exitCode);
    return result;
}
} // namespace Meow2
