#include <Windows.h>

#include "Launch.h"
#include "Game.h"
#include "Format.h"
#include "Inject.h"
#include "Log.h"
#include "MenuGate.h"
#include "Net.h"
#include "Paths.h"
#include "Sha256.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace nl::launch {
namespace {

std::mutex g_mutex;
Snapshot g_snapshot;
std::thread g_worker;
std::shared_ptr<net::Progress> g_progress;
std::atomic<bool> g_running{false};

struct Job {
    catalog::VersionEntry entry;
    const targets::TargetInfo* target = &targets::Default();
    std::wstring url;
    std::filesystem::path versionsDir;  // <temp>\nl\versions\<cheat>
};

// GitHub serves raw/<branch>/<path> through a cache keyed by the URL, so the
// same link can hand back the previous build for minutes after a publish. Both
// the manifest and the dll therefore get a nonce that changes with every run.
std::wstring CacheBusted(const std::wstring& url, std::wstring_view tag) {
    if (url.empty()) return url;
    std::wstring out = url;
    out += out.find(L'?') == std::wstring::npos ? L'?' : L'&';
    out.append(tag);
    return out;
}

std::wstring ShortSha(const std::string& sha) {
    return net::Widen(sha.size() > 12 ? sha.substr(0, 12) : sha);
}

// Re-reads the published manifest on the worker thread so a build published
// while the loader was open is picked up instead of the one cached at startup.
// Only the job's own copy is touched, never the shared catalog.
void RefreshJobEntry(Job& job) {
    const catalog::Catalog& active = catalog::For(job.target->id);
    if (active.manifestUrl.empty()) return;

    const std::wstring manifestUrl =
        CacheBusted(net::Widen(active.manifestUrl), L"t=" + std::to_wstring(GetTickCount64()));
    const net::TextResult text = net::GetText(manifestUrl, 4u * 1024u * 1024u);
    if (!text.ok) {
        Log("Manifest refresh failed ({}); using the catalog loaded at startup", text.error);
        return;
    }

    catalog::Catalog fresh;
    std::string parseError;
    if (!catalog::ParseManifest(text.body, fresh, &parseError)) {
        Log("Manifest refresh rejected ({}); using the catalog loaded at startup", parseError);
        return;
    }
    if (fresh.repo.empty()) fresh.repo = active.repo;

    for (const auto& candidate : fresh.versions) {
        if (candidate.id != job.entry.id) continue;
        if (!job.entry.sha256.empty() && candidate.sha256 != job.entry.sha256) {
            Log("Catalog moved for '{}': {} -> {}", candidate.id, net::Narrow(ShortSha(job.entry.sha256)),
                net::Narrow(ShortSha(candidate.sha256)));
        }
        job.entry = candidate;
        if (job.entry.published)
            job.url = catalog::RawUrlWide(fresh, job.entry);
        else
            job.url.clear();
        return;
    }
    Log("Refreshed catalog has no entry for '{}'", job.entry.id);
}

void SetStatus(Stage stage, float progress, std::string status, std::string detail = {}) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_snapshot.stage = stage;
    g_snapshot.progress = progress;
    g_snapshot.status = std::move(status);
    if (!detail.empty()) g_snapshot.detail = std::move(detail);
}

void Fail(std::string status, std::string detail) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_snapshot.stage = Stage::Failed;
        g_snapshot.progress = 1.f;
        g_snapshot.status = status;
        g_snapshot.detail = std::move(detail);
        g_snapshot.finished = true;
        g_snapshot.running = false;
        g_snapshot.ok = false;
    }
    Log("Launch failed: {}", status);
}

void Succeed(std::string status, std::string detail, std::filesystem::path dll) {
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_snapshot.stage = Stage::Done;
        g_snapshot.progress = 1.f;
        g_snapshot.status = std::move(status);
        g_snapshot.detail = std::move(detail);
        g_snapshot.dll = std::move(dll);
        g_snapshot.finished = true;
        g_snapshot.running = false;
        g_snapshot.ok = true;
    }
    Log("Launch finished");
}

std::string FormatMegabytes(std::uint64_t bytes) {
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.1f MB", mb);
    return buffer;
}

