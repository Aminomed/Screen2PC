#pragma once
#include <vector>
#include <cstdint>
#include "../driver/DriverProtocol.h"

namespace s2p {

class VirtualDisplayCtl {
public:
    static bool IsDriverActive();
    static bool SetMonitors(const std::vector<vdd::VddMonitorSpec>& specs);
    static bool ClearMonitors();
    static void DeleteConfigFile();

private:
    static bool SendCommand(const vdd::VddCommand& cmd, vdd::VddReply& outReply);
    static void SaveConfigFile(const vdd::VddCommand& cmd);
};

} // namespace s2p
