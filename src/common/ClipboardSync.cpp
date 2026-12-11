#include "ClipboardSync.h"
#include "Logger.h"
#include <cstring>
#include <cwctype>
#include <shlobj.h>

namespace s2p {

namespace {

const wchar_t* kClipWndClass = L"Screen2PCClipListenerWnd";
constexpr UINT WM_S2P_APPLY_CLIP = WM_APP + 50;

struct ApplyRequest {
    uint32_t kind = 0;
    uint64_t hash64 = 0;
    std::vector<uint8_t> data;
};

bool MeasurePathBytesRecursive(const std::wstring& path, uint64_t& totalBytes, size_t& itemCount, uint64_t limitBytes, int depth = 0) {
    if (depth > 32) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fad)) {
        return false;
    }
    if ((fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        uint64_t sz = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        if (sz > limitBytes || totalBytes > limitBytes - sz) {
            return false;
        }
        totalBytes += sz;
        ++itemCount;
        return itemCount <= 2000;
    }

    ++itemCount;
    if (itemCount > 2000) return false;
    std::wstring pattern = path;
    if (!pattern.empty() && pattern.back() != L'\\' && pattern.back() != L'/') {
        pattern += L'\\';
    }
    pattern += L'*';

    WIN32_FIND_DATAW wfd{};
    HANDLE hFind = FindFirstFileW(pattern.c_str(), &wfd);
    if (hFind == INVALID_HANDLE_VALUE) {
        return true; // Empty directory
    }
    bool ok = true;
    do {
        if (wcscmp(wfd.cFileName, L".") == 0 || wcscmp(wfd.cFileName, L"..") == 0) continue;
        std::wstring child = path;
        if (!child.empty() && child.back() != L'\\' && child.back() != L'/') child += L'\\';
        child += wfd.cFileName;
        if (!MeasurePathBytesRecursive(child, totalBytes, itemCount, limitBytes, depth + 1)) {
            ok = false;
            break;
        }
    } while (FindNextFileW(hFind, &wfd));
    FindClose(hFind);
    return ok;
}

} // namespace

ClipboardSync::~ClipboardSync() {
    Stop();
}

uint64_t ClipboardSync::ComputeHash64(const void* data, size_t size) {
    // 64-bit FNV-1a
    uint64_t h = 14695981039346656037ULL;
    const auto* bytes = static_cast<const uint8_t*>(data);
    for (size_t i = 0; i < size; ++i) {
        h ^= bytes[i];
        h *= 1099511628211ULL;
    }
    return h;
}

uint64_t ClipboardSync::ComputeFileListHash(const std::vector<std::wstring>& paths) {
    if (paths.empty()) return 0;
    uint64_t h = 14695981039346656037ULL;
    auto mixByte = [&](uint8_t b) {
        h ^= b;
        h *= 1099511628211ULL;
    };
    const char tag[] = "S2PFILES";
    for (char c : tag) mixByte(static_cast<uint8_t>(c));

    size_t nonEmpty = 0;
    for (const auto& p : paths) {
        if (p.empty()) continue;
        ++nonEmpty;
        for (wchar_t wc : p) {
            wchar_t norm = (wc == L'/') ? L'\\' : static_cast<wchar_t>(std::towlower(wc));
            mixByte(static_cast<uint8_t>(norm & 0xFF));
            mixByte(static_cast<uint8_t>((norm >> 8) & 0xFF));
        }
        mixByte(0);
    }
    if (nonEmpty == 0) return 0;
    return h == 0 ? 1ULL : h;
}

bool ClipboardSync::ShouldEmit(uint64_t newHash, uint64_t lastRemoteHash) {
    return newHash != 0 && newHash != lastRemoteHash;
}

bool ClipboardSync::NormalizeTextPayload(const uint8_t* data, size_t size, std::vector<uint8_t>& out) {
    out.clear();
    if (!data || size == 0 || size > kMaxClipboardTextBytes) {
        return false;
    }
    out.assign(data, data + size);
    if (out.size() & 1u) {
        out.push_back(0);
    }
    if (out.size() < 2 || out[out.size() - 2] != 0 || out[out.size() - 1] != 0) {
        out.push_back(0);
        out.push_back(0);
    }
    return true;
}