bool HashFile(const std::filesystem::path& path, std::array<std::uint8_t, 32>& digest,
              std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        error = "cannot open " + path.string() + " for hashing";
        return false;
    }
    crypto::Sha256 sha;
    std::array<char, 64 * 1024> buffer{};
    while (in.good()) {
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize read = in.gcount();
        if (read > 0) sha.Update(buffer.data(), static_cast<std::size_t>(read));
    }
    if (!in.eof() && in.fail()) {
        error = "failed while reading " + path.string();
        return false;
    }
    digest = sha.Final();
    return true;
}

// Leaves a breadcrumb inside the game's nl folder: which build ran, from where,
// and when. Also proves the loader can write there before the DLL tries to.
bool WriteProvenance(const std::filesystem::path& cloudDir, const std::string& text) {
    std::error_code ec;
    std::filesystem::create_directories(cloudDir, ec);
    if (ec) return false;
    std::ofstream out(cloudDir / "loader.txt", std::ios::trunc);
    if (!out.is_open()) return false;
    out << text;
    return out.good();
}

// The game maps the dll from %TEMP%\nl\stage\<pid>, never from the cache and
// never from the loader folder; the copy is deleted once csgo.exe exits, so
// nothing stays on disk holding a usable cheat image.
//
// The file keeps its published name (skeet.dll, neverlose.dll): gamesense locates
// its own module by name and refuses to initialise ("common-controls exports")
// when it is mapped from a renamed copy. The pid folder keeps two runs apart.
std::filesystem::path StageDll(const std::filesystem::path& dll, const std::string& dllName,
                               unsigned long pid) {
    if (!std::filesystem::is_regular_file(dll)) return {};
    const std::filesystem::path dir = nl::StageDir() / std::to_string(pid);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) {
        Log("Could not create the staging folder {}: {}", dir.string(), ec.message());
        return {};
    }
    std::filesystem::path target = dir / dllName;
    std::filesystem::remove(target, ec);
    ec.clear();
    std::filesystem::copy_file(dll, target, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        Log("Could not stage the dll in temp: {}", ec.message());
        return {};
    }
    return target;
}

std::string Timestamp() {
    const std::time_t now = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &now);
#else
    localtime_r(&now, &tm);
#endif
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &tm);
    return buffer;
}

// Port of skeet-loader.exe's build check: the diagnostic DLL carries the
// "bridge_holder chosen" phrase, the endscene-diag31 build marker and the wide
// "skeet-debug.log" name it will write once it runs. A copy missing any of
// them is stale and must not be injected blind.
bool DllHasDiagnosticMarkers(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) return false;
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)),
                                    std::istreambuf_iterator<char>());
    if (bytes.empty()) return false;
    const auto contains = [&bytes](const std::uint8_t* needle, std::size_t len) {
        return len <= bytes.size() &&
               std::search(bytes.begin(), bytes.end(), needle, needle + len) != bytes.end();
    };
    static constexpr char ascii_marker[] = "bridge_holder chosen";
    if (!contains(reinterpret_cast<const std::uint8_t*>(ascii_marker), sizeof(ascii_marker) - 1))
        return false;
    static constexpr char build_marker[] = "endscene-diag31";
    if (!contains(reinterpret_cast<const std::uint8_t*>(build_marker), sizeof(build_marker) - 1))
        return false;
    std::vector<std::uint8_t> wide_marker;
    for (const wchar_t c : std::wstring(L"skeet-debug.log")) {
        wide_marker.push_back(static_cast<std::uint8_t>(c));
        wide_marker.push_back(0);
    }
    return contains(wide_marker.data(), wide_marker.size());
}

