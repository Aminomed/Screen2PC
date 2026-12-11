#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace s2p {

constexpr uint32_t kClipKindText  = 1; // UTF-16LE null-terminated text
constexpr uint32_t kClipKindImage = 2; // CF_DIB packed bitmap
constexpr uint32_t kClipKindFiles = 3; // CF_HDROP file/folder list
constexpr size_t   kMaxClipboardBytes = 16 * 1024 * 1024; // 16 MB cap
constexpr size_t   kMaxClipboardTextBytes = 2 * 1024 * 1024; // 2 MB UTF-16LE cap
constexpr size_t   kMaxClipboardFilesCount = 50;
constexpr uint64_t kMaxClipboardFilesTotalBytes = 100ULL * 1024ULL * 1024ULL; // 100 MB cap

class ClipboardSync {
public:
    using ChangeCallback = std::function<void(uint32_t kind, uint64_t hash64, const std::vector<uint8_t>& data)>;
    using FileCopyCallback = std::function<void(const std::vector<std::wstring>& paths)>;

    ClipboardSync() = default;
    ~ClipboardSync();

    ClipboardSync(const ClipboardSync&) = delete;
    ClipboardSync& operator=(const ClipboardSync&) = delete;

    bool Start(ChangeCallback onLocalChange);
    void Stop();

    void SetEnabled(bool enabled) { m_enabled = enabled; }
    bool IsEnabled() const { return m_enabled.load(); }
    void SetFileCopyCallback(FileCopyCallback cb);

    // Writes data from remote peer into local Windows clipboard without echoing back.
    bool ApplyRemote(uint32_t kind, uint64_t hash64, const uint8_t* data, size_t size);
    bool ApplyRemoteFiles(const std::vector<std::wstring>& paths);

    // Pure helpers (unit-testable without interactive desktop)
    static uint64_t ComputeHash64(const void* data, size_t size);
    static uint64_t ComputeFileListHash(const std::vector<std::wstring>& paths);
    static bool ShouldEmit(uint64_t newHash, uint64_t lastRemoteHash);
    static bool NormalizeTextPayload(const uint8_t* data, size_t size, std::vector<uint8_t>& out);
    static std::vector<uint8_t> BuildDropFilesBuffer(const std::vector<std::wstring>& paths);
    static bool ParseDropFilesBuffer(const uint8_t* data, size_t size, std::vector<std::wstring>& outPaths);

private:
    void ThreadMain();
    void OnClipboardUpdate();
    static LRESULT CALLBACK HiddenWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

    ChangeCallback m_callback;
    FileCopyCallback m_fileCallback;
    std::mutex m_cbMutex;
    std::atomic<bool> m_enabled{ true };
    std::atomic<bool> m_running{ false };

    std::mutex m_lifecycleMutex;
    std::mutex m_hashMutex;
    uint64_t m_lastHash = 0;

    std::thread m_thread;
    std::atomic<DWORD> m_threadId{ 0 };
    std::atomic<HWND> m_hwnd{ nullptr };
    HANDLE m_readyEvent = nullptr;
};

} // namespace s2p