std::vector<uint8_t> ClipboardSync::BuildDropFilesBuffer(const std::vector<std::wstring>& paths) {
    std::vector<std::wstring> valid;
    valid.reserve(paths.size());
    size_t charCount = 1; // trailing double-null
    for (const auto& p : paths) {
        if (p.empty()) continue;
        valid.push_back(p);
        charCount += p.size() + 1;
    }
    if (valid.empty()) return {};

    const size_t totalBytes = sizeof(DROPFILES) + charCount * sizeof(wchar_t);
    std::vector<uint8_t> out(totalBytes, 0);
    DROPFILES df{};
    df.pFiles = sizeof(DROPFILES);
    df.fWide = TRUE;
    std::memcpy(out.data(), &df, sizeof(df));

    size_t offset = sizeof(DROPFILES);
    for (const auto& p : valid) {
        const size_t bytes = (p.size() + 1) * sizeof(wchar_t);
        std::memcpy(out.data() + offset, p.c_str(), bytes);
        offset += bytes;
    }
    return out;
}

bool ClipboardSync::ParseDropFilesBuffer(const uint8_t* data, size_t size, std::vector<std::wstring>& outPaths) {
    outPaths.clear();
    if (!data || size < sizeof(DROPFILES)) return false;

    DROPFILES df{};
    std::memcpy(&df, data, sizeof(df));
    if (df.pFiles < sizeof(DROPFILES) || df.pFiles >= size) return false;

    const size_t remBytes = size - df.pFiles;
    const uint8_t* ptr = data + df.pFiles;

    if (df.fWide) {
        const size_t maxChars = remBytes / sizeof(wchar_t);
        std::wstring cur;
        for (size_t i = 0; i < maxChars; ++i) {
            wchar_t ch = 0;
            std::memcpy(&ch, ptr + i * sizeof(wchar_t), sizeof(wchar_t));
            if (ch == L'\0') {
                if (cur.empty()) break;
                outPaths.push_back(std::move(cur));
                cur.clear();
                if (outPaths.size() >= 4096) break;
            } else {
                cur.push_back(ch);
            }
        }
        if (!cur.empty() && outPaths.size() < 4096) {
            outPaths.push_back(std::move(cur));
        }
    } else {
        std::string cur;
        for (size_t i = 0; i < remBytes; ++i) {
            char ch = static_cast<char>(ptr[i]);
            if (ch == '\0') {
                if (cur.empty()) break;
                int wlen = MultiByteToWideChar(CP_ACP, 0, cur.c_str(), -1, nullptr, 0);
                if (wlen > 1) {
                    std::wstring w(static_cast<size_t>(wlen - 1), L'\0');
                    MultiByteToWideChar(CP_ACP, 0, cur.c_str(), -1, w.data(), wlen);
                    outPaths.push_back(std::move(w));
                }
                cur.clear();
                if (outPaths.size() >= 4096) break;
            } else {
                cur.push_back(ch);
            }
        }
    }
    return !outPaths.empty();
}

void ClipboardSync::SetFileCopyCallback(FileCopyCallback cb) {
    std::lock_guard<std::mutex> lock(m_cbMutex);
    m_fileCallback = std::move(cb);
}

bool ClipboardSync::Start(ChangeCallback onLocalChange) {
    Stop();
    std::lock_guard<std::mutex> lock(m_lifecycleMutex);
    {
        std::lock_guard<std::mutex> cbLock(m_cbMutex);
        m_callback = std::move(onLocalChange);
    }
    m_running = true;
    m_readyEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread(&ClipboardSync::ThreadMain, this);

    if (m_readyEvent) {
        WaitForSingleObject(m_readyEvent, 2000);
        CloseHandle(m_readyEvent);
        m_readyEvent = nullptr;
    }
    return m_hwnd.load() != nullptr;
}

void ClipboardSync::Stop() {
    m_running = false;
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(m_lifecycleMutex);
        HWND hwnd = m_hwnd.load();
        DWORD tid = m_threadId.load();
        if (hwnd) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
        } else if (tid != 0) {
            PostThreadMessageW(tid, WM_QUIT, 0, 0);
        }
        if (m_thread.joinable()) {
            toJoin = std::move(m_thread);
        }
    }
    if (toJoin.joinable()) {
        if (toJoin.get_id() == std::this_thread::get_id()) {
            toJoin.detach();
        } else {
            toJoin.join();
        }
    }
    m_hwnd = nullptr;
    m_threadId = 0;
}