// Manifest-driven resolution (neverlose): prefer a hash-matching local
// candidate, otherwise download the published build into the temp cache.
bool ResolveCatalogDll(const Job& job, const catalog::VersionEntry& entry,
                       std::filesystem::path& localDll, bool& downloadedNow) {
        SetStatus(Stage::Prepare, 0.04f, "Preparing " + entry.Label());

        // Resolution order, best first: the path the catalog scanned, the temp
        // cache, then builds shipped with the loader. A candidate is only used when
        // its hash matches the published one, so a leftover file can never reach the
        // game; files that do not match are left where they are.
        const char* const dllName = job.target->dllName;
        const std::filesystem::path cacheDll = job.versionsDir / entry.id / dllName;
        const std::filesystem::path root = LoaderRoot();
        const std::array<std::filesystem::path, 5> candidates{
            entry.localDll,
            cacheDll,
            root / dllName,
            root / "versions" / entry.id / dllName,
            root / "versions" / job.target->id / dllName,
        };

        // Skeet without a hash from a manifest fetched this run (startup catalog
        // hashes are cleared for branch-published builds): never bless a cached
        // file, go straight to downloading the current branch build below.
        const bool skeetFreshFirst = job.target->id == std::string("skeet") &&
                                     entry.sha256.empty() && entry.published && !job.url.empty();
        if (skeetFreshFirst)
            Log("skeet: no fresh manifest hash; downloading the current branch build "
                "instead of using a cached dll");
        for (const std::filesystem::path& candidate : candidates) {
            if (skeetFreshFirst) break;
            if (candidate.empty()) continue;
            std::error_code candidateEc;
            if (!std::filesystem::is_regular_file(candidate, candidateEc) || candidateEc) continue;
            if (entry.sha256.empty()) {
                localDll = candidate;
                Log("Using the unverified dll at {}", localDll.string());
                break;
            }
            std::array<std::uint8_t, 32> digest{};
            std::string hashError;
            if (!HashFile(candidate, digest, hashError)) continue;
            if (!crypto::MatchesHex(digest, entry.sha256)) {
                Log("Ignoring {}: it is not the published build, the file stays untouched",
                    candidate.string());
                continue;
            }
            localDll = candidate;
            Log("Using the dll at {}", localDll.string());
            break;
        }


        if (localDll.empty()) {
            if (job.url.empty()) {
                Fail("no published build for " + entry.Label(),
                     std::string("the ") + job.target->id + " catalog gives no ref/path for '" +
                         entry.id + "', and " + cacheDll.string() +
                         " does not exist. Publish it or drop the DLL there.");
                return false;
            }

            // An outdated build in the temp cache is replaced by the published one;
            // copies the user placed himself are never deleted, only ignored above.
            std::error_code staleEc;
            if (!entry.sha256.empty() && std::filesystem::exists(cacheDll, staleEc)) {
                Log("Replacing the cached build at {}", cacheDll.string());
                std::filesystem::remove(cacheDll, staleEc);
            }
            localDll = cacheDll;

            g_progress->received.store(0, std::memory_order_relaxed);
            g_progress->total.store(0, std::memory_order_relaxed);
            // The source URL lives in the log; the panel shows progress only, so a
            // slow line does not look like a stuck loader.
            Log("Downloading {} from {}", entry.id, net::Narrow(job.url));
            SetStatus(Stage::Download, 0.10f, "Downloading " + entry.Label());

            // The nonce keeps a cached copy of the previous build out of the way.
            std::wstring downloadUrl = CacheBusted(job.url, L"sha=" + ShortSha(entry.sha256));
            net::DownloadResult download =
                net::DownloadFile(downloadUrl, localDll, g_progress, 512u * 1024u * 1024u);
            if (!download.ok) {
                // Fresh download was the whole point of running without a hash;
                // only a dll placed next to the loader itself may stand in for
                // it (never the temp cache, which is exactly the stale copy).
                bool placed = false;
                if (skeetFreshFirst) {
                    const std::array<std::filesystem::path, 3> placedCandidates{
                        root / dllName,
                        root / "versions" / entry.id / dllName,
                        root / "versions" / job.target->id / dllName,
                    };
                    for (const std::filesystem::path& candidate : placedCandidates) {
                        std::error_code placedEc;
                        if (std::filesystem::is_regular_file(candidate, placedEc) && !placedEc) {
                            localDll = candidate;
                            placed = true;
                            Log("WARNING: download failed ({}); using the unverified dll "
                                "placed at {} instead",
                                download.error, localDll.string());
                            break;
                        }
                    }
                }
                if (!placed) {
                    Fail("download failed for " + entry.id, download.error);
                    return false;
                }
            } else {
                downloadedNow = true;
            }

            // A stale proxy or CDN entry can still slip through; one clean retry.
            if (!entry.sha256.empty()) {
                std::array<std::uint8_t, 32> digest{};
                std::string hashError;
                if (HashFile(localDll, digest, hashError) && !crypto::MatchesHex(digest, entry.sha256)) {
                    Log("Downloaded build did not match {}; downloading it once more",
                        entry.sha256);
                    std::error_code retryEc;
                    std::filesystem::remove(localDll, retryEc);
                    downloadUrl = CacheBusted(job.url,
                        L"sha=" + ShortSha(entry.sha256) + L"&retry=" +
                            std::to_wstring(GetTickCount64()));
                    download =
                        net::DownloadFile(downloadUrl, localDll, g_progress, 512u * 1024u * 1024u);
                    if (!download.ok) {
                        Fail("download failed for " + entry.id, download.error);
                        return false;
                    }
                }
            }
        } else {
            SetStatus(Stage::Prepare, 0.35f, "Using local build " + entry.Label());
        }
    return true;
}

