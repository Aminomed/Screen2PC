#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "Logger.h"
#include "Version.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iomanip>
#include <sstream>
#include <thread>

namespace s2p {

namespace {

std::atomic<bool> g_watchdogStop{ false };
std::atomic<bool> g_watchdogRunning{ false };
std::atomic<ULONGLONG> g_lastUiHeartbeatMs{ 0 };
std::atomic<uint32_t> g_watchdogThresholdMs{ 2000 };
std::thread g_watchdogThread;

std::wstring FormatTimestampWithTid(LogLevel level, const char* code, uint32_t tid) {
    SYSTEMTIME st{};
    GetLocalTime(&st);

    const wchar_t* lvlStr = L"INF";
    if (level == LogLevel::Trace) lvlStr = L"TRC";
    else if (level == LogLevel::Warn) lvlStr = L"WRN";
    else if (level == LogLevel::Error) lvlStr = L"ERR";

    wchar_t prefix[128]{};
    swprintf_s(prefix,
               L"%04u-%02u-%02u %02u:%02u:%02u.%03u [T:%04X] [%ls] ",
               st.wYear, st.wMonth, st.wDay,
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               tid, lvlStr);
    std::wstring out = prefix;
    out += L"[";
    out += Utf8ToWide(code ? code : "S2P");
    out += L"] ";
    return out;
}

std::wstring ResolveWritableLogDir() {
    wchar_t appData[MAX_PATH]{};
    DWORD len = GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::wstring baseDir = std::wstring(appData) + L"\\Screen2PC";
        CreateDirectoryW(baseDir.c_str(), nullptr);
        std::wstring logDir = baseDir + L"\\logs";
        if (CreateDirectoryW(logDir.c_str(), nullptr) || GetLastError() == ERROR_ALREADY_EXISTS) {
            return logDir;
        }
        return baseDir;
    }

    wchar_t tempDir[MAX_PATH]{};
    DWORD tlen = GetTempPathW(MAX_PATH, tempDir);
    if (tlen > 0 && tlen < MAX_PATH) {
        std::wstring out(tempDir);
        while (!out.empty() && (out.back() == L'\\' || out.back() == L'/')) {
            out.pop_back();
        }
        return out;
    }
    return L".";
}

LONG WINAPI Screen2PCUnhandledExceptionFilter(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const DWORD code = ep->ExceptionRecord->ExceptionCode;
    const void* addr = ep->ExceptionRecord->ExceptionAddress;

    HMODULE mod = nullptr;
    wchar_t modName[MAX_PATH] = L"<unknown>";
    uintptr_t offset = 0;
    if (addr && GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(addr), &mod) && mod) {
        GetModuleFileNameW(mod, modName, MAX_PATH);
        offset = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
    }

    wchar_t msg[768]{};
    swprintf_s(msg,
               L"UNHANDLED EXCEPTION code=0x%08X addr=0x%p module=%ls +0x%llX tid=0x%04X",
               code, addr, modName, static_cast<unsigned long long>(offset), GetCurrentThreadId());

    Logger::Instance().Error("CRASH", msg);
    Logger::Instance().DumpBreadcrumbs("CRASH");
    Logger::Instance().Flush();
    return EXCEPTION_CONTINUE_SEARCH;
}

} // namespace

Logger& Logger::Instance() {
    static Logger inst;
    return inst;
}

Logger::~Logger() {
    StopUiWatchdog();
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fileHandle && m_fileHandle != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(static_cast<HANDLE>(m_fileHandle));
        CloseHandle(static_cast<HANDLE>(m_fileHandle));
        m_fileHandle = nullptr;
    }
}

