#include <windows.h>
#include <tlhelp32.h>
#include <winhttp.h>
#include <string>
#include <vector>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <cstdint>
#include "main_menu_gate.hpp"
#include "pe_validation.hpp"

namespace
{
    FILE* log_file = nullptr;

    // ---- console presentation ------------------------------------------------
    // Colors and the progress bar exist on the console only; skeet-loader.log
    // receives the same text with ANSI sequences stripped.
    bool g_ansi = false;
    const char* C_RESET = "";
    const char* C_BOLD = "";
    const char* C_DIM = "";
    const char* C_CYAN = "";
    const char* C_GREEN = "";
    const char* C_YELLOW = "";
    const char* C_RED = "";
    bool g_bar_active = false;
    int g_bar_columns = 0;

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

    void enable_console()
    {
        SetConsoleTitleA("Skeet loader");
        SetConsoleOutputCP(CP_UTF8);
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (out && GetConsoleMode(out, &mode) &&
            SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING))
            g_ansi = true;
        if (g_ansi) {
            C_RESET = "\x1b[0m"; C_BOLD = "\x1b[1m"; C_DIM = "\x1b[2m";
            C_CYAN = "\x1b[36m"; C_GREEN = "\x1b[32m";
            C_YELLOW = "\x1b[33m"; C_RED = "\x1b[31m";
        }
    }

    void finish_progress()
    {
        if (!g_bar_active) return;
        g_bar_active = false;
        fputc('\n', stderr);
        fflush(stderr);
    }

    // Each phase owns the screen: wipe the previous one before the next starts.
    // The log keeps the full transcript because clearing only touches stdout.
    void clear_screen()
    {
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        if (!out || !GetConsoleMode(out, &mode)) return; // redirected output
        if (g_ansi) {
            fputs("\x1b[2J\x1b[H", stdout);
            fflush(stdout);
            return;
        }
        CONSOLE_SCREEN_BUFFER_INFO info{};
        if (!GetConsoleScreenBufferInfo(out, &info)) return;
        const COORD origin{0, 0};
        const DWORD cells = static_cast<DWORD>(info.dwSize.X) *
                            static_cast<DWORD>(info.dwSize.Y);
        DWORD written = 0;
        FillConsoleOutputCharacterA(out, ' ', cells, origin, &written);
        FillConsoleOutputAttribute(out, info.wAttributes, cells, origin, &written);
        SetConsoleCursorPosition(out, origin);
    }

    void draw_progress(std::uint64_t done, std::uint64_t total)
    {
        if (total && done > total) total = done;
        char line[320];
        int length;
        if (total) {
            const unsigned pct = static_cast<unsigned>((done * 100) / total);
            const int width = 28;
            const int filled = static_cast<int>((pct * static_cast<unsigned>(width)) / 100);
            length = snprintf(line, sizeof line,
                "    %s[%s%.*s%s%.*s%s]%s %s%u%%%s  %.1f/%.1f MB (%.1f MB left)",
                C_DIM, C_GREEN, filled, "============================",
                C_DIM, width - filled, "----------------------------",
                C_DIM, C_RESET, C_CYAN, pct, C_RESET,
                done / 1048576.0, total / 1048576.0, (total - done) / 1048576.0);
        } else {
            length = snprintf(line, sizeof line, "    %s%.1f MB downloaded%s",
                C_CYAN, done / 1048576.0, C_RESET);
        }
        if (length <= 0) return;
        if (length > static_cast<int>(sizeof line) - 1)
            length = static_cast<int>(sizeof line) - 1;
        if (g_ansi) {
            fputs("\r\x1b[2K", stderr);
        } else {
            fputc('\r', stderr);
            for (int i = 0; i < g_bar_columns; ++i) fputc(' ', stderr);
            fputc('\r', stderr);
        }
        fputs(line, stderr);
        fflush(stderr);
        g_bar_columns = g_ansi ? 0 : length;
        g_bar_active = true;
    }

    const char* message_color(const char* text)
    {
        if (std::strncmp(text, "[-]", 3) == 0) return C_RED;
        if (std::strncmp(text, "[+]", 3) == 0) return C_GREEN;
        if (std::strncmp(text, "[*]", 3) == 0) return C_CYAN;
        if (std::strncmp(text, "[>]", 3) == 0) return C_YELLOW;
        return "";
    }

    void log_stripped(const char* text)
    {
        for (const char* p = text; *p;) {
            if (*p == '\x1b') { // skip ANSI CSI sequences in the log file
                while (*p && *p != 'm') ++p;
                if (*p) ++p;
                continue;
            }
            fputc(*p++, log_file);
        }
    }

    int log_printf(const char* format, ...) {
        char buffer[4096];
        va_list args;
        va_start(args, format);
        const int result = vsnprintf(buffer, sizeof buffer, format, args);
        va_end(args);
        if (result < 0) return result;
        finish_progress(); // a real message always ends the progress line
        const char* color = message_color(buffer);
        fputs(color, stdout);
        fputs(buffer, stdout);
        if (*color) fputs(C_RESET, stdout);
        fflush(stdout);
        if (log_file) { log_stripped(buffer); fflush(log_file); }
        return result;
    }
    // Diagnostics remain in the file without cluttering the interactive console.
    void debug_log(const char* format, ...) {
        if (!log_file) return;
        va_list args;
        va_start(args, format);
        vfprintf(log_file, format, args);
        va_end(args);
        fflush(log_file);
    }
    int log_puts(const char* text) {
        return log_printf("%s\n", text);
    }
