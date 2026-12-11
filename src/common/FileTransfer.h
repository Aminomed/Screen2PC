#pragma once
#include "NetSocket.h"
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace s2p {

class SessionCrypto;

constexpr uint32_t kFileChunkSize = 64 * 1024; // 64 KB per TCP frame
constexpr uint64_t kMaxFileTransferBytes = 4ULL * 1024ULL * 1024ULL * 1024ULL; // 4 GB

struct FileTransferStats {
    uint32_t filesSent = 0;
    uint32_t filesReceived = 0;
    uint64_t bytesSent = 0;
    uint64_t bytesReceived = 0;
    bool active = false;
    bool transferring = false;
    bool isSending = false;
    uint64_t currentFileBytes = 0;
    uint64_t currentFileTotal = 0;
    uint32_t queuedFiles = 0;
    uint32_t batchTotalFiles = 0;
    uint32_t batchCompletedFiles = 0;
    uint64_t batchTotalBytes = 0;
    uint64_t batchCompletedBytes = 0;
    bool batchCompleted = false;
    uint32_t batchId = 0;
    double currentSpeedMBps = 0.0;
    uint64_t qosLimitBytesPerSec = 0;
    std::wstring currentFileName;
    std::wstring lastEvent;
    std::wstring downloadDir;
};

struct SendQueueItem {
    std::wstring fullPath;
    std::wstring relSubdir;
    uint64_t fileSize = 0;
    bool isClipboardFile = false;
    bool isClipboardBatchEnd = false;
};

struct FileTransferHistoryItem {
    bool isSend = false;
    std::wstring name;
    std::wstring fullPath;
    uint64_t bytes = 0;
    std::wstring timestamp;
};

class FileTransfer {
public:
    using ClipboardFilesCallback = std::function<void(const std::vector<std::wstring>& localPaths)>;

    FileTransfer() = default;
    ~FileTransfer();

    FileTransfer(const FileTransfer&) = delete;
    FileTransfer& operator=(const FileTransfer&) = delete;

    // Starts bidirectional send/recv workers over an already-connected TCP socket.
    // Optionally override download directory (defaults to %USERPROFILE%\Downloads\Screen2PC)
    // and attach SessionCrypto on CryptoChannel::FileTcp.
    void Start(TcpSocket sock,
               const std::wstring& customDownloadDir = L"",
               std::shared_ptr<SessionCrypto> crypto = nullptr,
               bool isSender = true);
    void Stop();

    bool IsConnected() const { return m_connected.load(); }

    // Non-blocking: queues local files and/or directories recursively.
    size_t QueueFiles(const std::vector<std::wstring>& paths);
    size_t QueuePaths(const std::vector<std::wstring>& paths);
    size_t QueueClipboardPaths(const std::vector<std::wstring>& paths);
    void SetClipboardFilesReceivedCallback(ClipboardFilesCallback cb);
    void CancelCurrent();

    // Adaptive Wi-Fi bufferbloat QoS cap (0 = unlimited).
    void SetMaxSendBytesPerSec(uint64_t bytesPerSec);
    uint64_t MaxSendBytesPerSec() const { return m_maxSendBytesPerSec.load(std::memory_order_relaxed); }

    FileTransferStats GetStats() const;
    std::vector<FileTransferHistoryItem> GetHistory() const;
    void ClearHistory();

    // Pure helpers (unit-testable)
    static std::wstring DefaultDownloadDir();
    static std::wstring SanitizeFilename(const std::wstring& rawName);
    static std::wstring SanitizeRelativePath(const std::wstring& rawRelPath);
    static std::wstring ResolveUniqueDestPath(const std::wstring& dir, const std::wstring& safeFilename);
    static uint32_t ComputeCrc32(const void* data, size_t size, uint32_t seed = 0);
    static uint32_t ComputeTransferPaceDelayMs(uint64_t bytesSentInWindow,
                                               uint64_t limitBytesPerSec,
                                               double elapsedSec);

private:
    void SendWorker();
    void RecvWorker();
    bool SendSingleFile(const SendQueueItem& item);

    std::atomic<bool> m_stop{ false };
    std::atomic<bool> m_connected{ false };
    std::atomic<bool> m_cancelCurrentSend{ false };
    std::atomic<bool> m_cancelCurrentRecv{ false };
    std::atomic<uint32_t> m_nextId{ 1 };
    std::atomic<uint32_t> m_activeSendId{ 0 };
    std::atomic<uint32_t> m_activeRecvId{ 0 };
    std::atomic<uint64_t> m_maxSendBytesPerSec{ 0 };

    TcpSocket m_sock;
    std::mutex m_sendSockMutex;
    std::wstring m_downloadDir;

    ClipboardFilesCallback m_clipFilesCb;
    std::mutex m_clipCbMutex;

    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<SendQueueItem> m_sendQueue;

    mutable std::mutex m_statsMutex;
    FileTransferStats m_stats;
    std::deque<FileTransferHistoryItem> m_history;

    std::mutex m_lifecycleMutex;
    std::thread m_sendThread;
    std::thread m_recvThread;
};

} // namespace s2p
