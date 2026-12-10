#pragma once
#include <cstdint>
#include <vector>
#include <algorithm>
#include <guiddef.h>

namespace s2p::vdd {

constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\Screen2PC_VDD";
constexpr wchar_t kConfigDir[] = L"C:\\ProgramData\\Screen2PC";
constexpr wchar_t kConfigFile[] = L"C:\\ProgramData\\Screen2PC\\monitors.cfg";
constexpr wchar_t kHardwareId[] = L"Root\\Screen2PCVDD";

constexpr uint32_t kVddMagic = 0x56444431; // "VDD1"
constexpr uint32_t kMaxVirtualMonitors = 2;

enum class VddOp : uint32_t {
    Ping        = 1,
    SetMonitors = 2
};

#pragma pack(push, 1)

struct VddMonitorSpec {
    uint32_t width;
    uint32_t height;
    uint32_t refreshHz;
};

struct VddCommand {
    uint32_t magic;
    uint32_t op;           // VddOp
    uint32_t monitorCount; // 0..2
    VddMonitorSpec monitors[kMaxVirtualMonitors];
};

struct VddReply {
    uint32_t magic;
    uint32_t status;         // 0 = OK, nonzero = Win32/NTSTATUS error
    uint32_t activeMonitors; // Currently attached virtual monitors
};

#pragma pack(pop)

inline GUID MakeDeterministicMonitorGuid(uint32_t connectorIndex) {
    // Fixed Screen2PC virtual display container UUID base with connectorIndex in last 4 bytes.
    GUID g{ 0x53325043, 0x5644, 0x4430, { 0x80, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 } };
    g.Data4[4] = static_cast<unsigned char>((connectorIndex >> 24) & 0xFFu);
    g.Data4[5] = static_cast<unsigned char>((connectorIndex >> 16) & 0xFFu);
    g.Data4[6] = static_cast<unsigned char>((connectorIndex >> 8) & 0xFFu);
    g.Data4[7] = static_cast<unsigned char>(connectorIndex & 0xFFu);
    return g;
}

inline bool VddMonitorSpecEquals(const VddMonitorSpec& a, const VddMonitorSpec& b) {
    return a.width == b.width && a.height == b.height && a.refreshHz == b.refreshHz;
}

struct ActiveMonitorSlot {
    uint32_t connectorIndex = 0;
    VddMonitorSpec spec{};
};

struct MonitorTransitionOp {
    bool isArrive = false; // true = Arrive on connectorIndex with spec; false = Depart connectorIndex
    uint32_t connectorIndex = 0;
    VddMonitorSpec spec{};
};

inline std::vector<MonitorTransitionOp> PlanZeroGapMonitorTransition(
    const std::vector<ActiveMonitorSlot>& current,
    const std::vector<VddMonitorSpec>& desired,
    uint32_t maxMonitors = kMaxVirtualMonitors) {
    std::vector<MonitorTransitionOp> ops;
    const size_t clampedCount = std::min<size_t>(desired.size(), static_cast<size_t>(maxMonitors));

    if (clampedCount == 0) {
        for (const auto& c : current) {
            ops.push_back(MonitorTransitionOp{ false, c.connectorIndex, c.spec });
        }
        return ops;
    }

    std::vector<ActiveMonitorSlot> active = current;
    std::vector<bool> kept(active.size(), false);
    std::vector<bool> satisfied(clampedCount, false);

    // Greedy 1-to-1 match of existing virtual monitors whose spec already matches.
    for (size_t d = 0; d < clampedCount; ++d) {
        for (size_t e = 0; e < active.size(); ++e) {
            if (!kept[e] && VddMonitorSpecEquals(active[e].spec, desired[d])) {
                kept[e] = true;
                satisfied[d] = true;
                break;
            }
        }
    }

    // Create any missing desired monitors BEFORE departing unneeded ones (unless at maxMonitors capacity),
    // ensuring active virtual display count stays >= 1 across every 2->1 / 1->2 / 1->1 / 2->2 transition.
    for (size_t d = 0; d < clampedCount; ++d) {
        if (satisfied[d]) continue;

        if (active.size() >= static_cast<size_t>(maxMonitors)) {
            for (size_t e = 0; e < active.size(); ++e) {
                if (!kept[e]) {
                    ops.push_back(MonitorTransitionOp{ false, active[e].connectorIndex, active[e].spec });
                    active.erase(active.begin() + static_cast<std::ptrdiff_t>(e));
                    kept.erase(kept.begin() + static_cast<std::ptrdiff_t>(e));
                    break;
                }
            }
        }

        uint32_t conn = 0;
        while (conn < maxMonitors) {
            bool inUse = false;
            for (const auto& a : active) {
                if (a.connectorIndex == conn) {
                    inUse = true;
                    break;
                }
            }
            if (!inUse) break;
            ++conn;
        }

        ops.push_back(MonitorTransitionOp{ true, conn, desired[d] });
        active.push_back(ActiveMonitorSlot{ conn, desired[d] });
        kept.push_back(true);
    }

    // Depart any extra monitors that are no longer needed.
    for (size_t e = 0; e < active.size(); ++e) {
        if (!kept[e]) {
            ops.push_back(MonitorTransitionOp{ false, active[e].connectorIndex, active[e].spec });
        }
    }

    return ops;
}

} // namespace s2p::vdd