void ClipboardSync::ThreadMain() {
    m_threadId = GetCurrentThreadId();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = HiddenWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClipWndClass;
    RegisterClassExW(&wc);

    HWND hwnd = CreateWindowExW(
        0, kClipWndClass, L"Screen2PC_Clip", 0,
        0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), this);
    m_hwnd = hwnd;

    if (hwnd) {
        AddClipboardFormatListener(hwnd);
    }
    if (m_readyEvent) {
        SetEvent(m_readyEvent);
    }

    MSG msg{};
    while (m_running && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (hwnd) {
        RemoveClipboardFormatListener(hwnd);
        DestroyWindow(hwnd);
        m_hwnd = nullptr;
    }
}

LRESULT CALLBACK ClipboardSync::HiddenWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    ClipboardSync* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        self = reinterpret_cast<ClipboardSync*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    } else {
        self = reinterpret_cast<ClipboardSync*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    }

    if (self) {
        if (msg == WM_CLIPBOARDUPDATE) {
            self->OnClipboardUpdate();
            return 0;
        }
        if (msg == WM_S2P_APPLY_CLIP) {
            auto* req = reinterpret_cast<ApplyRequest*>(lp);
            if (req) {
                {
                    std::lock_guard<std::mutex> lock(self->m_hashMutex);
                    self->m_lastHash = req->hash64;
                }
                bool opened = false;
                for (int attempt = 0; attempt < 3; ++attempt) {
                    if (OpenClipboard(hwnd)) {
                        opened = true;
                        break;
                    }
                    Sleep(15);
                }
                if (opened) {
                    EmptyClipboard();
                    UINT fmt = CF_UNICODETEXT;
                    if (req->kind == kClipKindImage) {
                        fmt = CF_DIB;
                    } else if (req->kind == kClipKindFiles) {
                        fmt = CF_HDROP;
                    }
                    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, req->data.size());
                    if (hMem) {
                        void* dst = GlobalLock(hMem);
                        if (dst) {
                            std::memcpy(dst, req->data.data(), req->data.size());
                            GlobalUnlock(hMem);
                            if (!SetClipboardData(fmt, hMem)) {
                                GlobalFree(hMem);
                            }
                        } else {
                            GlobalFree(hMem);
                        }
                    }
                    CloseClipboard();
                }
                delete req;
            }
            return 0;
        }
        if (msg == WM_CLOSE) {
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ClipboardSync::OnClipboardUpdate() {
    ChangeCallback cb;
    FileCopyCallback fcb;
    {
        std::lock_guard<std::mutex> lock(m_cbMutex);
        cb = m_callback;
        fcb = m_fileCallback;
    }
    if (!m_enabled.load() || (!cb && !fcb)) return;

    uint32_t kind = 0;
    std::vector<uint8_t> bytes;
    std::vector<std::wstring> dropPaths;

    HWND hwnd = m_hwnd.load();
    bool opened = false;
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (hwnd && OpenClipboard(hwnd)) {
            opened = true;
            break;
        }
        Sleep(15);
    }
    if (!opened) {
        return;
    }

    if (fcb && IsClipboardFormatAvailable(CF_HDROP)) {
        HANDLE hData = GetClipboardData(CF_HDROP);
        if (hData) {
            const void* ptr = GlobalLock(hData);
            size_t sz = GlobalSize(hData);
            if (ptr && sz >= sizeof(DROPFILES) && sz <= kMaxClipboardBytes) {
                if (ParseDropFilesBuffer(static_cast<const uint8_t*>(ptr), sz, dropPaths)) {
                    kind = kClipKindFiles;
                }
            }
            if (ptr) GlobalUnlock(hData);
        }
    } else if (cb && IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);
        if (hData) {
            const void* ptr = GlobalLock(hData);
            size_t sz = GlobalSize(hData);
            if (ptr && sz >= sizeof(wchar_t) && sz <= kMaxClipboardTextBytes) {
                const wchar_t* wptr = static_cast<const wchar_t*>(ptr);
                size_t maxChars = sz / sizeof(wchar_t);
                size_t len = wcsnlen(wptr, maxChars);
                size_t copyBytes = (len + 1) * sizeof(wchar_t);
                bytes.resize(copyBytes);
                std::memcpy(bytes.data(), ptr, len * sizeof(wchar_t));
                bytes[copyBytes - 2] = 0;
                bytes[copyBytes - 1] = 0;
                kind = kClipKindText;
            }
            if (ptr) GlobalUnlock(hData);
        }
    } else if (cb && IsClipboardFormatAvailable(CF_DIB)) {
        HANDLE hData = GetClipboardData(CF_DIB);
        if (hData) {
            const void* ptr = GlobalLock(hData);
            size_t sz = GlobalSize(hData);
            if (ptr && sz >= sizeof(BITMAPINFOHEADER) && sz <= kMaxClipboardBytes) {
                bytes.resize(sz);
                std::memcpy(bytes.data(), ptr, sz);
                kind = kClipKindImage;
            }
            if (ptr) GlobalUnlock(hData);
        }
    }

    CloseClipboard();

    if (kind == kClipKindFiles) {
        if (!fcb || dropPaths.empty() || dropPaths.size() > kMaxClipboardFilesCount) {
            return;
        }
        uint64_t hash = ComputeFileListHash(dropPaths);
        {
            std::lock_guard<std::mutex> lock(m_hashMutex);
            if (!ShouldEmit(hash, m_lastHash)) {
                return;
            }
        }
        uint64_t totalBytes = 0;
        size_t itemCount = 0;
        for (const auto& p : dropPaths) {
            if (!MeasurePathBytesRecursive(p, totalBytes, itemCount, kMaxClipboardFilesTotalBytes)) {
                Logger::Instance().Info("CLIP", L"CF_HDROP skipped (exceeds 100 MB / 50 items or inaccessible)");
                return;
            }
        }
        {
            std::lock_guard<std::mutex> lock(m_hashMutex);
            if (!ShouldEmit(hash, m_lastHash)) {
                return;
            }
            m_lastHash = hash;
        }
        fcb(dropPaths);
        return;
    }

    if (kind == 0 || bytes.empty() || !cb) return;

    uint64_t hash = ComputeHash64(bytes.data(), bytes.size());
    {
        std::lock_guard<std::mutex> lock(m_hashMutex);
        if (!ShouldEmit(hash, m_lastHash)) {
            return;
        }
        m_lastHash = hash;
    }

    cb(kind, hash, bytes);
}

