#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cwctype>
#include <set>
#include <string>
#include <vector>
#include "../driver/DriverProtocol.h"
#include "Protocol.h"

namespace s2p {

inline bool ContainsCaseInsensitive(const std::wstring& hay, const std::wstring& needle) {
    if (needle.empty() || hay.size() < needle.size()) return false;
    auto it = std::search(
        hay.begin(), hay.end(),
        needle.begin(), needle.end(),
        [](wchar_t a, wchar_t b) { return std::towlower(a) == std::towlower(b); });
    return it != hay.end();
}

inline bool IsScreen2PCVirtualIdentifier(const std::wstring& text) {
    return ContainsCaseInsensitive(text, L"screen2pcvdd") ||
           ContainsCaseInsensitive(text, L"screen2pc");
}

inline bool IsInternalOutputTechnology(uint32_t tech) {
    return tech == 0x80000000u || // DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL
           tech == 6u ||          // DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS
           tech == 11u ||         // DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED
           tech == 13u;           // DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED
}

struct DisplayOutputCandidate {
    std::wstring deviceName;
    RECT desktopRect{};
    uint32_t width = 0;
    uint32_t height = 0;
    bool isPrimary = false;
    bool isVirtualDisplay = false;
    bool isInternalPanel = false;
};

struct VirtualDisplaySelectionResult {
    std::vector<size_t> selectedIndices;
    bool hasOverlappingPrimary = false;
    bool anyInternalActive = false;
    bool hasExtraVirtualDisplays = false;
    size_t activeVirtualCount = 0;
};

inline VirtualDisplaySelectionResult SelectVirtualDisplayCandidates(
    const std::vector<DisplayOutputCandidate>& before,
    const std::vector<DisplayOutputCandidate>& after,
    const std::vector<vdd::VddMonitorSpec>& specs,
    uint32_t desiredCount,
    bool allowExtraVirtualFallback = false) {
    VirtualDisplaySelectionResult res{};

    std::set<std::wstring> beforeNames;
    for (const auto& o : before) {
        beforeNames.insert(o.deviceName);
    }

    for (const auto& o : after) {
        if (o.isInternalPanel && !o.isVirtualDisplay) {
            res.anyInternalActive = true;
            break;
        }
    }

    std::vector<size_t> virtualIndices;
    for (size_t i = 0; i < after.size(); ++i) {
        if (after[i].isVirtualDisplay) {
            virtualIndices.push_back(i);
        }
    }
    res.activeVirtualCount = virtualIndices.size();
    res.hasExtraVirtualDisplays = (res.activeVirtualCount > static_cast<size_t>(desiredCount));

    std::vector<size_t> candidateIndices;
    auto pushUniqueCandidate = [&](size_t idx) {
        if (std::find(candidateIndices.begin(), candidateIndices.end(), idx) == candidateIndices.end()) {
            candidateIndices.push_back(idx);
        }
    };

    if (!virtualIndices.empty()) {
        // Explicit Screen2PC virtual displays found (including isPrimary == true when laptop lid is closed)
        candidateIndices = virtualIndices;
    } else {
        // Fallback when OS metadata did not tag Screen2PC device strings:
        // Pref A: newly appeared non-internal outputs
        for (size_t i = 0; i < after.size(); ++i) {
            if (!after[i].isInternalPanel && beforeNames.find(after[i].deviceName) == beforeNames.end()) {
                pushUniqueCandidate(i);
            }
        }

        // Pref B: existing non-primary, non-internal outputs matching requested dimensions
        if (candidateIndices.size() < desiredCount) {
            for (const auto& s : specs) {
                for (size_t i = 0; i < after.size(); ++i) {
                    if (after[i].isPrimary || after[i].isInternalPanel) continue;
                    if (after[i].width == s.width && after[i].height == s.height) {
                        pushUniqueCandidate(i);
                        break;
                    }
                }
            }
        }

        // Pref C: any non-primary, non-internal output
        if (candidateIndices.size() < desiredCount) {
            for (size_t i = 0; i < after.size(); ++i) {
                if (candidateIndices.size() >= desiredCount) break;
                if (after[i].isPrimary || after[i].isInternalPanel) continue;
                pushUniqueCandidate(i);
            }
        }

        // Pref D (Lid-closed fallback): when NO internal panel is active, the primary (0,0) display
        // itself may be the Screen2PC virtual display!
        if (candidateIndices.size() < desiredCount && !res.anyInternalActive) {
            for (const auto& s : specs) {
                for (size_t i = 0; i < after.size(); ++i) {
                    if (candidateIndices.size() >= desiredCount) break;
                    if (after[i].width == s.width && after[i].height == s.height) {
                        pushUniqueCandidate(i);
                    }
                }
            }
            for (size_t i = 0; i < after.size(); ++i) {
                if (candidateIndices.size() >= desiredCount) break;
                pushUniqueCandidate(i);
            }
        }
    }

    // Detect Duplicate/Clone topology against `after`:
    // if any candidate is at (0,0) AND another output in `after` is also at (0,0).
    for (size_t ci : candidateIndices) {
        const auto& c = after[ci];
        if (c.desktopRect.left == 0 && c.desktopRect.top == 0) {
            for (size_t j = 0; j < after.size(); ++j) {
                if (after[j].deviceName != c.deviceName &&
                    after[j].desktopRect.left == 0 && after[j].desktopRect.top == 0) {
                    res.hasOverlappingPrimary = true;
                    break;
                }
            }
        }
        if (res.hasOverlappingPrimary) break;
    }

    // When switching 2 -> 1 while the departing 2nd virtual monitor has not yet disappeared from DXGI,
    // wait briefly (unless allowExtraVirtualFallback) so we pick the surviving virtual monitor cleanly.
    if (res.hasExtraVirtualDisplays && !allowExtraVirtualFallback) {
        return res;
    }

    if (!res.hasOverlappingPrimary && candidateIndices.size() >= desiredCount) {
        auto alreadySelected = [&](size_t idx) {
            return std::find(res.selectedIndices.begin(), res.selectedIndices.end(), idx) != res.selectedIndices.end();
        };

        for (const auto& s : specs) {
            if (res.selectedIndices.size() >= desiredCount) break;
            for (size_t ci : candidateIndices) {
                if (!alreadySelected(ci) && after[ci].width == s.width && after[ci].height == s.height) {
                    res.selectedIndices.push_back(ci);
                    break;
                }
            }
        }
        for (size_t ci : candidateIndices) {
            if (res.selectedIndices.size() >= desiredCount) break;
            if (!alreadySelected(ci)) {
                res.selectedIndices.push_back(ci);
            }
        }
    }

    return res;
}

struct ScaledMonitorBox {
    uint32_t monitorIndex = 0;
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    bool isPrimary = false;
    bool isSelected = false;
};

inline std::vector<ScaledMonitorBox> ComputeMonitorDiagramLayout(
    const std::vector<MonitorDesc>& monitors,
    float canvasX,
    float canvasY,
    float canvasW,
    float canvasH,
    float padding = 10.0f,
    uint32_t selectedMask = 0xFFFFFFFFu) {
    std::vector<ScaledMonitorBox> out;
    if (monitors.empty()) return out;

    const float availW = std::max(1.0f, canvasW - 2.0f * padding);
    const float availH = std::max(1.0f, canvasH - 2.0f * padding);

    int32_t minX = 0x7FFFFFFF, minY = 0x7FFFFFFF;
    int32_t maxX = -0x7FFFFFFF, maxY = -0x7FFFFFFF;
    struct RawBox { int32_t l, t, w, h; uint32_t idx; bool primary; bool selected; };
    std::vector<RawBox> raws;
    raws.reserve(monitors.size());

    for (size_t i = 0; i < monitors.size(); ++i) {
        const auto& m = monitors[i];
        int32_t w = (m.right > m.left) ? (m.right - m.left) : static_cast<int32_t>(m.width > 0 ? m.width : 1920u);
        int32_t h = (m.bottom > m.top) ? (m.bottom - m.top) : static_cast<int32_t>(m.height > 0 ? m.height : 1080u);
        int32_t l = m.left;
        int32_t t = m.top;
        int32_t r = l + w;
        int32_t b = t + h;
        minX = std::min(minX, l);
        minY = std::min(minY, t);
        maxX = std::max(maxX, r);
        maxY = std::max(maxY, b);
        const uint32_t bitIdx = (m.index < 32u) ? m.index : static_cast<uint32_t>(i);
        const bool sel = (selectedMask == 0xFFFFFFFFu) || ((selectedMask & (1u << bitIdx)) != 0);
        raws.push_back({ l, t, w, h, m.index, m.isPrimary != 0, sel });
    }

    const float totalW = static_cast<float>(std::max<int32_t>(1, maxX - minX));
    const float totalH = static_cast<float>(std::max<int32_t>(1, maxY - minY));
    const float scale = std::min(availW / totalW, availH / totalH);
    const float scaledW = totalW * scale;
    const float scaledH = totalH * scale;
    const float originX = canvasX + padding + (availW - scaledW) * 0.5f;
    const float originY = canvasY + padding + (availH - scaledH) * 0.5f;

    out.reserve(raws.size());
    for (const auto& r : raws) {
        ScaledMonitorBox box;
        box.monitorIndex = r.idx;
        box.x = originX + static_cast<float>(r.l - minX) * scale;
        box.y = originY + static_cast<float>(r.t - minY) * scale;
        box.w = std::max(4.0f, static_cast<float>(r.w) * scale);
        box.h = std::max(4.0f, static_cast<float>(r.h) * scale);
        box.isPrimary = r.primary;
        box.isSelected = r.selected;
        out.push_back(box);
    }
    return out;
}

} // namespace s2p
