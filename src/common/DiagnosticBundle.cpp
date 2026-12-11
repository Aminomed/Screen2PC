#include "DiagnosticBundle.h"
#include "FileTransfer.h"
#include "Logger.h"
#include "Protocol.h"
#include "Version.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <sstream>

namespace s2p {

namespace {

void AppendLe16(std::vector<uint8_t>& buf, uint16_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void AppendLe32(std::vector<uint8_t>& buf, uint32_t v) {
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void GetDosDateTimeNow(uint16_t& outTime, uint16_t& outDate) {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    uint16_t yr = (st.wYear >= 1980) ? static_cast<uint16_t>(st.wYear - 1980) : 0;
    outTime = static_cast<uint16_t>(((st.wHour & 0x1Fu) << 11) |
                                    ((st.wMinute & 0x3Fu) << 5) |
                                    ((st.wSecond / 2) & 0x1Fu));
    outDate = static_cast<uint16_t>(((yr & 0x7Fu) << 9) |
                                    ((st.wMonth & 0x0Fu) << 5) |
                                    (st.wDay & 0x1Fu));
}

std::wstring TrimWide(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == L' ' || s[a] == L'\t' || s[a] == L'\r' || s[a] == L'\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == L' ' || s[b - 1] == L'\t' || s[b - 1] == L'\r' || s[b - 1] == L'\n')) --b;
    return s.substr(a, b - a);
}

std::wstring ToLowerWide(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& c : out) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return out;
}

bool IsSensitiveIniKey(const std::wstring& keyLower) {
    if (keyLower == L"pin" || keyLower == L"pairingpin" ||
        keyLower == L"password" || keyLower == L"secret" ||
        keyLower == L"token" || keyLower == L"mac" ||
        keyLower == L"peermac" || keyLower == L"deviceid" ||
        keyLower == L"localdeviceid" || keyLower == L"trustedmac") {
        return true;
    }
    if (keyLower.find(L"password") != std::wstring::npos ||
        keyLower.find(L"secret") != std::wstring::npos ||
        keyLower.find(L"token") != std::wstring::npos ||
        keyLower.find(L"pin") != std::wstring::npos) {
        return true;
    }
    if (keyLower.find(L"mac") != std::wstring::npos &&
        keyLower.find(L"machine") == std::wstring::npos) {
        return true;
    }
    return false;
}

std::vector<uint8_t> ReadFileBytesLimited(const std::wstring& path, size_t maxTailBytes) {
    std::vector<uint8_t> out;
    HANDLE hFile = CreateFileW(
        path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) {
        return out;
    }
    LARGE_INTEGER sz{};
    if (GetFileSizeEx(hFile, &sz) && sz.QuadPart > 0) {
        uint64_t total = static_cast<uint64_t>(sz.QuadPart);
        uint64_t toRead = total;
        if (maxTailBytes > 0 && total > maxTailBytes) {
            LARGE_INTEGER off{};
            off.QuadPart = static_cast<LONGLONG>(total - maxTailBytes);
            SetFilePointerEx(hFile, off, nullptr, FILE_BEGIN);
            toRead = maxTailBytes;
        }
        out.resize(static_cast<size_t>(toRead));
        size_t pos = 0;
        while (pos < out.size()) {
            DWORD chunk = static_cast<DWORD>(std::min<size_t>(65536, out.size() - pos));
            DWORD got = 0;
            if (!ReadFile(hFile, out.data() + pos, chunk, &got, nullptr) || got == 0) {
                break;
            }
            pos += got;
        }
        out.resize(pos);
    }
    CloseHandle(hFile);
    return out;
}

std::wstring DecodeTextBytes(const std::vector<uint8_t>& raw) {
    if (raw.empty()) return L"";
    if (raw.size() >= 2 && raw[0] == 0xFF && raw[1] == 0xFE) {
        size_t wchars = (raw.size() - 2) / sizeof(wchar_t);
        std::wstring w(wchars, L'\0');
        std::memcpy(w.data(), raw.data() + 2, wchars * sizeof(wchar_t));
        return w;
    }
    size_t offset = 0;
    if (raw.size() >= 3 && raw[0] == 0xEF && raw[1] == 0xBB && raw[2] == 0xBF) {
        offset = 3;
    }
    std::string utf8(reinterpret_cast<const char*>(raw.data() + offset), raw.size() - offset);
    return Utf8ToWide(utf8);
}

std::wstring ReadWindowsVersionSummary() {
    wchar_t product[128]{};
    DWORD cbProduct = sizeof(product);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                 L"ProductName", RRF_RT_REG_SZ, nullptr, product, &cbProduct);

    wchar_t build[64]{};
    DWORD cbBuild = sizeof(build);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                 L"CurrentBuildNumber", RRF_RT_REG_SZ, nullptr, build, &cbBuild);

