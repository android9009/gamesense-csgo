#include <Windows.h>

#include "Catalog.h"
#include "Log.h"
#include "Net.h"
#include "Targets.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace nl::catalog {
namespace {

// One in-flight refresh per injectable cheat: the two products publish their
// manifests from different repositories, so a shared slot would let the skeet
// answer overwrite the neverlose list.
struct PendingRefresh {
    std::mutex mutex;
    std::thread worker;
    std::atomic<bool> busy{false};
    bool ready = false;
    bool ok = false;
    Catalog catalog;
    std::string message;
};

std::array<PendingRefresh, static_cast<std::size_t>(targets::kTargetCount)>& State() {
    static std::array<PendingRefresh, static_cast<std::size_t>(targets::kTargetCount)> state;
    return state;
}

std::size_t IndexOf(std::string_view cheatId) {
    for (int i = 0; i < targets::kTargetCount; ++i) {
        if (cheatId == targets::kTargets[i].id) return static_cast<std::size_t>(i);
    }
    return 0;
}

// Skeet is published straight from the branch: there is no manifest to poll
// and no version list, so the "last update" is simply the newest commit on
// the branch that touched binaries/skeet.dll.
constexpr const char* kSkeetCommitsApiUrl =
    "https://api.github.com/repos/android9009/gamesense-csgo/commits"
    "?sha=arena%2F676971c5-gamesense-csgo&path=binaries%2Fskeet.dll&per_page=1";

std::time_t ParseIso8601Utc(std::string_view text) {
    int year{}, mon{}, day{}, hour{}, minute{}, second{};
    if (std::sscanf(text.data(), "%d-%d-%dT%d:%d:%d", &year, &mon, &day, &hour, &minute,
                    &second) != 6)
        return 0;
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = second;
#ifdef _WIN32
    return _mkgmtime(&tm);
#else
    return timegm(&tm);
#endif
}

struct SkeetProbe {
    std::mutex mutex;
    std::thread worker;
    std::atomic<bool> busy{false};
    bool ready = false;
    std::time_t when = 0;
};

SkeetProbe& ProbeState() {
    static SkeetProbe state;
    return state;
}

} // namespace

void StartRemoteRefresh(std::string_view cheatId, std::wstring url,
                        std::filesystem::path versionsDir, std::string dllName) {
    if (url.empty()) return;

    PendingRefresh& state = State()[IndexOf(cheatId)];
    bool expected = false;
    if (!state.busy.compare_exchange_strong(expected, true)) {
        Log("Remote catalog refresh for {} already in flight", std::string(cheatId));
        return;
    }
    if (state.worker.joinable()) state.worker.join();

    state.worker = std::thread([&state, cheatId = std::string(cheatId), url = std::move(url),
                                versionsDir = std::move(versionsDir),
                                dllName = std::move(dllName)] {
        Catalog fetched;
        fetched.cheatId = cheatId;
        fetched.dllName = dllName;
        std::string message;
        bool ok = false;

        // Raw URLs are cached per address, so ask for a fresh copy explicitly.
        std::wstring fetchUrl = url;
        fetchUrl += fetchUrl.find(L'?') == std::wstring::npos ? L'?' : L'&';
        fetchUrl += L"t=" + std::to_wstring(GetTickCount64());

        const net::TextResult text = net::GetText(fetchUrl, 4u * 1024u * 1024u);
        if (!text.ok) {
            message = "remote " + cheatId + " catalog unavailable (" + text.error +
                      "); using the bundled catalog";
        } else {
            std::string parseError;
            if (!ParseManifest(text.body, fetched, &parseError)) {
                message = "remote " + cheatId + " catalog rejected (" + parseError +
                          "); using the bundled catalog";
            } else {
                if (fetched.cheatId.empty()) fetched.cheatId = cheatId;
                if (fetched.dllName.empty()) fetched.dllName = dllName;
                if (fetched.manifestUrl.empty()) fetched.manifestUrl = net::Narrow(url);
                fetched.source = "remote " + net::Narrow(url);
                ScanLocalVersions(versionsDir, fetched);
                ok = true;
                message = cheatId + " catalog refreshed from " + net::Narrow(url);
            }
        }

        {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.ready = true;
            state.ok = ok;
            if (ok) state.catalog = std::move(fetched);
            state.message = std::move(message);
        }
        state.busy.store(false, std::memory_order_release);
    });
}