// Skeet delivery without a manifest: always pull the current branch build.
// There is no version to pin and no fallback to a cached copy -- a failed
// download fails the launch, because a stale dll is worse than none.
bool FetchFreshSkeetDll(const Job& job, std::filesystem::path& outDll) {
    static constexpr const char* kSkeetDllUrl =
        "https://github.com/android9009/gamesense-csgo/raw/arena/676971c5-gamesense-csgo"
        "/binaries/skeet.dll";

    // Best effort (the "last update ... ago" line and the UI field); the
    // download below is the part that must succeed.
    const std::time_t lastUpdate = catalog::FetchSkeetLastUpdateTime();
    if (lastUpdate != 0) {
        catalog::SaveSkeetLastUpdateFile(job.versionsDir / "last_update.txt", lastUpdate);
        Log("skeet: last update on GitHub was {} ago", FormatRelativeTime(lastUpdate));
        SetStatus(Stage::Prepare, 0.05f,
                  "Preparing skeet (updated " + FormatRelativeTime(lastUpdate) + ")");
    } else {
        Log("skeet: could not read the last-update time from GitHub; "
            "downloading the latest build anyway");
    }

    outDll = job.versionsDir / job.target->dllName;
    {
        std::error_code dirEc;
        std::filesystem::create_directories(outDll.parent_path(), dirEc);
        if (dirEc) {
            Fail("cannot create the cache folder", dirEc.message());
            return false;
        }
    }

    // github.com/raw/<branch>/... redirects to raw.githubusercontent.com,
    // whose CDN caches by branch URL for minutes and drops our ?t= nonce
    // on the redirect: launching right after a publish used to download
    // the PREVIOUS build (logs kept showing the old build tag). Resolve
    // the branch HEAD commit through the API instead and download by
    // immutable commit SHA, which the CDN serves fresh by construction.
    std::wstring downloadUrl;
    {
        const std::string apiUrl =
            "https://api.github.com/repos/android9009/gamesense-csgo/commits"
            "?sha=arena%2F676971c5-gamesense-csgo&path=binaries%2Fskeet.dll&per_page=1&t=" +
            std::to_string(GetTickCount64());
        const net::TextResult head = net::GetText(net::Widen(apiUrl), 1024u * 1024u);
        std::string commitSha;
        if (head.ok) {
            const std::size_t key = head.body.find("\"sha\"");
            if (key != std::string::npos) {
                const std::size_t colon = head.body.find(':', key + 5);
                const std::size_t open = colon == std::string::npos
                                             ? std::string::npos
                                             : head.body.find('"', colon + 1);
                if (open != std::string::npos && open + 41 <= head.body.size()) {
                    commitSha = head.body.substr(open + 1, 40);
                    for (const char c : commitSha) {
                        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                            commitSha.clear();
                            break;
                        }
                    }
                }
            }
        }
        if (!commitSha.empty()) {
            downloadUrl = net::Widen("https://raw.githubusercontent.com/android9009/gamesense-csgo/" +
                                     commitSha + "/binaries/skeet.dll");
            Log("skeet: branch HEAD {} (dll by commit)", commitSha.substr(0, 12));
        } else {
            Log("skeet: could not resolve branch HEAD via the API ({}); "
                "falling back to the branch raw URL",
                head.ok ? std::string("no sha in response") : head.error);
            downloadUrl = CacheBusted(net::Widen(kSkeetDllUrl),
                                      L"t=" + std::to_wstring(GetTickCount64()));
        }
    }
    g_progress->received.store(0, std::memory_order_relaxed);
    g_progress->total.store(0, std::memory_order_relaxed);
    Log("Downloading the latest skeet.dll from {}", net::Narrow(downloadUrl));
    SetStatus(Stage::Download, 0.10f, "Downloading the latest skeet.dll");

    const net::DownloadResult download =
        net::DownloadFile(downloadUrl, outDll, g_progress, 512u * 1024u * 1024u);
    if (!download.ok) {
        Fail("could not download the latest skeet.dll",
             download.error +
                 ". Nothing was injected: the loader never falls back to a "
                 "cached copy. Check the connection and retry.");
        return false;
    }

    std::array<std::uint8_t, 32> digest{};
    std::string hashError;
    if (HashFile(outDll, digest, hashError))
        Log("skeet: downloaded sha256 {}", crypto::ToHex(digest));
    return true;
}