    wchar_t displayVer[64]{};
    DWORD cbDisp = sizeof(displayVer);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
                 L"DisplayVersion", RRF_RT_REG_SZ, nullptr, displayVer, &cbDisp);

    SYSTEM_INFO si{};
    GetNativeSystemInfo(&si);
    const wchar_t* arch = (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64) ? L"x64"
                        : (si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64) ? L"ARM64"
                        : L"x86";

    std::wstring res = (product[0] ? std::wstring(product) : std::wstring(L"Windows"));
    if (displayVer[0]) {
        res += L" ";
        res += displayVer;
    }
    if (build[0]) {
        res += L" (Build ";
        res += build;
        res += L")";
    }
    res += L" [";
    res += arch;
    res += L", Cores=";
    res += std::to_wstring(si.dwNumberOfProcessors);
    res += L"]";
    return res;
}

} // namespace

bool BuildZipStoreArchive(const std::vector<ZipEntry>& entries, std::vector<uint8_t>& outZip) {
    outZip.clear();
    if (entries.size() > 65535u) return false;

    struct CentralRec {
        std::string name;
        uint32_t crc32 = 0;
        uint32_t size = 0;
        uint32_t localOffset = 0;
    };
    std::vector<CentralRec> cd;
    cd.reserve(entries.size());

    uint16_t dosTime = 0, dosDate = 0;
    GetDosDateTimeNow(dosTime, dosDate);

    size_t estSize = 64;
    for (const auto& e : entries) {
        if (e.nameUtf8.empty() || e.nameUtf8.size() > 65535u) return false;
        if (e.data.size() > 0xFFFFFFFFULL) return false;
        estSize += 30 + 46 + e.nameUtf8.size() * 2 + e.data.size();
    }
    outZip.reserve(estSize);

    for (const auto& e : entries) {
        if (outZip.size() > 0xFFFFFFFFULL - 64u - e.nameUtf8.size() - e.data.size()) {
            outZip.clear();
            return false;
        }
        const uint32_t localOffset = static_cast<uint32_t>(outZip.size());
        const uint32_t crc = e.data.empty() ? 0u : FileTransfer::ComputeCrc32(e.data.data(), e.data.size());
        const uint32_t sz = static_cast<uint32_t>(e.data.size());
        const uint16_t nameLen = static_cast<uint16_t>(e.nameUtf8.size());

        // Local File Header
        AppendLe32(outZip, 0x04034B50u);
        AppendLe16(outZip, 20u);     // version needed to extract (2.0)
        AppendLe16(outZip, 0x0800u); // UTF-8 filename flag
        AppendLe16(outZip, 0u);      // compression method: STORE
        AppendLe16(outZip, dosTime);
        AppendLe16(outZip, dosDate);
        AppendLe32(outZip, crc);
        AppendLe32(outZip, sz);      // compressed size
        AppendLe32(outZip, sz);      // uncompressed size
        AppendLe16(outZip, nameLen);
        AppendLe16(outZip, 0u);      // extra len
        outZip.insert(outZip.end(), e.nameUtf8.begin(), e.nameUtf8.end());
        if (!e.data.empty()) {
            outZip.insert(outZip.end(), e.data.begin(), e.data.end());
        }

        cd.push_back({ e.nameUtf8, crc, sz, localOffset });
    }

    const uint32_t cdOffset = static_cast<uint32_t>(outZip.size());
    for (const auto& r : cd) {
        const uint16_t nameLen = static_cast<uint16_t>(r.name.size());
        AppendLe32(outZip, 0x02014B50u); // Central Directory File Header
        AppendLe16(outZip, 20u);         // version made by
        AppendLe16(outZip, 20u);         // version needed
        AppendLe16(outZip, 0x0800u);     // UTF-8 filename flag
        AppendLe16(outZip, 0u);          // STORE
        AppendLe16(outZip, dosTime);
        AppendLe16(outZip, dosDate);
        AppendLe32(outZip, r.crc32);
        AppendLe32(outZip, r.size);
        AppendLe32(outZip, r.size);
        AppendLe16(outZip, nameLen);
        AppendLe16(outZip, 0u);          // extra len
        AppendLe16(outZip, 0u);          // comment len
        AppendLe16(outZip, 0u);          // disk number start
        AppendLe16(outZip, 0u);          // internal file attrs
        AppendLe32(outZip, 0u);          // external file attrs
        AppendLe32(outZip, r.localOffset);
        outZip.insert(outZip.end(), r.name.begin(), r.name.end());
    }
    const uint32_t cdSize = static_cast<uint32_t>(outZip.size()) - cdOffset;

    // End of Central Directory
    AppendLe32(outZip, 0x06054B50u);
    AppendLe16(outZip, 0u);
    AppendLe16(outZip, 0u);
    AppendLe16(outZip, static_cast<uint16_t>(cd.size()));
    AppendLe16(outZip, static_cast<uint16_t>(cd.size()));
    AppendLe32(outZip, cdSize);
    AppendLe32(outZip, cdOffset);
    AppendLe16(outZip, 0u);
    return true;
}