void Logger::Init(const std::wstring& logFileName) {
    std::lock_guard<std::mutex> lock(m_mutex);

    if (m_fileHandle && m_fileHandle != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(static_cast<HANDLE>(m_fileHandle));
        CloseHandle(static_cast<HANDLE>(m_fileHandle));
        m_fileHandle = nullptr;
    }

    m_logDir = ResolveWritableLogDir();
    m_logPath = m_logDir.empty() ? logFileName : (m_logDir + L"\\" + logFileName);

    // Rotate if existing log exceeds 4 MB so file stays quick to inspect and bounded on disk
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(m_logPath.c_str(), GetFileExInfoStandard, &fad)) {
        ULONGLONG sizeBytes = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (sizeBytes > 4ULL * 1024ULL * 1024ULL) {
            std::wstring prevPath = m_logPath + L".prev.log";
            MoveFileExW(m_logPath.c_str(), prevPath.c_str(), MOVEFILE_REPLACE_EXISTING);
        }
    }

    HANDLE hFile = CreateFileW(m_logPath.c_str(),
                               FILE_APPEND_DATA,
                               FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr,
                               OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL,
                               nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        // Fallback to %TEMP% if APPDATA failed for any reason
        wchar_t tempDir[MAX_PATH]{};
        DWORD len = GetTempPathW(MAX_PATH, tempDir);
        if (len > 0 && len < MAX_PATH) {
            m_logDir = tempDir;
            while (!m_logDir.empty() && (m_logDir.back() == L'\\' || m_logDir.back() == L'/')) {
                m_logDir.pop_back();
            }
            m_logPath = m_logDir + L"\\" + logFileName;
            hFile = CreateFileW(m_logPath.c_str(),
                                FILE_APPEND_DATA,
                                FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr,
                                OPEN_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL,
                                nullptr);
        }
    }

    m_fileHandle = (hFile != INVALID_HANDLE_VALUE) ? static_cast<void*>(hFile) : nullptr;
    m_initialized = true;

    std::wstring banner = L"========== SESSION START v" + std::wstring(SCREEN2PC_VERSION_WSTR) +
                          L" | PID=" + std::to_wstring(GetCurrentProcessId()) +
                          L" | Log=" + m_logPath + L" ==========";
    WriteLineToOutputsLocked(FormatTimestampWithTid(LogLevel::Info, "SESSION", GetCurrentThreadId()) + banner, true);
}

void Logger::WriteLineToOutputsLocked(const std::wstring& line, bool flushNow) {
    OutputDebugStringW((line + L"\n").c_str());

    if (m_fileHandle && m_fileHandle != INVALID_HANDLE_VALUE) {
        std::string utf8 = WideToUtf8(line + L"\r\n");
        if (!utf8.empty()) {
            DWORD written = 0;
            WriteFile(static_cast<HANDLE>(m_fileHandle),
                      utf8.data(),
                      static_cast<DWORD>(utf8.size()),
                      &written,
                      nullptr);
            if (flushNow) {
                FlushFileBuffers(static_cast<HANDLE>(m_fileHandle));
            }
        }
    }
}

void Logger::Log(LogLevel level, const char* code, const std::wstring& msg) {
    const uint32_t tid = GetCurrentThreadId();
    std::wstring line = FormatTimestampWithTid(level, code, tid) + msg;

    std::lock_guard<std::mutex> lock(m_mutex);
    if (level != LogLevel::Trace) {
        m_ring.push_back(line);
        if (m_ring.size() > 300) {
            m_ring.erase(m_ring.begin());
        }
    }
    const bool flushNow = (level == LogLevel::Warn || level == LogLevel::Error);
    WriteLineToOutputsLocked(line, flushNow);
}

void Logger::Trace(const char* code, const std::wstring& msg) {
    Log(LogLevel::Trace, code, msg);
}

void Logger::Info(const char* code, const std::wstring& msg) {
    Log(LogLevel::Info, code, msg);
}

void Logger::Warn(const char* code, const std::wstring& msg) {
    Log(LogLevel::Warn, code, msg);
}

void Logger::Error(const char* code, const std::wstring& msg) {
    Log(LogLevel::Error, code, msg);
}

void Logger::Flush() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_fileHandle && m_fileHandle != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(static_cast<HANDLE>(m_fileHandle));
    }
}

std::wstring Logger::GetLogPath() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_logPath;
}

std::wstring Logger::GetLogDirectory() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_logDir;
}

std::vector<std::wstring> Logger::GetRecentLines(size_t maxLines) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_ring.size() <= maxLines) return m_ring;
    return std::vector<std::wstring>(m_ring.end() - maxLines, m_ring.end());
}

void Logger::SetThreadBreadcrumb(const char* slot, const std::wstring& step) {
    if (!slot) return;
    const uint32_t tid = GetCurrentThreadId();
    const uint64_t nowMs = GetTickCount64();

    std::lock_guard<std::mutex> lock(m_breadcrumbMutex);
    for (auto& b : m_breadcrumbs) {
        if (b.slot == slot) {
            b.step = step;
            b.tid = tid;
            b.timestampMs = nowMs;
            return;
        }
    }
    if (m_breadcrumbs.size() < 32) {
        m_breadcrumbs.push_back(Breadcrumb{ slot, step, tid, nowMs });
    }
}

void Logger::ClearThreadBreadcrumb(const char* slot) {
    if (!slot) return;
    std::lock_guard<std::mutex> lock(m_breadcrumbMutex);
    for (size_t i = 0; i < m_breadcrumbs.size(); ++i) {
        if (m_breadcrumbs[i].slot == slot) {
            m_breadcrumbs.erase(m_breadcrumbs.begin() + static_cast<ptrdiff_t>(i));
            return;
        }
    }
}

