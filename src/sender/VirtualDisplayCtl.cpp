#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "VirtualDisplayCtl.h"
#include "../common/Logger.h"
#include <algorithm>
#include <cstring>

namespace s2p {

bool VirtualDisplayCtl::SendCommand(const vdd::VddCommand& cmd, vdd::VddReply& outReply) {
    const bool isPing = (cmd.op == static_cast<uint32_t>(vdd::VddOp::Ping));
    const DWORD waitPipeMs = isPing ? 150u : 600u;
    const DWORD ioTimeoutMs = isPing ? 300u : 3000u;

    if (!isPing) {
        Logger::Instance().SetThreadBreadcrumb("VDD", L"WaitNamedPipe op=" + std::to_wstring(cmd.op) +
                                                       L" monitors=" + std::to_wstring(cmd.monitorCount));
        Logger::Instance().Trace("VDD", L"SendCommand start op=" + std::to_wstring(cmd.op) +
                                        L" monitors=" + std::to_wstring(cmd.monitorCount));
    }

    if (!WaitNamedPipeW(vdd::kPipeName, waitPipeMs)) {
        if (!isPing) {
            Logger::Instance().Warn("VDD", L"WaitNamedPipeW failed/timeout err=" + std::to_wstring(GetLastError()));
            Logger::Instance().ClearThreadBreadcrumb("VDD");
        }
        return false;
    }
    HANDLE hPipe = CreateFileW(vdd::kPipeName, GENERIC_READ | GENERIC_WRITE, 0,
                               nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (hPipe == INVALID_HANDLE_VALUE) {
        if (!isPing) {
            Logger::Instance().Warn("VDD", L"CreateFileW pipe failed err=" + std::to_wstring(GetLastError()));
            Logger::Instance().ClearThreadBreadcrumb("VDD");
        }
        return false;
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(hPipe, &mode, nullptr, nullptr);

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ov.hEvent) {
        CloseHandle(hPipe);
        if (!isPing) Logger::Instance().ClearThreadBreadcrumb("VDD");
        return false;
    }

    if (!isPing) {
        Logger::Instance().SetThreadBreadcrumb("VDD", L"TransactNamedPipe op=" + std::to_wstring(cmd.op));
    }

    DWORD readBytes = 0;
    BOOL ok = TransactNamedPipe(hPipe, const_cast<vdd::VddCommand*>(&cmd), sizeof(cmd),
                                &outReply, sizeof(outReply), &readBytes, &ov);
    if (!ok) {
        const DWORD err = GetLastError();
        if (err == ERROR_IO_PENDING) {
            DWORD waitRes = WaitForSingleObject(ov.hEvent, ioTimeoutMs);
            if (waitRes == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(hPipe, &ov, &readBytes, FALSE);
            } else {
                Logger::Instance().Warn("VDD", L"Pipe I/O timeout (" + std::to_wstring(ioTimeoutMs) +
                                               L" ms, isPing=" + std::to_wstring(isPing ? 1 : 0) + L") — calling CancelIoEx");
                CancelIoEx(hPipe, &ov);
                DWORD dummy = 0;
                GetOverlappedResult(hPipe, &ov, &dummy, TRUE);
                ok = FALSE;
            }
        } else if (!isPing) {
            Logger::Instance().Warn("VDD", L"TransactNamedPipe failed err=" + std::to_wstring(err));
        }
    }
    CloseHandle(ov.hEvent);
    CloseHandle(hPipe);

    const bool valid = ok && readBytes == sizeof(outReply) && outReply.magic == vdd::kVddMagic;
    if (!isPing) {
        Logger::Instance().Trace("VDD", L"SendCommand done valid=" + std::wstring(valid ? L"true" : L"false") +
                                        L" status=" + std::to_wstring(outReply.status) +
                                        L" activeMonitors=" + std::to_wstring(outReply.activeMonitors));
        Logger::Instance().ClearThreadBreadcrumb("VDD");
    }
    return valid;
}

void VirtualDisplayCtl::SaveConfigFile(const vdd::VddCommand& cmd) {
    CreateDirectoryW(vdd::kConfigDir, nullptr);
    HANDLE hFile = CreateFileW(vdd::kConfigFile, GENERIC_WRITE, FILE_SHARE_READ,
                               nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        WriteFile(hFile, &cmd, sizeof(cmd), &written, nullptr);
        CloseHandle(hFile);
        Logger::Instance().Trace("VDD", L"Saved monitors.cfg monitors=" + std::to_wstring(cmd.monitorCount));
    }
}

void VirtualDisplayCtl::DeleteConfigFile() {
    if (DeleteFileW(vdd::kConfigFile)) {
        Logger::Instance().Trace("VDD", L"Deleted monitors.cfg");
    }
}

bool VirtualDisplayCtl::IsDriverActive() {
    vdd::VddCommand cmd{};
    cmd.magic = vdd::kVddMagic;
    cmd.op = static_cast<uint32_t>(vdd::VddOp::Ping);
    vdd::VddReply reply{};
    return SendCommand(cmd, reply) && reply.status == 0;
}

bool VirtualDisplayCtl::SetMonitors(const std::vector<vdd::VddMonitorSpec>& specs) {
    vdd::VddCommand cmd{};
    cmd.magic = vdd::kVddMagic;
    cmd.op = static_cast<uint32_t>(vdd::VddOp::SetMonitors);
    cmd.monitorCount = static_cast<uint32_t>(std::min<size_t>(specs.size(), vdd::kMaxVirtualMonitors));
    for (uint32_t i = 0; i < cmd.monitorCount; ++i) {
        cmd.monitors[i] = specs[i];
        Logger::Instance().Trace("VDD", L"SetMonitors spec[" + std::to_wstring(i) + L"] " +
                                        std::to_wstring(specs[i].width) + L"x" + std::to_wstring(specs[i].height) +
                                        L"@" + std::to_wstring(specs[i].refreshHz));
    }

    if (cmd.monitorCount > 0) {
        SaveConfigFile(cmd);
    } else {
        DeleteConfigFile();
    }

    vdd::VddReply reply{};
    if (!SendCommand(cmd, reply)) {
        Logger::Instance().Error("VDD_PIPE", L"Virtual Display Driver not reachable on NamedPipe.");
        return false;
    }
    if (reply.status != 0) {
        Logger::Instance().Error("VDD_STATUS", L"Driver returned error status: " + std::to_wstring(reply.status));
        return false;
    }
    return reply.activeMonitors == cmd.monitorCount;
}

bool VirtualDisplayCtl::ClearMonitors() {
    Logger::Instance().Trace("VDD", L"ClearMonitors called");
    DeleteConfigFile();
    vdd::VddCommand cmd{};
    cmd.magic = vdd::kVddMagic;
    cmd.op = static_cast<uint32_t>(vdd::VddOp::SetMonitors);
    cmd.monitorCount = 0;
    vdd::VddReply reply{};
    bool ok = SendCommand(cmd, reply);
    Logger::Instance().Trace("VDD", L"ClearMonitors finished ok=" + std::wstring(ok ? L"true" : L"false"));
    return ok;
}

} // namespace s2p
