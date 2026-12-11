#include "Hotkeys.h"

#include <cwctype>
#include <sstream>

namespace s2p {

namespace {

std::wstring TrimWs(const std::wstring& s) {
    size_t start = 0;
    while (start < s.size() && std::iswspace(s[start])) ++start;
    size_t end = s.size();
    while (end > start && std::iswspace(s[end - 1])) --end;
    return s.substr(start, end - start);
}

std::wstring ToUpper(const std::wstring& s) {
    std::wstring out = s;
    for (wchar_t& c : out) {
        c = static_cast<wchar_t>(std::towupper(c));
    }
    return out;
}

std::wstring VkToName(uint32_t vk) {
    if (vk == 0) return L"";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        return std::wstring(1, static_cast<wchar_t>(vk));
    }
    if (vk >= VK_F1 && vk <= VK_F24) {
        return L"F" + std::to_wstring(1 + (vk - VK_F1));
    }
    switch (vk) {
    case VK_ESCAPE: return L"ESC";
    case VK_SPACE:  return L"Space";
    case VK_TAB:    return L"Tab";
    case VK_RETURN: return L"Enter";
    case VK_BACK:   return L"Backspace";
    case VK_DELETE: return L"Delete";
    case VK_INSERT: return L"Insert";
    case VK_HOME:   return L"Home";
    case VK_END:    return L"End";
    case VK_PRIOR:  return L"PageUp";
    case VK_NEXT:   return L"PageDown";
    case VK_LEFT:   return L"Left";
    case VK_RIGHT:  return L"Right";
    case VK_UP:     return L"Up";
    case VK_DOWN:   return L"Down";
    case VK_PAUSE:  return L"Pause";
    default: break;
    }
    wchar_t buf[32]{};
    swprintf_s(buf, L"VK_%02X", static_cast<unsigned>(vk));
    return buf;
}

uint32_t NameToVk(const std::wstring& raw) {
    std::wstring u = ToUpper(TrimWs(raw));
    if (u.empty()) return 0;
    if (u.size() == 1) {
        wchar_t c = u[0];
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) {
            return static_cast<uint32_t>(c);
        }
    }
    if (u.size() >= 2 && u[0] == L'F') {
        try {
            int fnum = std::stoi(u.substr(1));
            if (fnum >= 1 && fnum <= 24) {
                return static_cast<uint32_t>(VK_F1 + (fnum - 1));
            }
        } catch (...) {
        }
    }
    if (u == L"ESC" || u == L"ESCAPE") return VK_ESCAPE;
    if (u == L"SPACE" || u == L"LEERTASTE") return VK_SPACE;
    if (u == L"TAB") return VK_TAB;
    if (u == L"ENTER" || u == L"RETURN") return VK_RETURN;
    if (u == L"BACKSPACE" || u == L"BACK") return VK_BACK;
    if (u == L"DELETE" || u == L"DEL" || u == L"ENTF") return VK_DELETE;
    if (u == L"INSERT" || u == L"INS" || u == L"EINFG") return VK_INSERT;
    if (u == L"HOME" || u == L"POS1") return VK_HOME;
    if (u == L"END" || u == L"ENDE") return VK_END;
    if (u == L"PAGEUP" || u == L"PGUP" || u == L"BILDUP") return VK_PRIOR;
    if (u == L"PAGEDOWN" || u == L"PGDN" || u == L"BILDDOWN") return VK_NEXT;
    if (u == L"LEFT" || u == L"LINKS") return VK_LEFT;
    if (u == L"RIGHT" || u == L"RECHTS") return VK_RIGHT;
    if (u == L"UP" || u == L"HOCH") return VK_UP;
    if (u == L"DOWN" || u == L"RUNTER") return VK_DOWN;
    if (u == L"PAUSE") return VK_PAUSE;
    if (u.rfind(L"VK_", 0) == 0 && u.size() >= 4) {
        try {
            unsigned long v = std::stoul(u.substr(3), nullptr, 16);
            if (v > 0 && v <= 0xFF) return static_cast<uint32_t>(v);
        } catch (...) {
        }
    }
    return 0;
}

HotkeyBinding LoadHotkeyIni(const std::wstring& iniPath,
                            const wchar_t* section,
                            const wchar_t* key,
                            const HotkeyBinding& defVal) {
    if (iniPath.empty()) return defVal;
    wchar_t buf[128]{};
    GetPrivateProfileStringW(section, key, L"", buf, _countof(buf), iniPath.c_str());
    HotkeyBinding parsed{};
    if (buf[0] != L'\0' && ParseHotkey(buf, parsed)) {
        return parsed;
    }
    return defVal;
}

void SaveHotkeyIni(const std::wstring& iniPath,
                   const wchar_t* section,
                   const wchar_t* key,
                   const HotkeyBinding& val) {
    if (iniPath.empty() || !val.IsValid()) return;
    std::wstring formatted = FormatHotkey(val);
    WritePrivateProfileStringW(section, key, formatted.c_str(), iniPath.c_str());
}

} // namespace

std::wstring FormatHotkey(const HotkeyBinding& b) {
    if (b.vk == 0) return L"";
    std::wstring out;
    if (b.modifiers & MOD_CONTROL) out += L"Ctrl+";
    if (b.modifiers & MOD_ALT)     out += L"Alt+";
    if (b.modifiers & MOD_SHIFT)   out += L"Shift+";
    if (b.modifiers & MOD_WIN)     out += L"Win+";
    out += VkToName(b.vk);
    return out;
}