#define printf log_printf
#define puts log_puts
    constexpr const wchar_t* kDllName = L"skeet.dll";
    constexpr DWORD kProcessAccess = PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
        PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ | SYNCHRONIZE;

    void print_banner()
    {
        printf("%s"
               "╔════════════════════════════════════════╗\n"
               "║        S K E E T   L O A D E R         ║\n"
               "╚════════════════════════════════════════╝%s\n",
               C_CYAN, C_RESET);
    }

    void print_status(const char* label, const char* message)
    {
        printf("%s %s\n", label, message);
    }

    LPVOID GetModBase(DWORD pid, const wchar_t* name)
    {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, pid);
        if (snap == INVALID_HANDLE_VALUE) return nullptr;

        MODULEENTRY32W me = { sizeof(me) };
        LPVOID base = nullptr;
        for (BOOL ok = Module32FirstW(snap, &me); ok; ok = Module32NextW(snap, &me))
        {
            if (!_wcsicmp(me.szModule, name))
            {
                base = me.modBaseAddr;
                break;
            }
        }
        CloseHandle(snap);
        return base;
    }

    struct HttpHandle {
        HINTERNET value = nullptr;
        explicit HttpHandle(HINTERNET handle) : value(handle) {}
        ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
        HttpHandle(const HttpHandle&) = delete;
        HttpHandle& operator=(const HttpHandle&) = delete;
    };

    bool dll_path(std::wstring& directory, std::wstring& path)
    {
        wchar_t exe[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
        if (!length || length >= MAX_PATH) return false;
        const wchar_t* slash = wcsrchr(exe, L'\\');
        if (!slash) return false;
        directory.assign(exe, slash - exe);
        path = directory + L"\\" + kDllName;
        return path.size() < MAX_PATH;
    }

    struct SessionLog {
        SessionLog() {
            std::wstring directory, path;
            if (dll_path(directory, path))
                log_file = _wfopen((directory + L"\\skeet-loader.log").c_str(), L"w");
            if (log_file) debug_log("Logging to skeet-loader.log beside the loader.\n");
            else print_status("[-]", "Cannot create skeet-loader.log beside the loader.");
        }
        ~SessionLog() {
            if (log_file) {
                debug_log("Loader session ended.\n");
                fclose(log_file);
                log_file = nullptr;
            }
        }
    };
    void error_status(const char* message, DWORD error) {
        printf("[-] %s (Windows error %lu)\n", message, error);
    }

    // Compare bytes, not modification dates: copied DLLs can have arbitrary timestamps.
    bool file_matches_download(const std::wstring& path, const std::vector<std::uint8_t>& bytes)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        LARGE_INTEGER size{};
        bool same = GetFileSizeEx(file, &size) && size.QuadPart >= 0 &&
                    static_cast<unsigned long long>(size.QuadPart) == bytes.size();
        std::uint8_t buffer[16384];
        std::size_t offset = 0;
        while (same && offset < bytes.size()) {
            const DWORD wanted = static_cast<DWORD>(
                (bytes.size() - offset < sizeof(buffer)) ? bytes.size() - offset : sizeof(buffer));
            DWORD read = 0;
            if (!ReadFile(file, buffer, wanted, &read, nullptr) || read != wanted ||
                std::memcmp(buffer, bytes.data() + offset, wanted) != 0) {
                same = false;
                break;
            }
            offset += read;
        }
        CloseHandle(file);
        return same;
    }

    // Each source is an explicit HTTPS host and fixed repository path. Do not
    // follow arbitrary redirects or use an old local DLL if both sources fail.
    bool fetch_dll_bytes(HINTERNET session, const wchar_t* host, const wchar_t* resource,
                         const wchar_t* accept, std::vector<std::uint8_t>& bytes, bool progress,
                         bool require_dll = true)
    {
        bytes.clear();
        struct BarGuard { ~BarGuard() { finish_progress(); } } bar_guard;
        HttpHandle connection(WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0));
        if (!connection.value) { error_status("Cannot connect to download host.", GetLastError()); return false; }
        HttpHandle request(WinHttpOpenRequest(connection.value, L"GET", resource, nullptr,
            WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
        if (!request.value) { error_status("Cannot create download request.", GetLastError()); return false; }
        DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        if (!WinHttpSetOption(request.value, WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects))) {
            error_status("Cannot configure HTTPS redirect policy.", GetLastError()); return false;
        }
        const std::wstring headers = std::wstring(L"Accept: ") + accept +
            L"\r\nCache-Control: no-cache, no-store\r\nPragma: no-cache\r\n";
        if (!WinHttpSendRequest(request.value, headers.c_str(), DWORD(-1L), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
            !WinHttpReceiveResponse(request.value, nullptr)) {
            error_status("Download request failed. Check internet access.", GetLastError()); return false;
        }
        DWORD status = 0, size = sizeof(status);
        if (!WinHttpQueryHeaders(request.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX)) {
            error_status("Cannot read download HTTP status.", GetLastError()); return false;
        }
        if (status != 200) {
            printf("[-] Download host returned HTTP %lu.\n", status); return false;
        }
        constexpr std::size_t max_bytes = 32u * 1024u * 1024u;
        DWORD content_length = 0, header_size = sizeof(content_length);
        const bool has_length = WinHttpQueryHeaders(request.value,
            WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
            &content_length, &header_size, WINHTTP_NO_HEADER_INDEX) != FALSE;
        if (has_length && (!content_length || content_length > max_bytes)) {
            print_status("[-]", "Invalid Content-Length from download host."); return false;
        }
        std::uint8_t buffer[16384];
        for (;;) {
            DWORD received = 0;
            if (!WinHttpReadData(request.value, buffer, sizeof(buffer), &received)) {
                error_status("Download was interrupted.", GetLastError()); return false;
            }
            if (!received) break;
            if (received > max_bytes - bytes.size()) {
                print_status("[-]", "Downloaded file is too large."); return false;
            }
            bytes.insert(bytes.end(), buffer, buffer + received);
            if (progress) draw_progress(bytes.size(), has_length ? content_length : 0);
        }
        if (has_length && bytes.size() != content_length) {
            print_status("[-]", "Download length did not match HTTP response."); return false;
        }
        if (require_dll && !loader::valid_x86_dll(bytes)) {
            print_status("[-]", "Download is not a complete Windows x86 DLL."); return false;
        }
        return true;
    }

    // announce=true shows the console verdict (startup check); announce=false
    // re-runs the same verification silently before the actual injection.

    std::string narrow_utf8(const std::wstring& wide)
    {
        if (wide.empty()) return {};
        const int needed = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
        if (needed <= 0) return {};
        std::string out(static_cast<std::size_t>(needed) - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, out.data(), needed, nullptr, nullptr);
        return out;
    }

    bool bytes_contain(const std::vector<std::uint8_t>& haystack, const std::uint8_t* needle, std::size_t length)
    {
        if (!length || length > haystack.size()) return false;
        for (std::size_t i = 0; i + length <= haystack.size(); ++i)
            if (std::memcmp(haystack.data() + i, needle, length) == 0) return true;
        return false;
    }

    // The diagnostic DLL writes skeet-debug.log from its worker thread. If
    // those markers are absent, this is a stale/non-diagnostic skeet.dll
    // (usually an old loader exe downloading from the wrong branch) and no
    // log will ever appear: refuse to inject blind.
    // Expected sha256 of the DLL build this loader pairs with (rebuilt
    // together with every diagnostic DLL). raw.githubusercontent.com is
    // CDN-cached per URL and ignores both Cache-Control request headers
    // and query-string cache-busters in practice, so freshness is proven
    // by content hash, not by which copy the edge happened to serve.
    static constexpr char kExpectedDllSha256[] =
        "ae8fed02b443c7f4d9fab907ae5510429f82c72af0117fe239dfa22ea76d8eae";

    struct Sha256Hasher {
        std::uint32_t h[8]{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                           0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        static std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
        void block(const std::uint8_t* data) {
            static constexpr std::uint32_t K[64] = {
                0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
                0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
                0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
                0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
                0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
                0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
                0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
                0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
            std::uint32_t w[64];
            for (int i = 0; i < 16; ++i)
                w[i] = (std::uint32_t(data[i * 4]) << 24) | (std::uint32_t(data[i * 4 + 1]) << 16) |
                       (std::uint32_t(data[i * 4 + 2]) << 8) | data[i * 4 + 3];
            for (int i = 16; i < 64; ++i) {
                const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
                const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
                w[i] = w[i - 16] + s0 + w[i - 7] + s1;
            }
            std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
            for (int i = 0; i < 64; ++i) {
                const std::uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
                const std::uint32_t ch = (e & f) ^ (~e & g);
                const std::uint32_t t1 = hh + s1 + ch + K[i] + w[i];
                const std::uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
                const std::uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
                const std::uint32_t t2 = s0 + mj;
                hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
            }
            h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
        }
        std::string hex(const std::uint8_t* data, std::size_t length) {
            std::vector<std::uint8_t> msg(data, data + length);
            const std::uint64_t bits = std::uint64_t(length) * 8;
            msg.push_back(0x80);
            while (msg.size() % 64 != 56) msg.push_back(0);
            for (int i = 7; i >= 0; --i) msg.push_back(std::uint8_t(bits >> (i * 8)));
            for (std::size_t i = 0; i < msg.size(); i += 64) block(msg.data() + i);
            char buf[9];
            std::string out;
            for (int i = 0; i < 8; ++i) {
                std::snprintf(buf, sizeof(buf), "%08x", h[i]);
                out += buf;
            }
            return out;
        }
    };

    std::string sha256_hex(const std::vector<std::uint8_t>& bytes)
    {
        Sha256Hasher hasher;
        return hasher.hex(bytes.data(), bytes.size());
    }

    bool dll_has_diagnostic_markers(const std::wstring& path)
    {
        HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return false;
        std::vector<std::uint8_t> bytes;
        std::uint8_t buffer[16384];
        DWORD read = 0;
        while (bytes.size() < (16u << 20) && ReadFile(file, buffer, sizeof(buffer), &read, nullptr) && read)
            bytes.insert(bytes.end(), buffer, buffer + read);
        CloseHandle(file);
        static constexpr char ascii_marker[] = "bridge_holder chosen";
        if (!bytes_contain(bytes, reinterpret_cast<const std::uint8_t*>(ascii_marker), sizeof(ascii_marker) - 1))
            return false;
        static constexpr char build_marker[] = "endscene-diag31";
        if (!bytes_contain(bytes, reinterpret_cast<const std::uint8_t*>(build_marker), sizeof(build_marker) - 1))
            return false;
        std::vector<std::uint8_t> wide_marker;
        for (const wchar_t c : std::wstring(L"skeet-debug.log")) {
            wide_marker.push_back(static_cast<std::uint8_t>(c));
            wide_marker.push_back(0);
        }
        return bytes_contain(bytes, wide_marker.data(), wide_marker.size());
    }

    long long beside_dll_file_size(const wchar_t* name)
    {
        std::wstring directory, path;
        if (!dll_path(directory, path)) return -1;
        const std::wstring target = directory + L"\\" + name;
        HANDLE file = CreateFileW(target.c_str(), GENERIC_READ,
                                  FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return -1;
        LARGE_INTEGER size{};
        const long long result = GetFileSizeEx(file, &size) ? static_cast<long long>(size.QuadPart) : -1;
        CloseHandle(file);
        return result;
    }

    static constexpr int kLoaderVersion = 32;

    int loader_version_of(const std::vector<std::uint8_t>& bytes)
    {
        static constexpr char needle[] = "Loader build v";
        constexpr std::size_t needle_len = sizeof(needle) - 1;
        if (bytes.size() < needle_len) return 0;
        for (std::size_t i = 0; i + needle_len <= bytes.size(); ++i) {
            if (std::memcmp(bytes.data() + i, needle, needle_len) != 0) continue;
            int value = 0;
            std::size_t j = i + needle_len;
            bool any = false;
            while (j < bytes.size() && bytes[j] >= '0' && bytes[j] <= '9') {
                value = value * 10 + (bytes[j] - '0');
                ++j;
                any = true;
            }
            if (any) return value;
        }
        return 0;
    }

    bool valid_x86_exe_bytes(const std::vector<std::uint8_t>& bytes)
    {
        if (bytes.size() < 0x40 || bytes[0] != 'M' || bytes[1] != 'Z') return false;
        const std::uint32_t pe_offset = *reinterpret_cast<const std::uint32_t*>(bytes.data() + 0x3c);
        if (pe_offset + 24 > bytes.size()) return false;
        const std::uint8_t* pe = bytes.data() + pe_offset;
        if (pe[0] != 'P' || pe[1] != 'E' || pe[2] != 0 || pe[3] != 0) return false;
        const std::uint16_t machine = *reinterpret_cast<const std::uint16_t*>(pe + 4);
        const std::uint16_t characteristics = *reinterpret_cast<const std::uint16_t*>(pe + 22);
        const std::uint16_t magic = *reinterpret_cast<const std::uint16_t*>(pe + 24);
        return machine == 0x14c && magic == 0x10b && !(characteristics & 0x2000);
    }

    // The loader exe does not update itself through the DLL channel, and
    // forgetting to copy a fresh skeet-loader.exe over the desktop one was
    // the recurring cause of stale-loader runs. So on startup the loader
    // fetches its own latest build; only a strictly higher "Loader build
    // vN" replaces the running exe (running image renamed aside, new file
    // moved in, relaunched with the original command line). A stale CDN
    // copy (same or older version) is ignored and startup continues. Any
    // failure restores the running exe and continues here.
    bool maybe_self_update()
    {
        wchar_t own_path[MAX_PATH * 4]{};
        if (!GetModuleFileNameW(nullptr, own_path, MAX_PATH * 4)) return false;
        const std::wstring own(own_path);
        const std::wstring backup = own + L".old";
        DeleteFileW(backup.c_str()); // leftovers from a previous relaunch
        HttpHandle session(WinHttpOpen(L"Skeet-Loader/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.value) return false;
        WinHttpSetTimeouts(session.value, 15000, 15000, 30000, 30000);
        const std::wstring cache_bust = L"?cb=" + std::to_wstring(GetTickCount64()) + L"-" +
                                        std::to_wstring(GetCurrentProcessId());
        const std::wstring raw_resource =
            L"/android9009/gamesense-csgo/refs/heads/arena/b87ab6f0-gamesense-csgo/binaries/skeet-loader.exe" + cache_bust;
        const std::wstring api_resource =
            std::wstring(L"/repos/android9009/gamesense-csgo/contents/binaries/skeet-loader.exe?ref=arena%2Fb87ab6f0-gamesense-csgo") +
            L"&cb=" + std::to_wstring(GetTickCount64());
        struct SelfSource { const wchar_t* host; const wchar_t* resource; const wchar_t* accept; const char* name; };
        const SelfSource sources[] = {
            {L"raw.githubusercontent.com", raw_resource.c_str(), L"application/octet-stream", "raw CDN"},
            {L"api.github.com", api_resource.c_str(), L"application/vnd.github.raw+json", "GitHub API"},
        };
        std::vector<std::uint8_t> candidate;
        int candidate_version = 0;
        for (const auto& source : sources) {
            std::vector<std::uint8_t> fetched;
            debug_log("Self-update: downloading loader from %s.\n", source.name);
            if (!fetch_dll_bytes(session.value, source.host, source.resource, source.accept,
                                 fetched, false, false))
                continue;
            const int version = loader_version_of(fetched);
            debug_log("Self-update: %s served loader build v%d (running v%d).\n",
                      source.name, version, kLoaderVersion);
            if (version > kLoaderVersion && valid_x86_exe_bytes(fetched)) {
                candidate = std::move(fetched);
                candidate_version = version;
                break;
            }
        }
        if (candidate_version == 0) return false;
        const std::wstring temporary = own + L".new";
        DeleteFileW(temporary.c_str());
        HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        bool saved = file != INVALID_HANDLE_VALUE;
        if (saved) {
            DWORD written = 0;
            saved = WriteFile(file, candidate.data(), static_cast<DWORD>(candidate.size()), &written, nullptr) &&
                    written == candidate.size() && FlushFileBuffers(file);
            CloseHandle(file);
        }
        if (!saved) {
            DeleteFileW(temporary.c_str());
            debug_log("Self-update: cannot write %s; continuing with running loader.\n",
                      narrow_utf8(temporary).c_str());
            return false;
        }
        if (!MoveFileW(own.c_str(), backup.c_str())) {
            DeleteFileW(temporary.c_str());
            debug_log("Self-update: cannot rename running exe aside (Win32 %lu); continuing.\n",
                      GetLastError());
            return false;
        }
        if (!MoveFileW(temporary.c_str(), own.c_str())) {
            MoveFileW(backup.c_str(), own.c_str());
            debug_log("Self-update: cannot install new exe (Win32 %lu); restored.\n", GetLastError());
            return false;
        }
        std::wstring command_line = GetCommandLineW();
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(own.c_str(), command_line.data(), nullptr, nullptr, FALSE, 0,
                            nullptr, nullptr, &startup, &process)) {
            DeleteFileW(own.c_str());
            MoveFileW(backup.c_str(), own.c_str());
            debug_log("Self-update: relaunch failed (Win32 %lu); restored.\n", GetLastError());
            return false;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        printf("[*] Loader self-update: v%d -> v%d installed, relaunched.\n", kLoaderVersion, candidate_version);
        debug_log("Self-update: v%d -> v%d installed and relaunched.\n", kLoaderVersion, candidate_version);
        return true;
    }

    bool download_latest_dll(bool announce)
    {
        std::wstring directory, path;
        if (!dll_path(directory, path)) {
            print_status("[-]", "Cannot resolve DLL path."); return false;
        }
        const std::wstring debug_log_path = directory + L"\\skeet-debug.log";
        DeleteFileW(debug_log_path.c_str());
        debug_log("Diagnostic log will be written to: %s\n", narrow_utf8(debug_log_path).c_str());
        char utf8_path[MAX_PATH * 4]{};
        if (WideCharToMultiByte(CP_UTF8, 0, path.c_str(), -1, utf8_path,
                                sizeof(utf8_path), nullptr, nullptr))
            debug_log("DLL path (UTF-8): %s\n", utf8_path);
        HttpHandle session(WinHttpOpen(L"Skeet-Loader/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.value) { error_status("WinHTTP initialization failed.", GetLastError()); return false; }
        if (!WinHttpSetTimeouts(session.value, 15000, 15000, 30000, 30000)) {
            error_status("Failed to set HTTP timeouts.", GetLastError()); return false;
        }
        std::vector<std::uint8_t> bytes;
        // Freshness is proven by content sha256 (kExpectedDllSha256), not by
        // trusting any single edge copy: the GitHub API is tried first (not
        // CDN-cached like raw.githubusercontent.com, whose per-URL cache
        // ignores request headers and query tokens), the raw CDN second.
        // A stale copy from either source is rejected by hash and the next
        // source is tried; if both serve stale content we refuse to inject
        // the wrong build instead of diagnosing a binary that never ran.
        const std::wstring cache_bust = L"?cb=" + std::to_wstring(GetTickCount64()) + L"-" +
                                        std::to_wstring(GetCurrentProcessId());
        const std::wstring api_resource =
            std::wstring(L"/repos/android9009/gamesense-csgo/contents/binaries/skeet.dll?ref=arena%2Fb87ab6f0-gamesense-csgo") +
            L"&cb=" + std::to_wstring(GetTickCount64());
        const std::wstring raw_resource =
            L"/android9009/gamesense-csgo/refs/heads/arena/b87ab6f0-gamesense-csgo/binaries/skeet.dll" + cache_bust;
        struct DllSource { const wchar_t* host; const wchar_t* resource; const wchar_t* accept; const char* name; };
        const DllSource sources[] = {
            {L"raw.githubusercontent.com", raw_resource.c_str(), L"application/octet-stream", "raw CDN"},
            {L"api.github.com", api_resource.c_str(), L"application/vnd.github.raw+json", "GitHub API"},
        };
        bool verified = false;
        bool fetched_any = false;
        std::string last_hash;
        for (const auto& source : sources) {
            std::vector<std::uint8_t> candidate;
            debug_log("Downloading DLL from %s.\n", source.name);
            if (!fetch_dll_bytes(session.value, source.host, source.resource, source.accept, candidate, announce))
                continue;
            fetched_any = true;
            last_hash = sha256_hex(candidate);
            if (last_hash == kExpectedDllSha256) {
                bytes = std::move(candidate);
                verified = true;
                break;
            }
            debug_log("Download from %s sha256 mismatch: got %s expected %s (stale copy served).\n",
                      source.name, last_hash.c_str(), kExpectedDllSha256);
        }
        if (!verified) {
            if (fetched_any) {
                printf("[-] Downloaded DLL sha256 mismatch (got %.16s..., expected %.16s...): a stale build "
                       "was served by every source. Refusing to inject; retry in a minute.\n",
                       last_hash.c_str(), kExpectedDllSha256);
                debug_log("Refusing stale DLL: sha256 %s != expected %s\n", last_hash.c_str(), kExpectedDllSha256);
            }
            return false;
        }
        if (file_matches_download(path, bytes)) {
            debug_log("Local skeet.dll matches the latest DLL from GitHub.\n");
            if (announce) puts("[+] DLL is up to date.");
            if (!dll_has_diagnostic_markers(path)) {
                puts("[-] DLL build check FAILED: this skeet.dll is not the endscene-diag31 build "
                     "(build marker / skeet-debug.log writer missing). You are injecting a stale DLL, most "
                     "likely via an OLD loader exe. Replace desktop skeet-loader.exe with the current "
                     "binaries/skeet-loader.exe (console must show 'Loader build v32') and retry.");
                debug_log("DLL diagnostic-marker check FAILED for %s\n", narrow_utf8(path).c_str());
                return false;
            }
            puts("[+] DLL build check OK: DLL is the endscene-diag31 diagnostic build.");
            return true;
        }
        debug_log("Local DLL is missing or different; installing downloaded version.\n");
        wchar_t temporary[MAX_PATH]{};
        if (!GetTempFileNameW(directory.c_str(), L"skt", 0, temporary)) {
            error_status("Cannot create a temporary file beside the loader.", GetLastError()); return false;
        }
        HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, nullptr, TRUNCATE_EXISTING,
                                  FILE_ATTRIBUTE_NORMAL, nullptr);
        bool saved = file != INVALID_HANDLE_VALUE;
        if (saved) {
            DWORD written = 0;
            saved = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                    written == bytes.size() && FlushFileBuffers(file);
            CloseHandle(file);
        }
        if (saved) saved = MoveFileExW(temporary, path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        if (!saved) {
            const DWORD error = GetLastError();
            DeleteFileW(temporary);
            error_status("Cannot save downloaded DLL; existing DLL was left untouched.", error);
            return false;
        }
        debug_log("Local skeet.dll updated from GitHub and validated.\n");
        if (announce) puts("[+] DLL updated to the latest build.");
        if (!dll_has_diagnostic_markers(path)) {
            puts("[-] DLL build check FAILED: downloaded skeet.dll is not the endscene-diag31 build "
                 "(marker missing; a stale CDN copy was served). Refusing to inject blind. "
                 "Retry once; if it persists, replace desktop skeet-loader.exe with binaries/skeet-loader.exe.");
            debug_log("DLL diagnostic-marker check FAILED after download for %s\n", narrow_utf8(path).c_str());
            return false;
        }
        puts("[+] DLL build check OK: DLL is the endscene-diag31 diagnostic build.");
        return true;
    }

    void RestoreNtOpenFile(HANDLE hProcess)
    {
        HMODULE hNtdll = GetModuleHandleW(L"ntdll");
        LPVOID pLocal = reinterpret_cast<LPVOID>(GetProcAddress(hNtdll, "NtOpenFile"));
        if (!pLocal) return;

        DWORD pid = GetProcessId(hProcess);
        LPVOID pRemote = GetModBase(pid, L"ntdll.dll");
        if (!pRemote) return;

        LPVOID target = (void*)((uintptr_t)pRemote + ((uintptr_t)pLocal - (uintptr_t)hNtdll));

        char orig[5] = { 0 };

        wchar_t path[MAX_PATH];
        GetSystemDirectoryW(path, MAX_PATH);
        wcscat_s(path, L"\\ntdll.dll");

        HMODULE hFresh = LoadLibraryExW(path, nullptr, DONT_RESOLVE_DLL_REFERENCES);
        if (hFresh)
        {
            LPVOID pFn = reinterpret_cast<LPVOID>(GetProcAddress(hFresh, "NtOpenFile"));
            if (pFn) memcpy(orig, pFn, 5);
            FreeLibrary(hFresh);
        }

        if (!*(DWORD*)orig)
            return;

        DWORD oldProt;
        if (VirtualProtectEx(hProcess, target, 5, PAGE_EXECUTE_READWRITE, &oldProt))
        {
            WriteProcessMemory(hProcess, target, orig, 5, nullptr);
            VirtualProtectEx(hProcess, target, 5, oldProt, &oldProt);
        }
    }

    template<class T>
    bool read_remote(HANDLE process, uintptr_t address, T& value)
    {
        SIZE_T read = 0;
        return ReadProcessMemory(process, reinterpret_cast<const void*>(address), &value,
                                 sizeof(value), &read) && read == sizeof(value);
    }

    BOOL CALLBACK find_visible_game_window(HWND window, LPARAM data)
    {
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid != static_cast<DWORD>(data) || !IsWindowVisible(window) || IsIconic(window)) return TRUE;
        wchar_t name[64]{};
        RECT area{};
        if (!GetClassNameW(window, name, 64) || _wcsicmp(name, L"Valve001") ||
            !GetClientRect(window, &area) || area.right <= 0 || area.bottom <= 0) return TRUE;
        SetLastError(ERROR_SUCCESS);
        return FALSE;
    }

    bool visible_game_window(DWORD pid)
    {
        SetLastError(ERROR_NOT_FOUND);
        const BOOL completed = EnumWindows(find_visible_game_window, static_cast<LPARAM>(pid));
        return !completed && GetLastError() == ERROR_SUCCESS;
    }

    std::uint64_t process_age_ms(HANDLE process)
    {
        FILETIME create{}, exit{}, kernel{}, user{}, now{};
        if (!GetProcessTimes(process, &create, &exit, &kernel, &user)) return 0;
        GetSystemTimeAsFileTime(&now);
        ULARGE_INTEGER a{}, b{};
        a.LowPart = create.dwLowDateTime; a.HighPart = create.dwHighDateTime;
        b.LowPart = now.dwLowDateTime; b.HighPart = now.dwHighDateTime;
        return b.QuadPart >= a.QuadPart ? (b.QuadPart - a.QuadPart) / 10000 : 0;
    }

    enum class EngineCheck { loading, verified, unsupported };
    EngineCheck engine_signon(HANDLE process, DWORD pid, int& signon)
    {
        const auto base = reinterpret_cast<uintptr_t>(GetModBase(pid, L"engine.dll"));
        if (!base) return EngineCheck::loading;
        IMAGE_DOS_HEADER dos{};
        IMAGE_NT_HEADERS32 nt{};
        if (!read_remote(process, base, dos)) return EngineCheck::loading;
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew != 0x150) return EngineCheck::unsupported;
        if (!read_remote(process, base + dos.e_lfanew, nt)) return EngineCheck::loading;
        if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
            nt.FileHeader.TimeDateStamp != 0x64EE7E86 || nt.OptionalHeader.SizeOfImage != 0x39C0000 ||
            nt.OptionalHeader.CheckSum != 0x64174E) return EngineCheck::unsupported;
        // Confirm the actual instruction reads the expected client-state pointer
        // and compares its raw +0x108 signon field against FULL (6).
        unsigned char code[14]{}; SIZE_T got = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<const void*>(base + 0xE20F0), code,
                               sizeof(code), &got) || got != sizeof(code)) return EngineCheck::loading;
        std::uint32_t operand = 0;
        memcpy(&operand, code + 3, sizeof(operand));
        if (code[0] != 0x57 || code[1] != 0x8B || code[2] != 0x3D ||
            code[7] != 0x83 || code[8] != 0xBF || code[9] != 0x08 ||
            code[10] != 0x01 || code[11] != 0 || code[12] != 0 || code[13] != 6 ||
            operand != base + 0x59F19C) return EngineCheck::unsupported;
        std::uint32_t state = 0;
        if (!read_remote(process, base + 0x59F19C, state) || !state || (state & 3) ||
            state > UINT32_MAX - 0x108 || !read_remote(process, state + 0x108, signon))
            return EngineCheck::loading;
        return EngineCheck::verified;
    }

    EngineCheck client_main_menu(HANDLE process, DWORD pid, menu_gate::Sample& sample)
    {
        const auto base = reinterpret_cast<uintptr_t>(GetModBase(pid, L"client.dll"));
        if (!base) return EngineCheck::loading;
        IMAGE_DOS_HEADER dos{}; IMAGE_NT_HEADERS32 nt{};
        if (!read_remote(process, base, dos)) return EngineCheck::loading;
        if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew != 0x150) return EngineCheck::unsupported;
        if (!read_remote(process, base + dos.e_lfanew, nt)) return EngineCheck::loading;
        if (nt.Signature != IMAGE_NT_SIGNATURE || nt.FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
            nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC ||
            nt.FileHeader.TimeDateStamp != 0x65272025 || nt.OptionalHeader.SizeOfImage != 0x5509000 ||
            nt.OptionalHeader.CheckSum != 0xFA635F) return EngineCheck::unsupported;
        // This build's state-to-string function indexes MAINMENU at value 3.
        // Verify the relocated operand before reading the associated global.
        unsigned char code[8]{}; SIZE_T got = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<const void*>(base + 0x5ABFA0), code,
                               sizeof(code), &got) || got != sizeof(code)) return EngineCheck::loading;
        std::uint32_t operand = 0;
        memcpy(&operand, code + 4, sizeof(operand));
        if (code[0] != 0x55 || code[1] != 0x8B || code[2] != 0xEC || code[3] != 0xA1 ||
            operand != base + 0x5264784) return EngineCheck::unsupported;
        std::int32_t ui_state = -1;
        std::uint32_t panel = 0, vtable = 0, panorama_panel = 0;
        std::uint8_t initialized = 0;
        if (!read_remote(process, base + 0x5264784, ui_state) ||
            !read_remote(process, base + 0x53454C8, panel)) return EngineCheck::loading;
        if (ui_state != 3 || !panel || (panel & 3) || panel > UINT32_MAX - 0x38)
            return EngineCheck::verified;
        if (!read_remote(process, panel, vtable) || !read_remote(process, panel + 4, panorama_panel) ||
            !read_remote(process, panel + 0x38, initialized)) return EngineCheck::loading;
        if (vtable == base + 0xC4B888 && panorama_panel && initialized == 1) {
            sample.main_menu_state = true;
            sample.panel = panel;
        }
        return EngineCheck::verified;
    }

    EngineCheck sample_menu(HANDLE process, DWORD pid, menu_gate::Sample& sample)
    {
        sample = {};
        sample.process_alive = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
        if (!sample.process_alive) return EngineCheck::loading;
        sample.process_age_ms = process_age_ms(process);
        sample.visible_window = visible_game_window(pid);
        sample.required_modules = GetModBase(pid, L"panorama.dll") && GetModBase(pid, L"panoramauiclient.dll");
        const auto engine = engine_signon(process, pid, sample.signon);
        const auto client = client_main_menu(process, pid, sample);
        if (engine == EngineCheck::unsupported || client == EngineCheck::unsupported) return EngineCheck::unsupported;
        if (engine != EngineCheck::verified || client != EngineCheck::verified) return EngineCheck::loading;
        sample.image_verified = sample.signon_read = true;
        return EngineCheck::verified;
    }

    bool wait_for_menu(HANDLE process, DWORD pid, menu_gate::Sample& stable_sample)
    {
        puts("[*] Waiting for CS:GO main menu or a fully connected game (up to 3 minutes)...");
        menu_gate::Gate gate;
        const ULONGLONG started = GetTickCount64();
        while (GetTickCount64() - started < 180000) {
            menu_gate::Sample sample{};
            const auto check = sample_menu(process, pid, sample);
            if (check == EngineCheck::unsupported) {
                print_status("[-]", "Unsupported client or engine build; injection cancelled.");
                return false;
            }
            if (!sample.process_alive) break;
            if (gate.update(sample, GetTickCount64())) {
                stable_sample = sample;
                puts(sample.signon == 6 ? "[+] Fully connected game detected." : "[+] Main menu detected.");
                return true;
            }
            Sleep(250);
        }
        print_status("[-]", "Ready game state not detected or process exited; injection cancelled.");
        return false;
    }

    bool do_inject(HANDLE process, DWORD process_id, const menu_gate::Sample& stable_sample)
    {
        std::wstring directory, full_dll_path;
        if (!dll_path(directory, full_dll_path) ||
            GetFileAttributesW(full_dll_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
            print_status("[-]", "skeet.dll not found beside the loader."); return false;
        }
        if (GetModBase(process_id, L"skeet.dll")) {
            print_status("[-]", "skeet.dll is already loaded. Restart the game before updating/injecting."); return false;
        }

        // Upstream can rewrite the target's NtOpenFile. Keep that capability
        // opt-in rather than modifying an unrelated module by default.
        char patch_opt[8]{};
        if (GetEnvironmentVariableA("SKEET_ALLOW_NTOPENFILE_PATCH", patch_opt, sizeof(patch_opt)) &&
            strcmp(patch_opt, "1") == 0) RestoreNtOpenFile(process);

        const SIZE_T path_length = (full_dll_path.size() + 1) * sizeof(wchar_t);
        LPVOID remote_path = VirtualAllocEx(process, nullptr, path_length, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        if (!remote_path)
        {
            print_status("[-]", "VirtualAllocEx failed.");
            return false;
        }

        debug_log("Allocated remote memory at 0x%p\n", remote_path);

        if (!WriteProcessMemory(process, remote_path, full_dll_path.c_str(), path_length, nullptr))
        {
            print_status("[-]", "WriteProcessMemory failed.");
            VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
            return false;
        }

        FARPROC load_library = GetProcAddress(GetModuleHandleA("kernel32.dll"), "LoadLibraryW");
        if (!load_library)
        {
            print_status("[-]", "Failed to locate LoadLibraryW.");
            VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
            return false;
        }

        debug_log("LoadLibraryW at 0x%p\n", (void*)(load_library));

        menu_gate::Sample final_sample{};
        if (sample_menu(process, process_id, final_sample) != EngineCheck::verified ||
            !menu_gate::same_target(final_sample, stable_sample)) {
            print_status("[-]", "Game state changed before injection; cancelled.");
            VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
            return false;
        }
        HANDLE remote_thread = CreateRemoteThread(
            process,
            nullptr,
            0,
            (LPTHREAD_START_ROUTINE)(load_library),
            remote_path,
            0,
            nullptr
        );

        if (!remote_thread || remote_thread == INVALID_HANDLE_VALUE)
        {
            print_status("[-]", "CreateRemoteThread failed.");
            VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
            return false;
        }

        debug_log("Waiting for remote thread.\n");
        if (WaitForSingleObject(remote_thread, INFINITE) != WAIT_OBJECT_0) {
            print_status("[-]", "Cannot confirm remote thread completion.");
            CloseHandle(remote_thread);
            // The target thread may still be using remote_path; do not free it.
            return false;
        }

        DWORD exit_code = 0;
        if (!GetExitCodeThread(remote_thread, &exit_code)) {
            print_status("[-]", "Cannot read the remote thread result.");
            VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
            CloseHandle(remote_thread);
            return false;
        }
        debug_log("LoadLibrary returned 0x%lX\n", exit_code);

        if (exit_code == 0)
            print_status("[-]", "DLL failed to load. Check the path and architecture.");
        else {
            print_status("[+]", "DLL injected successfully.");
            Sleep(1500); // the DLL worker creates skeet-debug.log immediately
            const long long debug_size = beside_dll_file_size(L"skeet-debug.log");
            std::wstring dbg_directory, dbg_path;
            const std::wstring expected = dll_path(dbg_directory, dbg_path)
                ? dbg_directory + L"\\skeet-debug.log" : L"skeet-debug.log";
            if (debug_size > 0)
                printf("[+] skeet-debug.log is being written beside skeet.dll (%lld bytes so far).\n",
                       debug_size);
            else
                printf("[-] skeet-debug.log was NOT created at %s within 1.5s of injection: "
                       "the diagnostic worker did not start.\n", narrow_utf8(expected).c_str());
        }

        VirtualFreeEx(process, remote_path, 0, MEM_RELEASE);
        CloseHandle(remote_thread);

        return exit_code != 0;
    }

    bool wait_and_inject(DWORD pid)
    {
        HANDLE process = OpenProcess(kProcessAccess, FALSE, pid);
        if (!process) { print_status("[-]", "Cannot open game process. Try administrator rights."); return false; }
        if (GetModBase(pid, L"skeet.dll")) {
            print_status("[-]", "skeet.dll is already loaded. Restart the game before updating/injecting.");
            CloseHandle(process);
            return false;
        }
        menu_gate::Sample stable_sample{};
        const bool result = wait_for_menu(process, pid, stable_sample) && download_latest_dll(false) &&
                            do_inject(process, pid, stable_sample);
        CloseHandle(process);
        return result;
    }

    // ---- post-injection watcher --------------------------------------------
    // After a successful inject the loader stays with the game: DLL status
    // transitions and a crash of the client must be reported here instead of
    // losing the console the moment LoadLibrary returns.
    FARPROC remote_export(HANDLE process, const wchar_t* module_name, const char* export_name)
    {
        const auto base = reinterpret_cast<std::uintptr_t>(
            GetModBase(GetProcessId(process), module_name));
        if (!base) return nullptr;
        IMAGE_DOS_HEADER dos{};
        if (!read_remote(process, base, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE)
            return nullptr;
        IMAGE_NT_HEADERS32 nt{};
        if (!read_remote(process, base + dos.e_lfanew, nt) ||
            nt.Signature != IMAGE_NT_SIGNATURE)
            return nullptr;
        const auto directory = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
        if (!directory.VirtualAddress || !directory.Size || directory.Size > 0x100000)
            return nullptr;
        IMAGE_EXPORT_DIRECTORY exports{};
        if (!read_remote(process, base + directory.VirtualAddress, exports) ||
            !exports.NumberOfNames || exports.NumberOfNames > 0x10000)
            return nullptr;
        const auto names = base + exports.AddressOfNames;
        const auto ordinals = base + exports.AddressOfNameOrdinals;
        const auto functions = base + exports.AddressOfFunctions;
        for (std::uint32_t index = 0; index < exports.NumberOfNames; ++index) {
            std::uint32_t name_rva = 0;
            std::uint16_t ordinal_word = 0;
            if (!read_remote(process, names + index * 4, name_rva) ||
                !read_remote(process, ordinals + index * 2, ordinal_word))
                return nullptr;
            const std::uint32_t ordinal = ordinal_word;
            char name[64]{};
            SIZE_T received = 0;
            if (!ReadProcessMemory(process, reinterpret_cast<const void*>(base + name_rva),
                                   name, sizeof(name) - 1, &received))
                return nullptr;
            name[received < sizeof(name) ? received : sizeof(name) - 1] = '\0';
            if (std::strcmp(name, export_name) != 0) continue;
            std::uint32_t function_rva = 0;
            if (ordinal >= exports.NumberOfFunctions ||
                !read_remote(process, functions + ordinal * 4, function_rva) ||
                !function_rva)
                return nullptr;
            if (function_rva >= directory.VirtualAddress &&
                function_rva < directory.VirtualAddress + directory.Size)
                return nullptr; // forwarded export, not a callable address
            return reinterpret_cast<FARPROC>(base + function_rva);
        }
        return nullptr;
    }

    // __cdecl no-argument probe: the remote thread exit code is the status.
    DWORD remote_status(HANDLE process, FARPROC entry)
    {
        if (!entry) return 0;
        HANDLE thread = CreateRemoteThread(
            process, nullptr, 0, reinterpret_cast<LPTHREAD_START_ROUTINE>(entry),
            nullptr, 0, nullptr);
        if (!thread) return 0;
        const DWORD waited = WaitForSingleObject(thread, 2000);
        DWORD code = 0;
        if (waited == WAIT_OBJECT_0) GetExitCodeThread(thread, &code);
        CloseHandle(thread);
        return waited == WAIT_OBJECT_0 ? code : 0;
    }

    // Read a text log sitting beside skeet.dll (same directory as the
    // loader). Keeps only the tail when the file outgrows the cap.
    std::string read_beside_dll_log(const wchar_t* name, std::size_t cap)
    {
        std::wstring directory, path;
        if (!dll_path(directory, path)) return {};
        const std::wstring report = directory + L"\\" + name;
        FILE* file = _wfopen(report.c_str(), L"rb");
        if (!file) return {};
        if (std::fseek(file, 0, SEEK_END) == 0) {
            const long size = std::ftell(file);
            if (size > static_cast<long>(cap))
                std::fseek(file, size - static_cast<long>(cap), SEEK_SET);
            else
                std::fseek(file, 0, SEEK_SET);
        }
        std::string text;
        text.resize(cap);
        const std::size_t got = fread(text.data(), 1, cap, file);
        text.resize(got);
        fclose(file);
        return text;
    }

    std::string read_startup_error()
    {
        return read_beside_dll_log(L"skeet-error.log", 4095);
    }

    void report_crash_diagnostics()
    {
        puts("[*] Reading skeet-debug.log / skeet-error.log beside skeet.dll...");
        const std::string reason = read_startup_error();
        if (!reason.empty())
            printf("[-] skeet-error.log: %s\n", reason.c_str());
        std::string dump = read_beside_dll_log(L"skeet-debug.log", 1u << 20);
        for (int attempt = 0; dump.empty() && attempt < 3; ++attempt) {
            Sleep(200); // last lines may still be flushing as the game dies
            dump = read_beside_dll_log(L"skeet-debug.log", 1u << 20);
        }
        if (dump.empty()) {
            std::wstring dbg_directory, dbg_path;
            const std::wstring expected = dll_path(dbg_directory, dbg_path)
                ? dbg_directory + L"\\skeet-debug.log" : L"skeet-debug.log";
            printf("[-] skeet-debug.log not found or empty at %s: the DLL worker thread never "
                   "started, or this is not the diagnostic DLL build.\n",
                   narrow_utf8(expected).c_str());
            debug_log("skeet-debug.log was absent/empty at %s when the loader checked after the crash.\n",
                      narrow_utf8(expected).c_str());
            return;
        }
        std::vector<std::string> lines;
        for (std::size_t begin = 0; begin < dump.size();) {
            std::size_t end = dump.find('\n', begin);
            if (end == std::string::npos) end = dump.size();
            std::string line = dump.substr(begin, end - begin);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty()) lines.push_back(line);
            begin = end + 1;
        }
        const auto contains = [](const std::string& line, const char* needle) {
            return line.find(needle) != std::string::npos;
        };
        std::string last_stage, last_exception, publishing, bridge_chosen;
        std::vector<std::string> finish_lines, xref_lines, return_lines;
        for (const auto& line : lines) {
            if (line.rfind("stage:", 0) == 0) last_stage = line;
            if (contains(line, "EXCEPTION code=")) last_exception = line;
            if (contains(line, "publishing cells:")) publishing = line;
            if (contains(line, "bridge_holder chosen:")) bridge_chosen = line;
            if (contains(line, "xref candidate")) xref_lines.push_back(line);
            if (contains(line, "return candidate")) return_lines.push_back(line);
            if (contains(line, "finish_final")) finish_lines.push_back(line);
        }
        printf("[*] skeet-debug.log: %zu lines beside skeet.dll; key lines follow "
               "(full dump appended to skeet-loader.log).\n", lines.size());
        if (!last_stage.empty()) printf("[*] last stage: %s\n", last_stage.c_str());
        if (!bridge_chosen.empty()) printf("[*] %s\n", bridge_chosen.c_str());
        for (const auto& line : return_lines) printf("[*] %s\n", line.c_str());
        for (const auto& line : xref_lines) printf("[*] %s\n", line.c_str());
        if (!publishing.empty()) printf("[*] %s\n", publishing.c_str());
        const std::size_t shown_from = finish_lines.size() > 15 ? finish_lines.size() - 15 : 0;
        for (std::size_t i = shown_from; i < finish_lines.size(); ++i)
            printf("[*] %s\n", finish_lines[i].c_str());
        if (!last_exception.empty())
            printf("[-] last fault: %s\n", last_exception.c_str());
        if (contains(publishing, "same=0"))
            puts("[-] VERDICT: cell 43468350 was overwritten with a slot different from "
                 "bridge_holder (matrix/xref candidate mismatch).");
        else if (contains(publishing, "same=1"))
            puts("[*] bridge_holder and matrix slots agree; that candidate is not the mismatch.");
        if (last_exception.empty())
            puts("[*] No hard EXCEPTION was logged before exit: death came without a "
                 "vectored-handler fault, or on a clean engine-exit path. The last stage "
                 "above is where it died.");
        else
            puts("[-] The faulting module/RVA and registers are in the EXCEPTION line above.");
        debug_log("\n===== skeet-debug.log full dump (appended by loader after crash) =====\n");
        debug_log("%s\n", dump.c_str());
        debug_log("===== end skeet-debug.log dump =====\n");
    }

    void report_dll_status(DWORD value)
    {
        switch (value) {
        case 2: puts("[+] DLL is ready."); break;
        case 3: puts("[!] DLL initialization failed."); break;
        case 4: puts("[!] DLL cleanup failed; partial state retained."); break;
        case 5: puts("[*] DLL is stopping."); break;
        case 6: puts("[*] DLL stopped."); break;
        default: return;
        }
        if (value == 3 || value == 4) {
            const std::string reason = read_startup_error();
            if (!reason.empty())
                printf("[-] %s\n", reason.c_str());
            else
                puts("[-] See the skeet error window for the reason.");
        }
    }

    void report_game_exit(DWORD code)
    {
        const char* exception = nullptr;
        switch (code) {
        case 0xC0000005ul: exception = "ACCESS_VIOLATION"; break;
        case 0xC0000017ul: exception = "NO_MEMORY"; break;
        case 0xC000001Dul: exception = "ILLEGAL_INSTRUCTION"; break;
        case 0xC0000025ul: exception = "NONCONTINUABLE_EXCEPTION"; break;
        case 0xC0000094ul: exception = "INTEGER_DIVIDE_BY_ZERO"; break;
        case 0xC0000096ul: exception = "PRIVILEGED_INSTRUCTION"; break;
        case 0xC00000FDul: exception = "STACK_OVERFLOW"; break;
        case 0xC0000135ul: exception = "DLL_NOT_FOUND"; break;
        case 0xC0000138ul: exception = "ORDINAL_NOT_FOUND"; break;
        case 0xC0000142ul: exception = "DLL_INIT_FAILED"; break;
        case 0xC0000374ul: exception = "HEAP_CORRUPTION"; break;
        case 0xC0000409ul: exception = "STACK_BUFFER_OVERRUN (fail-fast)"; break;
        case 0xC000041Dul: exception = "FATAL_USER_CALLBACK_EXCEPTION"; break;
        case 0xE06D7363ul: exception = "uncaught C++ exception"; break;
        default: break;
        }
        if (code == 0xC000013Aul) {
            puts("[*] csgo.exe was terminated (console close or Ctrl+C).");
        } else if (code == 0x64ul) {
            puts("[-] csgo.exe died with exit code 100 (0x64): the Source engine masks a "
                 "fatal fault as exit 100, so the real reason is in skeet-debug.log.");
        } else if (exception) {
            printf("[-] csgo.exe crashed with 0x%08lX (%s)\n", code, exception);
            puts("[-] Check skeet-loader.log and Event Viewer (Application) for the faulting module.");
        } else if (code == 0) {
            puts("[+] csgo.exe exited normally.");
        } else {
            printf("[*] csgo.exe exited with code 0x%08lX.\n", code);
        }
        if (code != 0 && code != 0xC000013Aul)
            report_crash_diagnostics();
    }

    void watch_injected_game(HANDLE process)
    {
        puts("[*] Watching csgo.exe; the loader stays open until the game exits.");
        const ULONGLONG started = GetTickCount64();
        ULONGLONG last_resolve = 0, last_probe = 0, last_beat = started;
        FARPROC status_entry = nullptr;
        bool announced = false, resolve_gave_up = false, probe_lost = false;
        unsigned probe_failures = 0;
        for (;;) {
            const DWORD alive = WaitForSingleObject(process, 500);
            if (alive == WAIT_OBJECT_0) break;
            if (alive == WAIT_FAILED) {
                error_status("Lost access to the game process.", GetLastError());
                Sleep(3000);
                return;
            }
            const ULONGLONG now = GetTickCount64();
            if (!announced && !probe_lost) {
                if (!status_entry && !resolve_gave_up && now - last_resolve >= 1000) {
                    last_resolve = now;
                    status_entry = remote_export(process, L"skeet.dll", "SkeetGetStatus");
                    if (!status_entry && now - started > 15000) {
                        resolve_gave_up = true;
                        debug_log("SkeetGetStatus never resolved; process watch only.\n");
                    }
                }
                if (status_entry && now - last_probe >= 700) {
                    last_probe = now;
                    const DWORD value = remote_status(process, status_entry);
                    if (value >= 2 && value <= 6) {
                        announced = true;
                        report_dll_status(value);
                    } else if (value != 1 && ++probe_failures >= 5) {
                        probe_lost = true;
                        debug_log("DLL status probe failed repeatedly; process watch only.\n");
                    }
                }
            }
            if (now - last_beat >= 60000) {
                printf("[*] csgo.exe still running (%lu min)...\n",
                       static_cast<unsigned long>((now - started) / 60000));
                last_beat = now;
            }
        }
        DWORD exit_code = 0;
        if (!GetExitCodeProcess(process, &exit_code)) {
            error_status("Cannot read the game exit code.", GetLastError());
            Sleep(3000);
            return;
        }
        debug_log("csgo.exe exited with code 0x%08lX.\n", exit_code);
        report_game_exit(exit_code);
        Sleep(3000); // the verdict must stay readable
    }

    const char* CLIENT_VERSION = "2000258";

    LPSTR skip_token(LPSTR p) {
        if (*p == '"') { ++p; while (*p && *p != '"') ++p; if (*p == '"') ++p; }
        else           { while (*p && *p != ' ') ++p; }
        while (*p == ' ') ++p;
        return p;
    }

    void first_path(LPSTR p, char* out, size_t cap) {
        const char *b, *e;
        if (*p == '"') { b = p + 1; e = b; while (*e && *e != '"') ++e; }
        else           { b = p;     e = b; while (*e && *e != ' ') ++e; }
        size_t len = (size_t)(e - b); if (len >= cap) len = cap - 1;
        memcpy(out, b, len); out[len] = 0;
    }

    void pin_client_version(const char* gamedir) {
        char path[MAX_PATH * 2];
        snprintf(path, sizeof(path), "%s\\csgo\\steam.inf", gamedir);

        SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
        char in[16384]; DWORD n = 0;
        ReadFile(f, in, sizeof(in) - 1, &n, nullptr); in[n] = 0; CloseHandle(f);

        char out[16384]; size_t o = 0; bool done = false;
        auto append_fmt = [&](const char* fmt, const char* arg) {
            if (o >= sizeof(out)) return;
            int written = snprintf(out + o, sizeof(out) - o, fmt, arg);
            if (written > 0) {
                size_t avail = sizeof(out) - o - 1;
                o += static_cast<size_t>(written) < avail ? static_cast<size_t>(written) : avail;
            }
        };
        for (const char* p = in; *p; ) {
            const char* eol = p; while (*eol && *eol != '\n') ++eol;
            size_t len = static_cast<size_t>(eol - p);
            while (len > 0 && p[len - 1] == '\r') --len;
            if (_strnicmp(p, "ClientVersion=", 14) == 0) {
                append_fmt("ClientVersion=%s\r\n", CLIENT_VERSION);
                done = true;
            } else if (o + len + 2 < sizeof(out)) {
                memcpy(out + o, p, len); o += len; out[o++] = '\r'; out[o++] = '\n';
            }
            p = *eol ? eol + 1 : eol;
        }
        if (!done) append_fmt("ClientVersion=%s\r\n", CLIENT_VERSION);

        f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) { DWORD w; WriteFile(f, out, static_cast<DWORD>(o), &w, nullptr); CloseHandle(f); }
    }

    bool get_steam_install_path(char* out_path, DWORD size) {
        if (!out_path || size == 0) return false;
        HKEY hKey;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD type = REG_SZ;
            DWORD buf_size = size - 1;
            if (RegQueryValueExA(hKey, "SteamPath", nullptr, &type, (LPBYTE)out_path, &buf_size) == ERROR_SUCCESS &&
                (type == REG_SZ || type == REG_EXPAND_SZ)) {
                out_path[buf_size] = '\0';
                RegCloseKey(hKey);
                return true;
            }
            RegCloseKey(hKey);
        }
        return false;
    }

    bool get_steam_active_user(char* out_user, DWORD size) {
        HKEY hKey;
        if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Valve\\Steam\\ActiveProcess", 0, KEY_READ, &hKey) == ERROR_SUCCESS) {
            DWORD type = REG_DWORD;
            DWORD user_id = 0;
            DWORD val_size = sizeof(user_id);
            if (RegQueryValueExA(hKey, "ActiveUser", nullptr, &type, (LPBYTE)&user_id, &val_size) == ERROR_SUCCESS) {
                RegCloseKey(hKey);
                if (user_id != 0) {
                    snprintf(out_user, size, "%lu", static_cast<unsigned long>(user_id));
                    return true;
                }
            }
            RegCloseKey(hKey);
        }
        return false;
    }

    bool get_steam_launch_options(const char* appid, char* out_options, DWORD size) {
        char steam_path[MAX_PATH] = {0};
        if (!get_steam_install_path(steam_path, sizeof(steam_path))) return false;

        for (int i = 0; steam_path[i]; i++) {
            if (steam_path[i] == '/') steam_path[i] = '\\';
        }

        char user_id[64] = {0};
        if (!get_steam_active_user(user_id, sizeof(user_id))) {
            char search_path[MAX_PATH];
            snprintf(search_path, sizeof(search_path), "%s\\userdata\\*", steam_path);
            WIN32_FIND_DATAA fd;
            HANDLE hFind = FindFirstFileA(search_path, &fd);
            if (hFind != INVALID_HANDLE_VALUE) {
                do {
                    if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] >= '0' && fd.cFileName[0] <= '9') {
                        lstrcpynA(user_id, fd.cFileName, sizeof(user_id));
                        break;
                    }
                } while (FindNextFileA(hFind, &fd));
                FindClose(hFind);
            }
        }

        if (!user_id[0]) return false;

        char vdf_path[MAX_PATH * 2];
        snprintf(vdf_path, sizeof(vdf_path), "%s\\userdata\\%s\\config\\localconfig.vdf", steam_path, user_id);

        HANDLE f = CreateFileA(vdf_path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;

        DWORD file_size = GetFileSize(f, nullptr);
        if (file_size == INVALID_FILE_SIZE || file_size == 0) {
            CloseHandle(f);
            return false;
        }

        char* buf = (char*)HeapAlloc(GetProcessHeap(), 0, file_size + 1);
        if (!buf) {
            CloseHandle(f);
            return false;
        }

        DWORD n = 0;
        ReadFile(f, buf, file_size, &n, nullptr);
        buf[n] = 0;
        CloseHandle(f);

        char app_key[32];
        snprintf(app_key, sizeof(app_key), "\"%s\"", appid);

        const char* p = strstr(buf, app_key);
        bool found = false;
        if (p) {
            const char* opt = strstr(p, "\"LaunchOptions\"");
            const char* brace = strchr(p, '{');
            if (brace && opt && opt > brace) {
                int depth = 1;
                const char* check = brace + 1;
                while (*check && check < opt && depth > 0) {
                    if (*check == '{') depth++;
                    else if (*check == '}') depth--;
                    check++;
                }
                if (depth > 0) {
                    opt = strchr(opt + 15, '"');
                    if (opt) {
                        opt++;
                        const char* end = strchr(opt, '"');
                        if (end) {
                            size_t len = (size_t)(end - opt);
                            if (len < size) {
                                memcpy(out_options, opt, len);
                                out_options[len] = 0;
                                found = true;
                            }
                        }
                    }
                }
            }
        }

        HeapFree(GetProcessHeap(), 0, buf);
        return found;
    }

    bool get_game_install_path(const char* game_name, char* out_path, DWORD size) {
        char cur[MAX_PATH];
        if (GetCurrentDirectoryA(MAX_PATH, cur)) {
            char exe_check[MAX_PATH];
            snprintf(exe_check, sizeof(exe_check), "%s\\csgo.exe", cur);
            if (GetFileAttributesA(exe_check) != INVALID_FILE_ATTRIBUTES) {
                lstrcpynA(out_path, cur, size);
                return true;
            }
        }

        char steam_path[MAX_PATH] = {0};
        if (!get_steam_install_path(steam_path, sizeof(steam_path))) return false;

        for (int i = 0; steam_path[i]; i++) {
            if (steam_path[i] == '/') steam_path[i] = '\\';
        }

        auto CheckPath = [&](const char* lib) -> bool {
            char full_path[MAX_PATH * 2];
            snprintf(full_path, sizeof(full_path), "%s\\steamapps\\common\\%s", lib, game_name);
            char exe_check[MAX_PATH * 2];
            snprintf(exe_check, sizeof(exe_check), "%s\\csgo.exe", full_path);
            return GetFileAttributesA(exe_check) != INVALID_FILE_ATTRIBUTES;
        };

        if (CheckPath(steam_path)) {
            snprintf(out_path, size, "%s\\steamapps\\common\\%s", steam_path, game_name);
            return true;
        }

        char vdf_path[MAX_PATH * 2];
        snprintf(vdf_path, sizeof(vdf_path), "%s\\steamapps\\libraryfolders.vdf", steam_path);

        HANDLE f = CreateFileA(vdf_path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return false;

        char buf[16384];
        DWORD n = 0;
        bool found = false;
        if (ReadFile(f, buf, sizeof(buf) - 1, &n, nullptr)) {
            buf[n] = 0;
            const char* p = buf;
            while (true) {
                p = strstr(p, "\"path\"");
                if (!p) break;
                p += 6;
                p = strchr(p, '"');
                if (!p) break;
                p++;
                const char* end = strchr(p, '"');
                if (!end) break;

                char lib_path[MAX_PATH] = {0};
                size_t len = (size_t)(end - p);
                if (len < sizeof(lib_path)) {
                    memcpy(lib_path, p, len);
                    char clean_path[MAX_PATH] = {0};
                    int c_idx = 0;
                    for (size_t j = 0; j < len; j++) {
                        if (lib_path[j] == '\\' && lib_path[j+1] == '\\') {
                            clean_path[c_idx++] = '\\';
                            j++;
                        } else {
                            clean_path[c_idx++] = lib_path[j];
                        }
                    }
                    if (CheckPath(clean_path)) {
                        snprintf(out_path, size, "%s\\steamapps\\common\\%s", clean_path, game_name);
                        found = true;
                        break;
                    }
                }
                p = end + 1;
            }
        }
        CloseHandle(f);
        return found;
    }

    DWORD FindProcessId(const wchar_t* process_name) {
        PROCESSENTRY32W pe32;
        pe32.dwSize = sizeof(PROCESSENTRY32W);
        HANDLE hSnapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (hSnapshot == INVALID_HANDLE_VALUE) return 0;

        DWORD pid = 0;
        if (Process32FirstW(hSnapshot, &pe32)) {
            do {
                if (_wcsicmp(pe32.szExeFile, process_name) == 0) {
                    pid = pe32.th32ProcessID;
                    break;
                }
            } while (Process32NextW(hSnapshot, &pe32));
        }
        CloseHandle(hSnapshot);
        return pid;
    }

    bool created_steam_appid = false;

    void write_steam_appid(const char* game_dir, const char* appid) {
        char path[MAX_PATH * 2];
        snprintf(path, sizeof(path), "%s\\steam_appid.txt", game_dir);
        HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            created_steam_appid = true;
            DWORD w;
            WriteFile(f, appid, (DWORD)strlen(appid), &w, nullptr);
            CloseHandle(f);
        }
    }

    void delete_steam_appid(const char* game_dir) {
        char path[MAX_PATH * 2];
        snprintf(path, sizeof(path), "%s\\steam_appid.txt", game_dir);
        if (created_steam_appid) { DeleteFileA(path); created_steam_appid = false; }
    }

    bool is_wrapper_mode(const char* cmd) {
        if (!cmd || *cmd == 0) return false;
        char token[MAX_PATH] = {0};
        first_path((LPSTR)cmd, token, sizeof(token));
        size_t len = strlen(token);
        if (len >= 4 && _stricmp(token + len - 4, ".exe") == 0) {
            return true;
        }
        if (strstr(token, "csgo") != nullptr) {
            return true;
        }
        return false;
    }
}

