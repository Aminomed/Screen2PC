#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace s2p {

struct ZipEntry {
    std::string nameUtf8;
    std::vector<uint8_t> data;
};

// Pure C++20 uncompressed PKZIP (STORE) archive builder.
bool BuildZipStoreArchive(const std::vector<ZipEntry>& entries, std::vector<uint8_t>& outZip);

// Strips secrets (PINs, pairing tokens, MAC addresses, device IDs) from INI text before export.
std::wstring SanitizeIniForDiagnostics(const std::wstring& rawIni);

// Exports a 1-click diagnostic ZIP bundle into %USERPROFILE%\Downloads\Screen2PC\
// containing system_report.txt, config_sanitized.ini, and the most recent log files.
bool ExportDiagnosticBundle(const std::wstring& roleTag,
                            const std::wstring& iniPath,
                            const std::wstring& extraReport,
                            std::wstring& outZipPath);

} // namespace s2p