bool ParseHotkey(const std::wstring& s, HotkeyBinding& out) {
    std::wstring trimmed = TrimWs(s);
    if (trimmed.empty()) return false;

    uint32_t mods = 0;
    uint32_t vk = 0;

    std::wstringstream ss(trimmed);
    std::wstring part;
    while (std::getline(ss, part, L'+')) {
        std::wstring tok = ToUpper(TrimWs(part));
        if (tok.empty()) continue;
        if (tok == L"CTRL" || tok == L"STRG" || tok == L"CONTROL") {
            mods |= MOD_CONTROL;
        } else if (tok == L"ALT" || tok == L"MENU") {
            mods |= MOD_ALT;
        } else if (tok == L"SHIFT" || tok == L"UMSCHALT") {
            mods |= MOD_SHIFT;
        } else if (tok == L"WIN" || tok == L"SUPER" || tok == L"META") {
            mods |= MOD_WIN;
        } else {
            uint32_t parsedVk = NameToVk(tok);
            if (parsedVk == 0) return false;
            vk = parsedVk;
        }
    }

    if (vk == 0) return false;
    out.modifiers = mods;
    out.vk = vk;
    return true;
}

bool MatchesKeyEvent(const HotkeyBinding& b, uint32_t vk, bool ctrl, bool alt, bool shift, bool win) {
    if (b.vk == 0 || vk != b.vk) return false;
    const bool wantCtrl  = (b.modifiers & MOD_CONTROL) != 0;
    const bool wantAlt   = (b.modifiers & MOD_ALT) != 0;
    const bool wantShift = (b.modifiers & MOD_SHIFT) != 0;
    const bool wantWin   = (b.modifiers & MOD_WIN) != 0;
    return ctrl == wantCtrl && alt == wantAlt && shift == wantShift && win == wantWin;
}

std::vector<bool> FindHotkeyConflicts(const std::vector<HotkeyBinding>& bindings) {
    std::vector<bool> conflicts(bindings.size(), false);
    for (size_t i = 0; i < bindings.size(); ++i) {
        if (!bindings[i].IsValid()) continue;
        for (size_t j = i + 1; j < bindings.size(); ++j) {
            if (!bindings[j].IsValid()) continue;
            if (bindings[i] == bindings[j]) {
                conflicts[i] = true;
                conflicts[j] = true;
            }
        }
    }
    return conflicts;
}

bool HasReceiverHotkeyConflict(const ReceiverHotkeys& hk) {
    const auto flags = FindHotkeyConflicts({
        hk.toggleKvm,
        hk.toggleFullscreen,
        hk.exitFullscreenKvm,
        hk.toggleHud,
        hk.panicRelease
    });
    for (bool c : flags) {
        if (c) return true;
    }
    return false;
}

SenderHotkeys LoadSenderHotkeys(const std::wstring& iniPath) {
    SenderHotkeys hk;
    hk.toggleKvm     = LoadHotkeyIni(iniPath, L"Sender", L"HotkeyToggleKvm", hk.toggleKvm);
    hk.toggleConnect = LoadHotkeyIni(iniPath, L"Sender", L"HotkeyToggleConnect", hk.toggleConnect);
    hk.toggleDim     = LoadHotkeyIni(iniPath, L"Sender", L"HotkeyToggleDim", hk.toggleDim);
    return hk;
}

void SaveSenderHotkeys(const std::wstring& iniPath, const SenderHotkeys& hk) {
    SaveHotkeyIni(iniPath, L"Sender", L"HotkeyToggleKvm", hk.toggleKvm);
    SaveHotkeyIni(iniPath, L"Sender", L"HotkeyToggleConnect", hk.toggleConnect);
    SaveHotkeyIni(iniPath, L"Sender", L"HotkeyToggleDim", hk.toggleDim);
}

ReceiverHotkeys LoadReceiverHotkeys(const std::wstring& iniPath) {
    ReceiverHotkeys hk;
    hk.toggleKvm         = LoadHotkeyIni(iniPath, L"Receiver", L"HotkeyToggleKvm", hk.toggleKvm);
    hk.toggleFullscreen  = LoadHotkeyIni(iniPath, L"Receiver", L"HotkeyToggleFullscreen", hk.toggleFullscreen);
    hk.exitFullscreenKvm = LoadHotkeyIni(iniPath, L"Receiver", L"HotkeyExitFullscreenKvm", hk.exitFullscreenKvm);
    hk.toggleHud         = LoadHotkeyIni(iniPath, L"Receiver", L"HotkeyToggleHud", hk.toggleHud);
    hk.panicRelease      = LoadHotkeyIni(iniPath, L"Receiver", L"HotkeyPanicRelease", hk.panicRelease);
    return hk;
}

void SaveReceiverHotkeys(const std::wstring& iniPath, const ReceiverHotkeys& hk) {
    SaveHotkeyIni(iniPath, L"Receiver", L"HotkeyToggleKvm", hk.toggleKvm);
    SaveHotkeyIni(iniPath, L"Receiver", L"HotkeyToggleFullscreen", hk.toggleFullscreen);
    SaveHotkeyIni(iniPath, L"Receiver", L"HotkeyExitFullscreenKvm", hk.exitFullscreenKvm);
    SaveHotkeyIni(iniPath, L"Receiver", L"HotkeyToggleHud", hk.toggleHud);
    SaveHotkeyIni(iniPath, L"Receiver", L"HotkeyPanicRelease", hk.panicRelease);
}

} // namespace s2p