int main()
{
    enable_console();
    SessionLog log;
    puts("[*] Checking for loader updates...");
    if (maybe_self_update())
        return 0; // a newer loader replaced this exe and was relaunched
    // Phase 1: the title alone, then it leaves the screen.
    print_banner();
    Sleep(800);
    clear_screen();
    // Phase 2: only the DLL check (text + download slider) lives here.
    puts("[*] Loader build v32 (self-updating, sha256-verified DLL). Expected DLL build marker: "
         "endscene-diag31.");
    puts("[*] Checking DLL update...");
    if (!download_latest_dll(true)) {
        puts("[-] DLL update failed; injection cancelled. See skeet-loader.log.");
        Sleep(2500);
        return 1;
    }
    Sleep(700); // the verdict is readable, then the screen becomes the menu
    clear_screen();
    // Try to get headless launch choice from environment variable
    char headless_env[32] = {0};
    GetEnvironmentVariableA("INJECTOR_HEADLESS", headless_env, sizeof(headless_env));
    int headless_choice = headless_env[0] ? atoi(headless_env) : 0;

    LPSTR cmd = skip_token(GetCommandLineA());
    bool wrapper_mode = is_wrapper_mode(cmd);

    if (wrapper_mode) {
        // Steam launch option wrapper mode
        SetEnvironmentVariableA("SteamAppId",  "730");
        SetEnvironmentVariableA("SteamGameId", "730");

        char exe[MAX_PATH * 2] = {0}, dir[MAX_PATH * 2] = {0};
        first_path(cmd, exe, sizeof(exe));
        lstrcpynA(dir, exe, sizeof(dir));
        if (char* s = strrchr(dir, '\\')) *s = 0; else dir[0] = 0;

        if (dir[0]) {
            char pin[8]{};
            if (GetEnvironmentVariableA("SKEET_ALLOW_VERSION_PIN", pin, sizeof(pin)) && strcmp(pin, "1") == 0) pin_client_version(dir);
            write_steam_appid(dir, "730");
        }

        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0,
                            nullptr, dir[0] ? dir : nullptr, &si, &pi)) {
            error_status("Failed to launch the game.", GetLastError());
            if (dir[0]) delete_steam_appid(dir);
            MessageBoxA(nullptr, "failed to launch the game!\ncheck the path in your launch options.",
                        "skeet loader", MB_ICONERROR);
            return 1;
        }

        const bool injected = wait_and_inject(pi.dwProcessId);
        if (injected)
            watch_injected_game(pi.hProcess);
        else
            Sleep(4000); // the failure message must stay readable
        if (dir[0]) delete_steam_appid(dir);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return injected ? 0 : 1;
    }

    // Otherwise, we are either Headless or Interactive
    char legacy_dir[MAX_PATH * 2] = {0};
    bool found_legacy = get_game_install_path("csgo legacy", legacy_dir, sizeof(legacy_dir));

    char normal_dir[MAX_PATH * 2] = {0};
    bool found_normal = get_game_install_path("Counter-Strike Global Offensive 730", normal_dir, sizeof(normal_dir));
    if (!found_normal) {
        found_normal = get_game_install_path("Counter-Strike Global Offensive", normal_dir, sizeof(normal_dir));
    }

    int choice = 0;
    if (headless_choice > 0) {
        choice = headless_choice;
    } else {
        // Phase 3: the DLL check already passed, the screen shows only the menu.
        printf("%s----------------------------------------------------------------%s\n", C_DIM, C_RESET);
        printf("   %sHow do you want to start CS:GO?%s\n", C_BOLD, C_RESET);
        printf("%s----------------------------------------------------------------%s\n", C_DIM, C_RESET);

        int item_num = 1;
        int opt1_map = 0;
        int opt2_map = 0;

        if (found_legacy) {
            printf("   %s[%d]%s Launch CS:GO Legacy and inject\n", C_CYAN, item_num, C_RESET);
            opt1_map = item_num;
            item_num++;
        }
        if (found_normal) {
            printf("   %s[%d]%s Launch CS:GO and inject\n", C_CYAN, item_num, C_RESET);
            opt2_map = item_num;
            item_num++;
        }

        printf("   %s[%d]%s Inject into a running csgo.exe\n", C_CYAN, item_num, C_RESET);
        int opt3_map = item_num;
        item_num++;

        printf("%s----------------------------------------------------------------%s\n", C_DIM, C_RESET);
        printf("   %sYour choice (1-%d)%s > ", C_BOLD, item_num - 1, C_RESET);
        fflush(stdout);
        char input[16] = {0};
        int user_select = 0;
        if (fgets(input, sizeof(input), stdin)) {
            user_select = atoi(input);
            debug_log("Selected option: %d\n", user_select);
        }

        if (opt1_map > 0 && user_select == opt1_map) {
            choice = 1;
        } else if (opt2_map > 0 && user_select == opt2_map) {
            choice = 2;
        } else if (user_select == opt3_map) {
            choice = 3;
        } else {
            puts("[-] Invalid choice.");
            Sleep(2000);
            return 1;
        }
        // Phase 4: the menu is gone; keep only the pick and the live activity.
        clear_screen();
        printf("[>] %s\n", choice == 1 ? "Launch CS:GO Legacy and inject" :
                           choice == 2 ? "Launch CS:GO and inject" :
                                        "Inject into a running csgo.exe");
    }

    if (choice == 3) {
        puts("[*] Waiting for csgo.exe to be launched...");
        DWORD pid = 0;
        while (pid == 0) {
            pid = FindProcessId(L"csgo.exe");
            if (pid == 0) {
                Sleep(500);
            }
        }
        debug_log("Found csgo.exe (PID: %lu).\n", pid);
        if (wait_and_inject(pid)) {
            debug_log("Injection completed.\n");
            HANDLE game = OpenProcess(kProcessAccess, FALSE, pid);
            if (game) {
                watch_injected_game(game);
                CloseHandle(game);
            } else if (GetLastError() == ERROR_INVALID_PARAMETER) {
                puts("[-] The game process exited right after injection.");
                Sleep(3000);
            } else {
                error_status("Cannot reopen the game for monitoring.", GetLastError());
                Sleep(3000);
            }
            return 0;
        } else {
            puts("[-] Injection failed.");
            Sleep(3000);
            return 1;
        }
    }

    const char* game_dir = (choice == 1) ? legacy_dir : normal_dir;
    const char* appid = (choice == 1) ? "4465480" : "730";

    if (choice == 1) {
        if (!found_legacy) {
            puts("[-] Error: CS:GO Legacy Standalone directory not found. Cannot launch.");
            Sleep(2000);
            return 1;
        }
        debug_log("Client version pinning is disabled unless explicitly enabled.\n");
        char pin[8]{};
        if (GetEnvironmentVariableA("SKEET_ALLOW_VERSION_PIN", pin, sizeof(pin)) && strcmp(pin, "1") == 0) pin_client_version(legacy_dir);

        debug_log("Setting Steam AppID environment variables.\n");
        SetEnvironmentVariableA("SteamAppId",  "730");
        SetEnvironmentVariableA("SteamGameId", "730");
    } else {
        if (!found_normal) {
            puts("[-] Error: CS:GO Legacy Beta Branch directory not found. Cannot launch.");
            Sleep(2000);
            return 1;
        }
    }

    char steam_opts[512] = {0};
    bool check_opts = get_steam_launch_options(appid, steam_opts, sizeof(steam_opts));
    if (choice == 1 && !check_opts) {
        check_opts = get_steam_launch_options("730", steam_opts, sizeof(steam_opts));
    }

    char final_args[1024] = {0};
    if (check_opts) {
        if (strstr(steam_opts, "-steam") == nullptr) {
            strcpy_s(final_args, "-steam ");
            strcat_s(final_args, steam_opts);
        } else {
            strcpy_s(final_args, steam_opts);
        }

        if (strstr(final_args, "-insecure") == nullptr) {
            strcat_s(final_args, " -insecure");
        }
    } else {
        strcpy_s(final_args, "-steam -insecure");
    }

    if (cmd && *cmd) {
        char temp[1024];
        snprintf(temp, sizeof(temp), "%s %s", final_args, cmd);
        lstrcpynA(final_args, temp, sizeof(final_args));
    }

    char exe_path[MAX_PATH * 3];
    snprintf(exe_path, sizeof(exe_path), "\"%s\\csgo.exe\" %s", game_dir, final_args);

    write_steam_appid(game_dir, "730");

    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    debug_log("Launching game: %s\n", exe_path);
    puts("[*] Launching game...");
    if (!CreateProcessA(nullptr, exe_path, nullptr, nullptr, FALSE, 0,
                        nullptr, game_dir, &si, &pi)) {
        puts("[-] Error: Failed to launch csgo.exe.");
        delete_steam_appid(game_dir);
        Sleep(2000);
        return 1;
    }

    debug_log("Game process spawned.\n");
    const bool injected = wait_and_inject(pi.dwProcessId);
    delete_steam_appid(game_dir);
    if (injected)
        watch_injected_game(pi.hProcess);
    else
        Sleep(4000); // the failure message must stay readable

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return injected ? 0 : 1;
}