std::wstring SanitizeIniForDiagnostics(const std::wstring& rawIni) {
    if (rawIni.empty()) return L"";
    std::wstringstream ss(rawIni);
    std::wstring line;
    std::wstring out;
    bool inTrustedSection = false;
    bool first = true;

    while (std::getline(ss, line)) {
        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        std::wstring trimmed = TrimWide(line);
        std::wstring resultLine = line;

        if (!trimmed.empty() && trimmed.front() == L'[' && trimmed.back() == L']') {
            std::wstring secLower = ToLowerWide(TrimWide(trimmed.substr(1, trimmed.size() - 2)));
            inTrustedSection = (secLower == L"trusteddevices");
        } else if (!trimmed.empty() && trimmed.front() != L';' && trimmed.front() != L'#') {
            size_t eq = line.find(L'=');
            if (eq != std::wstring::npos) {
                std::wstring keyPart = line.substr(0, eq);
                std::wstring keyLower = ToLowerWide(TrimWide(keyPart));
                if (inTrustedSection || IsSensitiveIniKey(keyLower)) {
                    resultLine = keyPart + L"=<redacted>";
                }
            }
        }

        if (!first) {
            out += L"\r\n";
        }
        first = false;
        out += resultLine;
    }
    return out;
}

bool ExportDiagnosticBundle(const std::wstring& roleTag,
                            const std::wstring& iniPath,
                            const std::wstring& extraReport,
                            std::wstring& outZipPath) {
    outZipPath.clear();
    Logger::Instance().Flush();

    std::vector<ZipEntry> entries;

    // 1. system_report.txt
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stampBuf[64]{};
    swprintf_s(stampBuf, L"%04u-%02u-%02u %02u:%02u:%02u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    std::wstring report;
    report += L"Screen2PC Diagnostic Bundle\r\n";
    report += L"===========================\r\n";
    report += L"Generated: " + std::wstring(stampBuf) + L"\r\n";
    report += L"Role: " + (roleTag.empty() ? std::wstring(L"Unknown") : roleTag) + L"\r\n";
    report += L"Version: " + FormatVersionTuple(CurrentAppVersionTuple()) + L"\r\n";
    report += L"Protocol: v" + std::to_wstring(kProtocolVersion) + L"\r\n";
    report += L"OS: " + ReadWindowsVersionSummary() + L"\r\n";
    if (!extraReport.empty()) {
        report += L"\r\n--- Runtime Status ---\r\n" + extraReport + L"\r\n";
    }
    {
        std::string utf8 = WideToUtf8(report);
        ZipEntry ze;
        ze.nameUtf8 = "system_report.txt";
        ze.data.assign(utf8.begin(), utf8.end());
        entries.push_back(std::move(ze));
    }

    // 2. config_sanitized.ini
    if (!iniPath.empty()) {
        std::vector<uint8_t> iniBytes = ReadFileBytesLimited(iniPath, 512 * 1024);
        if (!iniBytes.empty()) {
            std::wstring cleanIni = SanitizeIniForDiagnostics(DecodeTextBytes(iniBytes));
            std::string utf8 = WideToUtf8(cleanIni);
            ZipEntry ze;
            ze.nameUtf8 = "config_sanitized.ini";
            ze.data.assign(utf8.begin(), utf8.end());
            entries.push_back(std::move(ze));
        }
    }

    // 3. Up to 3 newest log files from Logger::GetLogDirectory()
    std::wstring logDir = Logger::Instance().GetLogDirectory();
    if (!logDir.empty()) {
        struct LogFileInfo {
            std::wstring name;
            std::wstring fullPath;
            FILETIME lastWrite{};
        };
        std::vector<LogFileInfo> logs;
        std::wstring pat = logDir + L"\\*.log";
        WIN32_FIND_DATAW fd{};
        HANDLE hFind = FindFirstFileW(pat.c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE) {
            do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
                logs.push_back({ fd.cFileName, logDir + L"\\" + fd.cFileName, fd.ftLastWriteTime });
            } while (FindNextFileW(hFind, &fd));
            FindClose(hFind);
        }
        std::sort(logs.begin(), logs.end(), [](const LogFileInfo& a, const LogFileInfo& b) {
            return CompareFileTime(&a.lastWrite, &b.lastWrite) > 0;
        });
        const size_t keep = std::min<size_t>(3, logs.size());
        for (size_t i = 0; i < keep; ++i) {
            std::vector<uint8_t> data = ReadFileBytesLimited(logs[i].fullPath, 2 * 1024 * 1024);
            if (!data.empty()) {
                ZipEntry ze;
                ze.nameUtf8 = "logs/" + WideToUtf8(logs[i].name);
                ze.data = std::move(data);
                entries.push_back(std::move(ze));
            }
        }
    }

    std::vector<uint8_t> zipBytes;
    if (!BuildZipStoreArchive(entries, zipBytes) || zipBytes.empty()) {
        return false;
    }

    std::wstring outDir = FileTransfer::DefaultDownloadDir();
    wchar_t fileStamp[32]{};
    swprintf_s(fileStamp, L"%04u%02u%02u_%02u%02u%02u",
               st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    std::wstring safeRole = FileTransfer::SanitizeFilename(roleTag.empty() ? L"App" : roleTag);
    std::wstring filename = L"Screen2PC_Diagnostics_" + safeRole + L"_" + fileStamp + L".zip";
    std::wstring dest = FileTransfer::ResolveUniqueDestPath(outDir, filename);

    HANDLE hOut = CreateFileW(dest.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        return false;
    }
    size_t writtenTotal = 0;
    bool writeOk = true;
    while (writtenTotal < zipBytes.size()) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(65536, zipBytes.size() - writtenTotal));
        DWORD written = 0;
        if (!WriteFile(hOut, zipBytes.data() + writtenTotal, chunk, &written, nullptr) || written == 0) {
            writeOk = false;
            break;
        }
        writtenTotal += written;
    }
    CloseHandle(hOut);
    if (!writeOk) {
        DeleteFileW(dest.c_str());
        return false;
    }

    outZipPath = dest;
    Logger::Instance().Info("DIAG", L"Exported diagnostic bundle -> " + outZipPath);
    return true;
}

} // namespace s2p
