#pragma once
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cwchar>

namespace skeet::engine {
// Append-only diagnostic log beside the DLL (skeet-debug.log). Used to make
// silent startup faults attributable: the last stage line plus the chosen
// overlay candidate RVAs are recorded before the risky step runs, and a
// vectored exception handler records hard faults (access violations etc.)
// that bypass C++ exception handling and kill the process silently.
inline bool debug_log_path(wchar_t* path, DWORD capacity) noexcept {
    HMODULE self = nullptr;
    const bool from_module =
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&debug_log_path), &self) &&
        GetModuleFileNameW(self, path, capacity);
    if (!from_module && !GetModuleFileNameW(nullptr, path, capacity))
        return false;
    wchar_t* slash = wcsrchr(path, L'\\');
    constexpr wchar_t name[] = L"skeet-debug.log";
    if (!slash || static_cast<std::size_t>(slash - path) + sizeof(name) + 1 > capacity)
        return false;
    std::memcpy(slash + 1, name, sizeof(name));
    return true;
}
inline void debug_log_append(const char* text, std::size_t length) noexcept {
    wchar_t path[MAX_PATH]{};
    if (!debug_log_path(path, MAX_PATH))
        return;
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    SetFilePointer(file, 0, nullptr, FILE_END);
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(length), &written, nullptr);
    CloseHandle(file);
}
inline void debug_log_reset() noexcept {
    wchar_t path[MAX_PATH]{};
    if (!debug_log_path(path, MAX_PATH))
        return;
    const HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
        CloseHandle(file);
}
inline void debug_log_line(const char* format, ...) noexcept {
    char buffer[2048]{};
    va_list args;
    va_start(args, format);
    const int length = std::vsnprintf(buffer, sizeof buffer, format, args);
    va_end(args);
    if (length < 0)
        return;
    std::size_t count = static_cast<std::size_t>(length);
    if (count >= sizeof buffer)
        count = sizeof buffer - 1;
    if (count + 1 < sizeof buffer) {
        buffer[count++] = '\n';
        buffer[count] = '\0';
    }
    debug_log_append(buffer, count);
}
// First-chance handler: runs before the engine's own filter can mask a hard
// fault as exit code 100. Logs and continues the search so behaviour is
// otherwise unchanged.
inline LONG WINAPI debug_exception_handler(EXCEPTION_POINTERS* info) noexcept {
    if (!info || !info->ExceptionRecord)
        return EXCEPTION_CONTINUE_SEARCH;
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    // 0xC0000374 = STATUS_HEAP_CORRUPTION and 0xC0000409 = STATUS_STACK_BUFFER_OVERRUN
    // arrive via __fastfail; logging them at least timestamps the death.
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_PRIV_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_IN_PAGE_ERROR &&
        code != 0xC0000374u && code != 0xC0000409u)
        return EXCEPTION_CONTINUE_SEARCH;
    const void* address = info->ExceptionRecord->ExceptionAddress;
    HMODULE module = nullptr;
    char module_name[MAX_PATH]{};
    std::uintptr_t module_base = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(address), &module)) {
        module_base = reinterpret_cast<std::uintptr_t>(module);
        GetModuleFileNameA(module, module_name, MAX_PATH);
    }
    DWORD_PTR params[3]{};
    DWORD param_count = info->ExceptionRecord->NumberParameters;
    if (param_count > 3)
        param_count = 3;
    for (DWORD i = 0; i < param_count; ++i)
        params[i] = info->ExceptionRecord->ExceptionInformation[i];
    char buffer[1536]{};
    int length = std::snprintf(
        buffer, sizeof buffer,
        "EXCEPTION code=0x%08lX addr=%p module=%s base=0x%IX rva=0x%IX params=%lu,0x%IX,0x%IX",
        static_cast<unsigned long>(code), address, module_name,
        static_cast<std::size_t>(module_base),
        module_base ? reinterpret_cast<std::uintptr_t>(address) - module_base
                    : reinterpret_cast<std::uintptr_t>(address),
        static_cast<unsigned long>(param_count), static_cast<std::size_t>(params[0]),
        static_cast<std::size_t>(params[1]));