void Logger::DumpBreadcrumbs(const char* reason, uint64_t stallMs) {
    std::vector<Breadcrumb> snapshot;
    {
        std::unique_lock<std::mutex> bLock(m_breadcrumbMutex, std::try_to_lock);
        if (!bLock.owns_lock()) {
            return;
        }
        snapshot = m_breadcrumbs;
    }

    const uint64_t nowMs = GetTickCount64();
    std::wostringstream hdr;
    hdr << L"Thread-State-Dump [" << Utf8ToWide(reason ? reason : "DUMP") << L"]";
    if (stallMs > 0) {
        hdr << L" UI-Stall=" << stallMs << L" ms";
    }
    hdr << L" (ActiveSlots=" << snapshot.size() << L")";

    std::unique_lock<std::mutex> lock(m_mutex, std::try_to_lock);
    if (!lock.owns_lock()) {
        OutputDebugStringW((hdr.str() + L"\n").c_str());
        return;
    }

    WriteLineToOutputsLocked(FormatTimestampWithTid(LogLevel::Error, "DIAG", GetCurrentThreadId()) + hdr.str(), false);
    for (const auto& b : snapshot) {
        const uint64_t ageMs = (nowMs >= b.timestampMs) ? (nowMs - b.timestampMs) : 0;
        std::wostringstream item;
        item << L"  -> Slot=" << Utf8ToWide(b.slot)
             << L" (T:" << std::hex << std::uppercase << std::setw(4) << std::setfill(L'0') << b.tid << std::dec
             << L", age=" << ageMs << L"ms): " << b.step;
        WriteLineToOutputsLocked(FormatTimestampWithTid(LogLevel::Error, "DIAG", GetCurrentThreadId()) + item.str(), false);
    }
    if (m_fileHandle && m_fileHandle != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(static_cast<HANDLE>(m_fileHandle));
    }
}

void Logger::TouchUiHeartbeat() {
    g_lastUiHeartbeatMs.store(GetTickCount64(), std::memory_order_relaxed);
}

void Logger::StartUiWatchdog(uint32_t stallThresholdMs) {
    if (g_watchdogRunning.exchange(true)) {
        return;
    }
    g_watchdogStop.store(false);
    g_watchdogThresholdMs.store(stallThresholdMs > 500 ? stallThresholdMs : 500);
    g_lastUiHeartbeatMs.store(GetTickCount64());

    g_watchdogThread = std::thread([]() {
        bool currentlyStalled = false;
        ULONGLONG lastDumpMs = 0;
        ULONGLONG prevLoopMs = GetTickCount64();
        while (!g_watchdogStop.load()) {
            Sleep(250);
            if (g_watchdogStop.load()) break;

            const ULONGLONG now = GetTickCount64();
            const ULONGLONG loopDelta = (now >= prevLoopMs) ? (now - prevLoopMs) : 0;
            prevLoopMs = now;
            if (loopDelta > 1500) {
                // System resumed from Sleep / Modern Standby; reset heartbeat so we don't log a false UI stall.
                g_lastUiHeartbeatMs.store(now, std::memory_order_relaxed);
                currentlyStalled = false;
                continue;
            }

            const ULONGLONG lastBeat = g_lastUiHeartbeatMs.load(std::memory_order_relaxed);
            if (lastBeat == 0) continue;

            const ULONGLONG diff = (now >= lastBeat) ? (now - lastBeat) : 0;
            const uint32_t threshold = g_watchdogThresholdMs.load();

            if (diff >= threshold) {
                if (!currentlyStalled || (now - lastDumpMs) >= 3000) {
                    currentlyStalled = true;
                    lastDumpMs = now;
                    Logger::Instance().DumpBreadcrumbs("UI-WATCHDOG", diff);
                }
            } else if (currentlyStalled) {
                currentlyStalled = false;
                Logger::Instance().Warn("WATCHDOG", L"UI-Thread reagiert wieder (vorheriger Stall beendet).");
            }
        }
    });
}

void Logger::StopUiWatchdog() {
    if (!g_watchdogRunning.exchange(false)) {
        return;
    }
    g_watchdogStop.store(true);
    if (g_watchdogThread.joinable()) {
        g_watchdogThread.join();
    }
}

void Logger::InstallCrashHandler() {
    SetUnhandledExceptionFilter(Screen2PCUnhandledExceptionFilter);
}

std::wstring FormatHr(long hr) {
    wchar_t buf[64]{};
    swprintf_s(buf, L"0x%08X", static_cast<unsigned int>(hr));
    return buf;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring w(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), needed);
    return w;
}

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string s(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), s.data(), needed, nullptr, nullptr);
    return s;
}

} // namespace s2p