bool ApplyRemoteRefresh(std::string_view cheatId, Catalog& target, std::string& message) {
    PendingRefresh& state = State()[IndexOf(cheatId)];
    bool ready = false;
    bool applied = false;
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        ready = state.ready;
        applied = state.ok;
        if (ready) {
            state.ready = false;
            message = state.message;
            if (state.ok) {
                // Keep the live selection hints: local install state already
                // travelled with the fetched catalog.
                target = std::move(state.catalog);
                state.catalog = Catalog{};
            }
        }
    }
    return ready && applied;
}

void WaitForRemoteRefresh() {
    for (PendingRefresh& state : State()) {
        if (state.worker.joinable()) state.worker.join();
    }
    SkeetProbe& probe = ProbeState();
    if (probe.worker.joinable()) probe.worker.join();
}

std::time_t FetchSkeetLastUpdateTime() {
    const net::TextResult text =
        net::GetText(net::Widen(kSkeetCommitsApiUrl), 1024u * 1024u);
    if (!text.ok) {
        Log("skeet update probe: commits fetch failed ({})", text.error);
        return 0;
    }
    const std::string_view body = text.body;
    // The commits list is newest first; its first "date" is the commit time
    // of the latest build push (author and committer stamps agree here).
    // Keep scanning if a stamp ever fails to parse instead of giving up.
    std::size_t search_from = 0;
    for (int attempt = 0; attempt < 8; ++attempt) {
        const std::size_t key = body.find("\"date\"", search_from);
        if (key == std::string_view::npos) return 0;
        search_from = key + 6;
        const std::size_t colon = body.find(':', search_from);
        if (colon == std::string_view::npos) return 0;
        const std::size_t open = body.find('"', colon + 1);
        if (open == std::string_view::npos) return 0;
        const std::size_t close = body.find('"', open + 1);
        if (close == std::string_view::npos) return 0;
        search_from = close + 1;
        if (const std::time_t when = ParseIso8601Utc(body.substr(open + 1, close - open - 1)))
            return when;
    }
    Log("skeet update probe: no parseable date in commits response");
    return 0;
}

void SaveSkeetLastUpdateFile(const std::filesystem::path& path, std::time_t when) {
    if (when == 0 || path.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return;
    std::ofstream out(path, std::ios::trunc);
    if (out.is_open()) out << static_cast<long long>(when);
}

std::time_t ReadSkeetLastUpdateFile(const std::filesystem::path& path) {
    std::ifstream in(path);
    if (!in.is_open()) return 0;
    long long value = 0;
    if (!(in >> value) || value <= 0) return 0;
    return static_cast<std::time_t>(value);
}

void StartSkeetUpdateProbe(std::filesystem::path lastUpdateFile) {
    SkeetProbe& state = ProbeState();
    bool expected = false;
    if (!state.busy.compare_exchange_strong(expected, true)) return;
    if (state.worker.joinable()) state.worker.join();

    // Seed from the cached probe result so "Updated" is right immediately,
    // even before (or without) a successful commits fetch.
    {
        std::lock_guard<std::mutex> lock(state.mutex);
        const std::time_t cached = ReadSkeetLastUpdateFile(lastUpdateFile);
        // On a re-probe the in-memory value may already be fresher than the
        // cache; never regress it back to the seeded stamp.
        if (cached != 0 && state.when == 0) {
            state.when = cached;
            state.ready = true;
        }
    }

    state.worker = std::thread([&state, lastUpdateFile = std::move(lastUpdateFile)] {
        std::time_t fetched = 0;
        for (int attempt = 0; attempt < 3 && fetched == 0; ++attempt) {
            if (attempt > 0) std::this_thread::sleep_for(std::chrono::seconds(1));
            fetched = FetchSkeetLastUpdateTime();
        }
        if (fetched != 0) {
            SaveSkeetLastUpdateFile(lastUpdateFile, fetched);
            std::lock_guard<std::mutex> lock(state.mutex);
            state.when = fetched;
            state.ready = true;
        }
        // On failure keep the seeded cache instead of blanking the field.
        state.busy.store(false, std::memory_order_release);
    });
}

bool ApplySkeetUpdateProbe(std::time_t& when) {
    SkeetProbe& state = ProbeState();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.ready) return false;
    state.ready = false;
    when = state.when;
    return when != 0;
}

} // namespace nl::catalog
