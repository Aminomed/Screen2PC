#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace s2p {

struct HotkeyBinding {
    uint32_t modifiers = 0; // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN
    uint32_t vk = 0;

    bool IsValid() const { return vk != 0; }
    bool operator==(const HotkeyBinding& o) const {
        return modifiers == o.modifiers && vk == o.vk;
    }
};

struct SenderHotkeys {
    HotkeyBinding toggleKvm{ MOD_CONTROL | MOD_SHIFT, 'K' };
    HotkeyBinding toggleConnect{ MOD_CONTROL | MOD_SHIFT, 'C' };
    HotkeyBinding toggleDim{ MOD_CONTROL | MOD_SHIFT, 'D' };
};

struct ReceiverHotkeys {
    HotkeyBinding toggleKvm{ MOD_CONTROL | MOD_ALT, 'K' };
    HotkeyBinding toggleFullscreen{ 0, VK_F11 };
    HotkeyBinding exitFullscreenKvm{ 0, VK_ESCAPE };
    HotkeyBinding toggleHud{ MOD_CONTROL | MOD_ALT, 'H' };
    HotkeyBinding panicRelease{ MOD_CONTROL | MOD_ALT, VK_BACK };
};

std::wstring FormatHotkey(const HotkeyBinding& b);
bool ParseHotkey(const std::wstring& s, HotkeyBinding& out);
bool MatchesKeyEvent(const HotkeyBinding& b, uint32_t vk, bool ctrl, bool alt, bool shift, bool win);
std::vector<bool> FindHotkeyConflicts(const std::vector<HotkeyBinding>& bindings);
bool HasReceiverHotkeyConflict(const ReceiverHotkeys& hk);

SenderHotkeys LoadSenderHotkeys(const std::wstring& iniPath);
void SaveSenderHotkeys(const std::wstring& iniPath, const SenderHotkeys& hk);

ReceiverHotkeys LoadReceiverHotkeys(const std::wstring& iniPath);
void SaveReceiverHotkeys(const std::wstring& iniPath, const ReceiverHotkeys& hk);

} // namespace s2p