bool ClipboardSync::ApplyRemote(uint32_t kind, uint64_t hash64, const uint8_t* data, size_t size) {
    HWND hwnd = m_hwnd.load();
    if (!m_enabled.load() || !hwnd || !data || size == 0 || size > kMaxClipboardBytes) {
        return false;
    }

    std::vector<uint8_t> normalized;
    if (kind == kClipKindText) {
        if (!NormalizeTextPayload(data, size, normalized)) {
            return false;
        }
    } else if (kind == kClipKindImage) {
        if (size < sizeof(BITMAPINFOHEADER)) {
            return false;
        }
        normalized.assign(data, data + size);
    } else {
        return false;
    }

    auto* req = new ApplyRequest();
    req->kind = kind;
    req->data = std::move(normalized);
    if (kind == kClipKindText) {
        req->hash64 = ComputeHash64(req->data.data(), req->data.size());
    } else {
        req->hash64 = hash64 ? hash64 : ComputeHash64(req->data.data(), req->data.size());
    }

    if (!PostMessageW(hwnd, WM_S2P_APPLY_CLIP, 0, reinterpret_cast<LPARAM>(req))) {
        delete req;
        return false;
    }
    return true;
}

bool ClipboardSync::ApplyRemoteFiles(const std::vector<std::wstring>& paths) {
    HWND hwnd = m_hwnd.load();
    if (!m_enabled.load() || !hwnd || paths.empty() || paths.size() > kMaxClipboardFilesCount) {
        return false;
    }
    std::vector<uint8_t> buf = BuildDropFilesBuffer(paths);
    if (buf.empty() || buf.size() > kMaxClipboardBytes) {
        return false;
    }
    uint64_t hash = ComputeFileListHash(paths);
    if (hash == 0) {
        return false;
    }

    auto* req = new ApplyRequest();
    req->kind = kClipKindFiles;
    req->hash64 = hash;
    req->data = std::move(buf);
    if (!PostMessageW(hwnd, WM_S2P_APPLY_CLIP, 0, reinterpret_cast<LPARAM>(req))) {
        delete req;
        return false;
    }
    return true;
}

} // namespace s2p