#if defined(__i386__) || defined(_M_IX86)
    if (info->ContextRecord && length > 0 &&
        static_cast<std::size_t>(length) < sizeof buffer) {
        std::snprintf(buffer + length, sizeof buffer - static_cast<std::size_t>(length),
                      " eax=%08lX ebx=%08lX ecx=%08lX edx=%08lX esi=%08lX edi=%08lX ebp=%08lX esp=%08lX eip=%08lX",
                      static_cast<unsigned long>(info->ContextRecord->Eax),
                      static_cast<unsigned long>(info->ContextRecord->Ebx),
                      static_cast<unsigned long>(info->ContextRecord->Ecx),
                      static_cast<unsigned long>(info->ContextRecord->Edx),
                      static_cast<unsigned long>(info->ContextRecord->Esi),
                      static_cast<unsigned long>(info->ContextRecord->Edi),
                      static_cast<unsigned long>(info->ContextRecord->Ebp),
                      static_cast<unsigned long>(info->ContextRecord->Esp),
                      static_cast<unsigned long>(info->ContextRecord->Eip));
    }
#endif
    if (length > 0) {
        std::size_t count = static_cast<std::size_t>(length);
        if (count >= sizeof buffer)
            count = sizeof buffer - 1;
        debug_log_append(buffer, count);
        debug_log_append("\n", 1);
    }
#if defined(__i386__) || defined(_M_IX86)
    // Stack attribution for the fault above: an EBP-chain walk plus a raw
    // ESP dump (return addresses survive FPO frames). Every read is guarded
    // by VirtualQuery because the faulting stack may itself be the problem.
    if (info->ContextRecord) {
        const auto readable = [](std::uintptr_t p) noexcept {
            MEMORY_BASIC_INFORMATION mbi{};
            if (!VirtualQuery(reinterpret_cast<LPCVOID>(p), &mbi, sizeof mbi))
                return false;
            if (mbi.State != MEM_COMMIT)
                return false;
            const DWORD prot = mbi.Protect & 0xFFu;
            if (prot == PAGE_NOACCESS || prot == PAGE_EXECUTE)
                return false;
            const auto region = reinterpret_cast<std::uintptr_t>(mbi.BaseAddress);
            return p >= region && p - region + sizeof(void*) <= mbi.RegionSize;
        };
        const auto resolve = [](std::uintptr_t addr, char* name, std::size_t cap,
                                std::uintptr_t& base) noexcept {
            HMODULE mod = nullptr;
            base = 0;
            name[0] = '\0';
            if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                       GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   reinterpret_cast<LPCWSTR>(addr), &mod)) {
                base = reinterpret_cast<std::uintptr_t>(mod);
                GetModuleFileNameA(mod, name, static_cast<DWORD>(cap));
            }
        };
        const auto short_name = [](const char* path) noexcept {
            const char* slash = std::strrchr(path, '\\');
            return slash ? slash + 1 : path;
        };
        std::uintptr_t ebp = info->ContextRecord->Ebp;
        std::uintptr_t frame_ip = info->ContextRecord->Eip;
        for (int i = 0; i < 24 && ebp && readable(ebp + sizeof(void*)); ++i) {
            char modname[MAX_PATH]{};
            std::uintptr_t base = 0;
            resolve(frame_ip, modname, sizeof modname, base);
            debug_log_line("EXCEPTION stack[%d] ip=%p mod=%s rva=0x%IX", i,
                           reinterpret_cast<const void*>(frame_ip), short_name(modname),
                           base ? frame_ip - base : frame_ip);
            const auto next_ip =
                *reinterpret_cast<const std::uintptr_t*>(ebp + sizeof(void*));
            const auto next_ebp = *reinterpret_cast<const std::uintptr_t*>(ebp);
            if (!next_ip || next_ebp <= ebp)
                break;
            frame_ip = next_ip;
            ebp = next_ebp;
        }
        const std::uintptr_t esp = info->ContextRecord->Esp;
        for (int i = 0; i < 32; ++i) {
            const std::uintptr_t p = esp + static_cast<std::uintptr_t>(i) * sizeof(void*);
            if (!readable(p))
                break;
            const std::uintptr_t val = *reinterpret_cast<const std::uintptr_t*>(p);
            char modname[MAX_PATH]{};
            std::uintptr_t base = 0;
            resolve(val, modname, sizeof modname, base);
            if (!base)
                continue;
            debug_log_line("EXCEPTION esp[%d]=%p mod=%s rva=0x%IX", i,
                           reinterpret_cast<const void*>(val), short_name(modname), val - base);
        }
    }
#endif
    return EXCEPTION_CONTINUE_SEARCH;
}
inline PVOID install_debug_exception_handler() noexcept {
    return AddVectoredExceptionHandler(1, debug_exception_handler);
}
#else
inline void debug_log_reset() noexcept {}
inline void debug_log_line(const char*, ...) noexcept {}
inline void* install_debug_exception_handler() noexcept { return nullptr; }
#endif
} // namespace skeet::engine
