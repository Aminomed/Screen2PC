#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <string>

namespace s2p {

struct AppVersion {
    int major = 0;
    int minor = 0;
    int patch = 0;
    int build = 0;

    bool operator==(const AppVersion& other) const = default;
};

struct UpdateReleaseInfo {
    bool valid = false;
    bool updateAvailable = false;
    bool prerelease = false;
    uint32_t httpStatus = 0;
    AppVersion version;
    std::wstring tagName;
    std::wstring releaseName;
    std::wstring htmlUrl;
    std::wstring downloadUrl;
    std::wstring releaseNotes;
    uint64_t assetSize = 0;
    std::wstring error;
};

AppVersion CurrentAppVersion();
std::wstring FormatAppVersion(const AppVersion& v);

bool ParseVersionString(const std::string& raw, AppVersion& out);
int CompareVersions(const AppVersion& a, const AppVersion& b);

// Parses GitHub API /releases/latest JSON safely (depth-aware, ignores nested author fields)
bool ParseLatestReleaseJson(const std::string& json,
                            const AppVersion& currentVersion,
                            UpdateReleaseInfo& out);

// Synchronous HTTPS check against GitHub Releases API (call from worker thread)
UpdateReleaseInfo CheckForGitHubUpdate(
    const wchar_t* apiUrl = L"https://api.github.com/repos/Aminomed/Screen2PC/releases/latest");

// Downloads release ZIP to %TEMP%\Screen2PC_Update_<pid>\update.zip, verifies ZIP magic/size,
// writes atomic PowerShell self-updater script, and spawns it waiting for this PID to exit.
// Launches self-updater script and exits caller promptly so binaries can be replaced safely.
bool DownloadAndLaunchSelfUpdate(const UpdateReleaseInfo& info,
                                 bool relaunchMinimizedToTray,
                                 bool checkDriverUpdate,
                                 std::wstring& outError);

inline constexpr uint32_t kAutoUpdateInitialDelayMs = 4000u;
inline constexpr uint64_t kAutoUpdatePeriodicIntervalMs = 6ULL * 60ULL * 60ULL * 1000ULL; // 6 hours

inline uint32_t NextAutoUpdateRetryDelayMs(int failedAttemptCount) {
    static constexpr uint32_t kDelaysMs[] = { 10000u, 25000u, 60000u, 180000u };
    if (failedAttemptCount < 0) return kDelaysMs[0];
    if (failedAttemptCount >= 4) return 0u;
    return kDelaysMs[failedAttemptCount];
}

inline bool ShouldAutoPromptUpdate(const UpdateReleaseInfo& info,
                                   const std::wstring& skippedTag,
                                   const std::wstring& dismissedTag) {
    if (!info.valid || !info.updateAvailable || info.tagName.empty()) return false;
    if (!skippedTag.empty() && info.tagName == skippedTag) return false;
    if (!dismissedTag.empty() && info.tagName == dismissedTag) return false;
    return true;
}

} // namespace s2p