void Run(Job job) {
    // Skeet has no manifest by design: the catalog entry only carries the UI
    // label, and the DLL is always downloaded fresh from the branch below, so
    // neither a stale catalog nor a stale cache can ever be injected.
    const bool skeet = job.target->id == std::string("skeet");
    if (skeet)
        job.entry.sha256.clear();
    else
        // Fresh manifest first: the shared catalog may predate the last publish.
        RefreshJobEntry(job);

    const catalog::VersionEntry& entry = job.entry;

    // A previous session may have died before its watcher removed the copy.
    {
        std::error_code stageEc;
        std::filesystem::remove_all(nl::StageDir(), stageEc);
    }

    std::filesystem::path localDll;
    bool downloadedNow = false;
    std::error_code ec;
    if (skeet) {
        SetStatus(Stage::Prepare, 0.04f, "Preparing skeet (latest build)");
        if (!FetchFreshSkeetDll(job, localDll)) return;
        downloadedNow = true;
    } else if (!ResolveCatalogDll(job, entry, localDll, downloadedNow)) {
        return;
    }

    if (!entry.sha256.empty()) {
        SetStatus(Stage::Verify, 0.55f, "Verifying " + entry.Label());
        std::array<std::uint8_t, 32> digest{};
        std::string hashError;
        if (!HashFile(localDll, digest, hashError)) {
            Fail("cannot hash " + localDll.filename().string(), hashError);
            return;
        }
        if (!crypto::MatchesHex(digest, entry.sha256)) {
            // A corrupted or swapped file must not reach the game. A copy fetched
            // by this run is removed so the next attempt downloads it again.
            if (downloadedNow) std::filesystem::remove(localDll, ec);
            Fail("hash mismatch for " + entry.Label(),
                 "expected " + entry.sha256 + ", got " + crypto::ToHex(digest) +
                     (downloadedNow ? ". The file was deleted; retry to download it again."
                                    : ". The file was left in place."));
            return;
        }
        Log("Verified sha256 for {}", entry.id);
    } else {
        SetStatus(Stage::Verify, 0.55f, "No published hash for " + entry.Label());
    }

    // The gamesense method proves the build itself as well: the sha256 can be
    // right while the served file is some older diagnostic build.
    if (job.target->id == std::string("skeet")) {
        SetStatus(Stage::Verify, 0.58f, "Checking the diagnostic build");
        if (!DllHasDiagnosticMarkers(localDll)) {
            Fail("wrong skeet.dll build",
                 "the file is not the endscene-diag31 diagnostic build (build marker / "
                 "skeet-debug.log writer missing). A stale copy was served, nothing was injected.");
            return;
        }
        Log("DLL build check OK: the DLL is the endscene-diag31 diagnostic build.");
    }

    SetStatus(Stage::FindGame, 0.62f, "Locating Counter-Strike: Global Offensive");
    const game::Install install = game::FindCsgo();
    if (!install.Valid()) {
        Fail("CS:GO was not found",
             "checked NL_GAME_DIR, the Steam libraries from the registry and "
             "C:\\Program Files (x86)\\Steam. Install the game under "
             "steamapps\\common\\Counter-Strike Global Offensive or set NL_GAME_DIR.");
        return;
    }

    // Only neverlose keeps its state inside <game>\nl; skeet is injected as-is,
    // so the loader must not create folders inside the game for it.
    if (job.target->gameFolder) {
        const std::filesystem::path cloudDir = game::CloudDir(install);
        const std::string provenance =
            "version: " + entry.id + "\nlabel: " + entry.Label() + "\nref: " + entry.ref +
            "\nsource: " + (job.url.empty() ? "(local build)" : net::Narrow(job.url)) +
            "\ndll: " + localDll.string() + "\ncloud: " + cloudDir.string() +
            "\ninstalled: " + Timestamp() + "\n";
        if (!WriteProvenance(cloudDir, provenance))
            Log("Could not write {} (the DLL will retry storage init)",
                (cloudDir / "loader.txt").string());
    }

    unsigned long pid = game::FindProcessId(L"csgo.exe");
    if (pid == 0) {
        SetStatus(Stage::StartGame, 0.70f, "Starting csgo.exe");
        const game::LaunchResult launched = game::LaunchCsgo(install);
        if (!launched.ok) {
            Fail("could not start csgo.exe", launched.error);
            return;
        }
        // Keep the PID returned by CreateProcessW. A toolhelp snapshot can find
        // a different csgo.exe (or a short-lived Steam launcher), and watching
        // that PID produces the misleading "exited before the main menu" error.
        // This is also how the gamesense console injector starts the game.
        pid = launched.pid;
        if (pid == 0) {
            Fail("could not start csgo.exe", "CreateProcessW returned process id 0");
            return;
        }
        Log("Launched csgo.exe with pid {}", pid);
    } else {
        SetStatus(Stage::StartGame, 0.70f, "Using the running game");
        Log("Using running csgo.exe with pid {}", pid);
    }

    // gamesense has to be injected into a game that already sits in its main
    // menu; neverlose does not care, so only the target that needs it waits.
    // The skeet method is strict like skeet-loader.exe: a build the deep checks
    // do not know cancels the injection instead of falling back.
    if (job.target->waitForMenu) {
        SetStatus(Stage::WaitMenu, 0.75f, "Waiting for the CS:GO main menu");
        const menu::WaitResult gate = menu::WaitForMainMenu(
            static_cast<std::uint32_t>(pid), menu::kWaitTimeoutMs,
            [](const std::string& reason) { SetStatus(Stage::WaitMenu, 0.75f, reason); },
            /*strict=*/true);
        if (!gate.ready) {
            Fail("main menu not reached", gate.error);
            return;
        }
        SetStatus(Stage::WaitMenu, 0.82f,
                  gate.connected ? "Already in a game, injecting" : "Main menu reached, injecting");
        if (!menu::StillReady(static_cast<std::uint32_t>(pid), gate.accepted)) {
            Fail("the game changed state before the injection",
                 "csgo.exe moved out of the main menu between the countdown and the injection, "
                 "so nothing was injected. Load again once it is back in the menu.");
            return;
        }
    }

    // The gamesense method refuses a second copy: skeet.dll locates itself by
    // name, and a mapped old image would make the fresh build a no-op.
    if (job.target->id == std::string("skeet") &&
        game::ModuleLoaded(static_cast<std::uint32_t>(pid), L"skeet.dll")) {
        Fail("skeet.dll is already loaded",
             "csgo.exe has skeet.dll mapped already. Restart the game before updating/injecting.");
        return;
    }

    SetStatus(Stage::Inject, 0.85f, "Injecting " + entry.Label());

    const std::filesystem::path staged = StageDll(localDll, job.target->dllName, pid);
    const std::filesystem::path injectFrom = staged.empty() ? localDll : staged;
    // Upstream can rewrite the target's ntdll!NtOpenFile; the gamesense method
    // keeps that capability opt-in instead of patching an unrelated module.
    char patch_opt[8]{};
    const bool restoreNtOpenFile =
        GetEnvironmentVariableA("SKEET_ALLOW_NTOPENFILE_PATCH", patch_opt, sizeof(patch_opt)) &&
        strcmp(patch_opt, "1") == 0;
    if (!restoreNtOpenFile)
        Log("Skeet: leaving ntdll!NtOpenFile untouched (set SKEET_ALLOW_NTOPENFILE_PATCH=1 "
            "to allow the clean-copy restore)");
    const inject::Result injected = inject::IntoProcess(pid, injectFrom, restoreNtOpenFile);
    game::CleanupLaunchFiles(install);
    if (!injected.ok) {
        std::error_code cleanupEc;
        if (!staged.empty()) std::filesystem::remove(staged, cleanupEc);
        Fail("injection failed", injected.error);
        return;
    }

    // The diagnostic DLL creates skeet-debug.log beside its own image from its
    // worker thread; a missing file means the build is not actually running.
    if (job.target->id == std::string("skeet")) {
        SetStatus(Stage::Inject, 0.92f, "Confirming the injection");
        Sleep(1500); // the DLL worker creates skeet-debug.log immediately
        std::error_code logEc;
        const std::filesystem::path debugLog = injectFrom.parent_path() / L"skeet-debug.log";
        const std::uintmax_t debugSize = std::filesystem::file_size(debugLog, logEc);
        if (logEc || debugSize == 0) {
            Fail("the injection could not be confirmed",
                 "skeet.dll was mapped, but " + debugLog.string() +
                     " was not created within 1.5 s of the injection, so the diagnostic build is "
                     "not running.");
            return;
        }
        Log("skeet-debug.log is being written beside skeet.dll ({} bytes so far)",
            static_cast<unsigned long long>(debugSize));
    }

    // Delete the mapped copy as soon as the game closes.
    game::RemoveWhenProcessExits(pid, staged);

    Succeed("Loaded " + entry.Label(), {}, injectFrom);
}

} // namespace

