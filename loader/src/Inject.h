#pragma once
#include <filesystem>
#include <string>

namespace nl::inject {

struct Result {
    bool ok = false;
    std::string error;
};

// LoadLibraryW inside the target process. When restoreNtOpenFile is set, the
// target's ntdll!NtOpenFile is restored from a clean on-disk copy first so a
// patched stub in the game cannot hide the DLL from the loader. Blocks until
// the remote thread finishes (bounded by 30 s).
[[nodiscard]] Result IntoProcess(unsigned long pid, const std::filesystem::path& dllPath,
                                 bool restoreNtOpenFile = true);

} // namespace nl::inject
