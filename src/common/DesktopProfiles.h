#pragma once
#include "Protocol.h"
#include <cstdint>

namespace s2p {

enum class DesktopProfileId : uint8_t {
    Custom        = 0,
    WorkText      = 1,
    VideoCinema   = 2,
    BatteryMobile = 3
};

struct DesktopProfileSpec {
    DesktopProfileId id = DesktopProfileId::Custom;
    CodecType codec = CodecType::HEVC;
    uint32_t bitrateMbps = 0;       // 0 = Auto
    uint32_t targetFps = 0;         // 0 = Auto
    bool streamAdvanced = false;
    int displayModeOverride = -1;   // -1 = keep current, 1 = ExtendPrimary
    bool kvmEnabled = true;
    bool audioEnabled = true;
    bool smoothVSync = false;
    bool dimLaptop = false;
};

inline DesktopProfileSpec GetDesktopProfileSpec(DesktopProfileId id) {
    DesktopProfileSpec s{};
    s.id = id;
    switch (id) {
    case DesktopProfileId::WorkText:
        s.codec = CodecType::DeltaLossless;
        s.bitrateMbps = 0;
        s.targetFps = 0;
        s.streamAdvanced = false;
        s.displayModeOverride = -1;
        s.kvmEnabled = true;
        s.audioEnabled = false;
        s.smoothVSync = false;
        s.dimLaptop = false;
        break;
    case DesktopProfileId::VideoCinema:
        s.codec = CodecType::HEVC;
        s.bitrateMbps = 0;
        s.targetFps = 0;
        s.streamAdvanced = false;
        s.displayModeOverride = -1;
        s.kvmEnabled = true;
        s.audioEnabled = true;
        s.smoothVSync = true;
        s.dimLaptop = false;
        break;
    case DesktopProfileId::BatteryMobile:
        s.codec = CodecType::HEVC;
        s.bitrateMbps = 0;
        s.targetFps = 30;
        s.streamAdvanced = true;
        s.displayModeOverride = 1; // ExtendPrimary
        s.kvmEnabled = true;
        s.audioEnabled = false;
        s.smoothVSync = false;
        s.dimLaptop = true;
        break;
    case DesktopProfileId::Custom:
    default:
        break;
    }
    return s;
}

inline const wchar_t* DesktopProfileShortLabel(DesktopProfileId id, bool english) {
    switch (id) {
    case DesktopProfileId::WorkText:      return english ? L"Work / Text" : L"Arbeit / Text";
    case DesktopProfileId::VideoCinema:   return english ? L"Video / Cinema" : L"Video / Kino";
    case DesktopProfileId::BatteryMobile: return english ? L"Battery / Mobile" : L"Akku / Mobil";
    default:                              return english ? L"Custom" : L"Benutzerdefiniert";
    }
}

inline const wchar_t* DesktopProfileCompactTag(DesktopProfileId id, bool english) {
    switch (id) {
    case DesktopProfileId::WorkText:      return english ? L"Work" : L"Arbeit";
    case DesktopProfileId::VideoCinema:   return L"Video";
    case DesktopProfileId::BatteryMobile: return english ? L"Battery" : L"Akku";
    default:                              return L"Custom";
    }
}

inline const wchar_t* DesktopProfileSubtitle(DesktopProfileId id, bool english) {
    switch (id) {
    case DesktopProfileId::WorkText:
        return english ? L"Delta Lossless · KVM on · Audio off" : L"Delta Lossless · KVM an · Audio aus";
    case DesktopProfileId::VideoCinema:
        return english ? L"HEVC · Smooth VSync · Audio on" : L"HEVC · Smooth VSync · Audio an";
    case DesktopProfileId::BatteryMobile:
        return english ? L"Monitor 1 · 30 FPS · Dim screen" : L"Monitor 1 · 30 FPS · Abdunkeln";
    default:
        return english ? L"Custom settings" : L"Individuelle Einstellungen";
    }
}

} // namespace s2p