const char* StageName(Stage stage) {
    switch (stage) {
        case Stage::Idle: return "idle";
        case Stage::Prepare: return "prepare";
        case Stage::Download: return "download";
        case Stage::Verify: return "verify";
        case Stage::FindGame: return "find game";
        case Stage::StartGame: return "start game";
        case Stage::WaitMenu: return "wait menu";
        case Stage::Inject: return "inject";
        case Stage::Done: return "done";
        case Stage::Failed: return "failed";
    }
    return "unknown";
}

bool Begin(const catalog::VersionEntry& entry, const targets::TargetInfo& target) {
    if (g_running.load(std::memory_order_acquire)) {
        Log("Launch::Begin ignored: a launch is already running");
        return false;
    }
    if (g_worker.joinable()) g_worker.join();

    Job job;
    job.entry = entry;
    job.target = &target;
    job.versionsDir = nl::VersionsDir() / target.id;
    job.url = catalog::RawUrlWide(catalog::For(target.id), entry);

    g_progress = std::make_shared<net::Progress>();
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_snapshot = Snapshot{};
        g_snapshot.stage = Stage::Prepare;
        g_snapshot.status = "Preparing " + entry.Label();
        g_snapshot.running = true;
    }
    g_running.store(true, std::memory_order_release);

    g_worker = std::thread([job]() {
        Run(job);
        g_running.store(false, std::memory_order_release);
    });
    return true;
}

