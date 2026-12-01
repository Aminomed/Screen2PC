#pragma once
#include <string>
#include <vector>
#include <mutex>
#include <cstdint>

namespace s2p {

enum class LogLevel {
    Trace, // Written to file + OutputDebugString only (not shown in in-app UI log box)
    Info,
    Warn,
    Error
};

class Logger {
public:
    static Logger& Instance();

    void Init(const std::wstring& logFileName);
    void Log(LogLevel level, const char* code, const std::wstring& msg);
    void Trace(const char* code, const std::wstring& msg);
    void Info(const char* code, const std::wstring& msg);
    void Warn(const char* code, const std::wstring& msg);
    void Error(const char* code, const std::wstring& msg);
    void Flush();

    std::wstring GetLogPath() const;
    std::wstring GetLogDirectory() const;
    std::vector<std::wstring> GetRecentLines(size_t maxLines = 100) const;

    // Diagnostics: track where key threads are right now so Watchdog/Crash dumps pinpoint hangs
    void SetThreadBreadcrumb(const char* slot, const std::wstring& step);
    void ClearThreadBreadcrumb(const char* slot);
    void DumpBreadcrumbs(const char* reason, uint64_t stallMs = 0);

    // UI hang watchdog + unhandled exception crash handler (for Sender/Receiver apps)
    void TouchUiHeartbeat();
    void StartUiWatchdog(uint32_t stallThresholdMs = 2000);
    void StopUiWatchdog();
    void InstallCrashHandler();

private:
    Logger() = default;
    ~Logger();

    struct Breadcrumb {
        std::string slot;
        std::wstring step;
        uint32_t tid = 0;
        uint64_t timestampMs = 0;
    };

    void WriteLineToOutputsLocked(const std::wstring& line, bool flushNow);

    mutable std::mutex m_mutex;
    std::vector<std::wstring> m_ring;
    std::wstring m_logDir;
    std::wstring m_logPath;
    void* m_fileHandle = nullptr; // Win32 HANDLE (INVALID_HANDLE_VALUE / nullptr)
    bool m_initialized = false;

    mutable std::mutex m_breadcrumbMutex;
    std::vector<Breadcrumb> m_breadcrumbs;
};

std::wstring FormatHr(long hr);
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& w);

} // namespace s2p