Snapshot Poll() {
    Snapshot snapshot;
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        snapshot = g_snapshot;
    }
    if (snapshot.running && snapshot.stage == Stage::Download) {
        const auto progress = g_progress;
        if (progress) {
            const std::uint64_t received = progress->received.load(std::memory_order_relaxed);
            const std::uint64_t total = progress->total.load(std::memory_order_relaxed);
            if (total > 0) {
                const double ratio = static_cast<double>(received) / static_cast<double>(total);
                snapshot.progress = 0.10f + static_cast<float>(ratio) * 0.45f;
                snapshot.status = "Downloading " + FormatMegabytes(received) + " / " +
                                  FormatMegabytes(total);
            } else if (received > 0) {
                snapshot.status = "Downloading " + FormatMegabytes(received);
            }

        }
    }
    return snapshot;
}

void FailFast(std::string status, std::string detail) {
    Fail(std::move(status), std::move(detail));
}

void Reset() {
    if (g_running.load(std::memory_order_acquire)) return;
    if (g_worker.joinable()) g_worker.join();
    std::lock_guard<std::mutex> lock(g_mutex);
    g_snapshot = Snapshot{};
    g_progress.reset();
}

void Shutdown() {
    if (g_worker.joinable()) g_worker.join();
}

} // namespace nl::launch
