#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shobjidl.h>
#include <objbase.h>
#include <timeapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../common/AppIcon.h"
#include "../common/Autostart.h"
#include "../common/BitratePresets.h"
#include "../common/D2DUi.h"
#include "../common/DesktopProfiles.h"
#include "../common/DiagnosticBundle.h"
#include "../common/Hotkeys.h"
#include "../common/Lang.h"
#include "../common/Logger.h"
#include "../common/NetSocket.h"
#include "../common/NetworkQuality.h"
#include "../common/Pairing.h"
#include "../common/UiTheme.h"
#include "../common/Updater.h"
#include "../common/WakeOnLan.h"
#include "PowerPolicy.h"
#include "SenderEngine.h"
#include "VirtualDisplayCtl.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

using s2p::lang::Tr;

constexpr UINT WM_TRAYICON           = WM_APP + 1;
constexpr UINT WM_DISCOVERY_DONE     = WM_APP + 2;
constexpr UINT WM_CONNECT_DONE       = WM_APP + 3;
constexpr UINT WM_UPDATE_CHECK_DONE  = WM_APP + 4;
constexpr UINT WM_UPDATE_DL_DONE     = WM_APP + 5;
constexpr UINT WM_SHOW_PIN_PROMPT    = WM_APP + 6;
constexpr UINT WM_APP_DIM_DISMISSED  = WM_APP + 7;
constexpr UINT WM_REMOTE_CONNECT_REQ = WM_APP + 8;
constexpr UINT WM_APP_HUD_SYNC       = WM_APP + 9;

constexpr UINT_PTR TIMER_TELEMETRY    = 1;
constexpr UINT_PTR TIMER_TRAY_RETRY   = 2;
constexpr UINT_PTR TIMER_UPDATE_CHECK = 3;
constexpr UINT_PTR TIMER_BATTERY      = 4;

constexpr int HOTKEY_ID_KVM     = 1001;
constexpr int HOTKEY_ID_CONNECT = 1002;
constexpr int HOTKEY_ID_DIM     = 1003;

// Control IDs for D2DUiContext
constexpr int ID_NAV_BASE           = 100; // 100..104
constexpr int ID_PROFILE_BASE       = 110; // 111..113 (Work, Video, Battery)
constexpr int ID_DROP_PEERS         = 120;
constexpr int ID_BTN_SCAN           = 121;
constexpr int ID_INPUT_IP           = 122;
constexpr int ID_BTN_CONNECT        = 123;
constexpr int ID_BTN_WOL            = 124;
constexpr int ID_BTN_TRUSTED        = 125;

constexpr int ID_SEG_STREAM_MODE    = 130; // sub 0=Auto, 1=Erweitert
constexpr int ID_DROP_CODEC         = 131;
constexpr int ID_DROP_BITRATE       = 132;
constexpr int ID_DROP_FPS           = 133;
constexpr int ID_TOG_KVM            = 134;
constexpr int ID_TOG_CLIPBOARD      = 135;
constexpr int ID_TOG_AUDIO          = 136;
constexpr int ID_TOG_DIM            = 137;

constexpr int ID_DISP_MODE_BASE     = 150; // 150..153
constexpr int ID_BTN_DRV_INSTALL    = 154;
constexpr int ID_BTN_DRV_UNINSTALL  = 155;
constexpr int ID_TOG_LID_BYPASS     = 156;
constexpr int ID_TOG_AUTOCONNECT    = 157;
constexpr int ID_TOG_AUTORECONNECT  = 158;
constexpr int ID_TOG_ALLOW_REMOTE   = 159;

constexpr int ID_DROP_ZONE          = 170;
constexpr int ID_BTN_SENDFILES      = 171;
constexpr int ID_BTN_SENDFOLDERS    = 172;
constexpr int ID_BTN_OPENDL         = 173;
constexpr int ID_BTN_CANCELFILE     = 174;
constexpr int ID_BTN_CLEAR_HIST     = 175;
constexpr int ID_BTN_HIST_EXPL_BASE = 180; // 180..199

constexpr int ID_SEG_THEME          = 200; // 0=System,1=Dark,2=Light via dropdown or segmented -> let's use dropdown ID_DROP_THEME
constexpr int ID_DROP_THEME         = 201;
constexpr int ID_DROP_LANG          = 202;
constexpr int ID_TOG_AUTOSTART      = 203;
constexpr int ID_TOG_AUTOUPDATE     = 204;
constexpr int ID_BTN_UPDATE         = 205;
constexpr int ID_TOG_ENCRYPT        = 206;
constexpr int ID_TOG_AUDIOCOMP      = 207;
constexpr int ID_TOG_AUTOBAT        = 208;
constexpr int ID_HOTKEY_ROW_BASE    = 210; // 210..212
constexpr int ID_BTN_HK_RESET       = 213;

constexpr int ID_BTN_OPEN_LOGDIR    = 220;
constexpr int ID_BTN_OPEN_LOG       = 221;
constexpr int ID_BTN_COPY_LOG       = 222;
constexpr int ID_BTN_FIREWALL       = 223;
constexpr int ID_BTN_DIAG_ZIP       = 224;

constexpr int ID_MODAL_BACKDROP     = 300;
constexpr int ID_MODAL_CLOSE        = 301;
constexpr int ID_MODAL_CLEAR_ALL    = 302;
constexpr int ID_MODAL_WOL_BASE     = 310; // 310..339
constexpr int ID_MODAL_DEL_BASE     = 350; // 350..379
constexpr int ID_BTN_SIDEBAR_UPDATE = 380;
constexpr int ID_UPD_MODAL_BACKDROP = 381;
constexpr int ID_UPD_MODAL_CLOSE    = 382;
constexpr int ID_UPD_MODAL_INSTALL  = 383;
constexpr int ID_UPD_MODAL_LATER    = 384;
constexpr int ID_UPD_MODAL_SKIP     = 385;
constexpr int ID_UPD_MODAL_GITHUB   = 386;

// PIN prompt Win32 dialog controls
constexpr int IDC_PIN_INFO          = 501;
constexpr int IDC_PIN_STATUS        = 502;
constexpr int IDC_PIN_EDIT          = 503;

// Tray menu IDs
constexpr int IDM_SHOW              = 2001;
constexpr int IDM_TOGGLE            = 2002;
constexpr int IDM_EXIT              = 2003;
constexpr int IDM_CHECK_UPDATE      = 2004;
constexpr int IDM_OPEN_LOG          = 2005;
constexpr int IDM_OPEN_LOGDIR       = 2006;
constexpr int IDM_PROFILE_BASE      = 2010; // 2011..2013

constexpr float kDefaultWinW = 940.0f;
constexpr float kDefaultWinH = 650.0f;
constexpr float kMinWinW     = 780.0f;
constexpr float kMinWinH     = 520.0f;
constexpr int   kPinBaseW    = 430;
constexpr int   kPinBaseH    = 244;

constexpr DWORD kReconnectBackoffsMs[] = { 2000, 5000, 10000, 20000 };

struct UpdateCheckResult {
    s2p::UpdateReleaseInfo info;
    bool userInitiated = false;
};

struct UpdateDownloadResult {
    bool ok = false;
    std::wstring error;
};

struct RemoteConnectRequestMsg {
    std::string pcIp;
    std::wstring pcName;
};

struct HudControlMsg {
    s2p::CodecType codec = s2p::CodecType::H264;
    uint32_t targetFps = 0;
    uint8_t profileId = 0;
    uint8_t audioControl = 0;
    uint8_t dimControl = 0;
};

struct SenderPinRequest {
    std::wstring pcName;
    std::string pcIp;
    s2p::AppVersionTuple pcVersion{};
    uint8_t remainingAttempts = 3;
    std::wstring message;
    std::string outPin;
    bool submitted = false;
    bool done = false;
    bool canceled = false;
    std::mutex mtx;
    std::condition_variable cv;
};

s2p::SenderEngine* g_engine = nullptr;
HWND g_hwnd = nullptr;
HWND g_pinPromptWnd = nullptr;
HFONT g_pinFont = nullptr;
HFONT g_pinBigFont = nullptr;
UINT g_pinDpi = 96;
s2p::ui::ThemePalette g_pinTheme;

s2p::d2d::D2DWindowSurface g_surface;
s2p::d2d::D2DUiContext g_ui;

int g_activeTab = 0; // 0=Dashboard, 1=Monitore, 2=Transfer, 3=Settings, 4=Diagnostics
int g_themeMode = 0; // 0=System, 1=Dark, 2=Light
int g_langMode = 0;  // 0=Auto, 1=DE, 2=EN
s2p::DesktopProfileId g_activeProfile = s2p::DesktopProfileId::Custom;

bool g_streamAdvanced = false;
int g_modeIdx = 0;  // 0=ExtendAll, 1=ExtendPrimary, 2=ExtendSecondary, 3=MirrorPrimary
int g_codecIdx = 0; // 0=H264, 1=HEVC, 2=DeltaLossless, 3=HEVC10
int g_brIdx = s2p::kDefaultBitratePresetIdx;
int g_fpsIdx = s2p::kDefaultFpsPresetIdx;

bool g_kvmEnabled = true;
bool g_clipboardEnabled = true;
bool g_audioEnabled = true;
bool g_dimSurface = false;
bool g_lidBypass = true;
bool g_autoConnect = true;
bool g_autoReconnect = true;
bool g_allowRemote = true;
bool g_autoUpdate = true;
bool g_autostart = false;
bool g_encryptionEnabled = true;
bool g_audioCompression = true;
bool g_autoBatteryProfile = true;
s2p::BatteryProfileSwitcher g_batterySwitcher;

std::wstring g_ipText;
int g_selectedPeerIdx = -1;
std::vector<s2p::DiscoveredPeer> g_peers;
bool g_scanning = false;

s2p::SenderHotkeys g_hotkeys{};
int g_recordingHotkeyIdx = -1; // -1 none, 0..2 slot
bool g_trustedModalOpen = false;
std::vector<s2p::TrustedDeviceEntry> g_trustedPcsCache;

// Dropdown anchor rectangles recorded during render
D2D1_RECT_F g_rcDropPeers{};
D2D1_RECT_F g_rcDropCodec{};
D2D1_RECT_F g_rcDropBitrate{};
D2D1_RECT_F g_rcDropFps{};
D2D1_RECT_F g_rcDropTheme{};
D2D1_RECT_F g_rcDropLang{};

// Sparklines history
std::vector<float> g_histFps(36, 0.0f);
std::vector<float> g_histMbps(36, 0.0f);
std::vector<float> g_histEncMs(36, 0.0f);
std::vector<float> g_histJitterMs(36, 0.0f);
uint64_t g_lastSparkSampleMs = 0;

// Toast
std::wstring g_toastMsg;
uint64_t g_toastUntilMs = 0;
bool g_toastError = false;

// Tray + async state
NOTIFYICONDATAW g_nid{};
bool g_trayIconAdded = false;
int g_trayRetryCount = 0;
std::wstring g_lastTrayTip;
UINT g_wmShowExisting = 0;
UINT g_wmTaskbarCreated = 0;

std::thread g_scanThread;
std::thread g_connectThread;
std::thread g_updateThread;
std::atomic<bool> g_closing{false};
std::atomic<bool> g_connectBusy{false};
std::atomic<bool> g_connectThreadRunning{false};
std::atomic<bool> g_updateBusy{false};
bool g_updateModalOpen = false;
bool g_updateInstalling = false;
std::wstring g_updateModalError;
std::wstring g_skippedUpdateTag;
std::wstring g_dismissedUpdateTag;
int g_updateRetryCount = 0;
uint64_t g_nextPeriodicUpdateMs = 0;
s2p::UpdateReleaseInfo g_pendingUpdate{};

std::mutex g_pinReqMutex;
std::shared_ptr<SenderPinRequest> g_activePinReq;
std::shared_ptr<SenderPinRequest> g_uiPinReq;

// Auto-connect / Reconnect
bool g_initialAutoConnectHandled = false;
bool g_userManualAction = false;
bool g_userManualDisconnect = false;
bool g_wasConnected = false;
bool g_reconnectArmed = false;
int g_reconnectStep = 0;
uint64_t g_nextReconnectTick = 0;
bool g_versionMismatchPrompted = false;

// Power & Dim
s2p::LidCloseGuard g_lidGuard;
s2p::SurfaceDimOverlay g_dimOverlay;
bool g_dimSuppressAuto = false;
bool g_dimAttempted = false;

int DpiScale(int px96, UINT dpi) {
    return MulDiv(px96, static_cast<int>(dpi), 96);
}

UINT GetWindowDpiSafe(HWND hwnd) {
    if (hwnd) {
        UINT d = GetDpiForWindow(hwnd);
        if (d >= 72) return d;
    }
    return 96;
}

bool ResolveDarkTheme() {
    if (g_themeMode == 1) return true;
    if (g_themeMode == 2) return false;
    return s2p::ui::IsSystemDarkMode();
}

std::wstring GetIniPath() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(buf) + L"\\Screen2PC" : L".";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\sender.ini";
}

void SaveSetting(const wchar_t* key, int val) {
    WritePrivateProfileStringW(L"Sender", key, std::to_wstring(val).c_str(), GetIniPath().c_str());
}

int LoadSetting(const wchar_t* key, int defVal) {
    return GetPrivateProfileIntW(L"Sender", key, defVal, GetIniPath().c_str());
}

void SaveSettingStr(const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(L"Sender", key, val.c_str(), GetIniPath().c_str());
}

std::wstring LoadSettingStr(const wchar_t* key, const wchar_t* defVal = L"") {
    wchar_t buf[256]{};
    GetPrivateProfileStringW(L"Sender", key, defVal, buf, _countof(buf), GetIniPath().c_str());
    return std::wstring(buf);
}

void SaveLastIp(const std::wstring& ip) {
    WritePrivateProfileStringW(L"Sender", L"LastIp", ip.c_str(), GetIniPath().c_str());
}

std::wstring LoadLastIp() {
    wchar_t buf[128]{};
    GetPrivateProfileStringW(L"Sender", L"LastIp", L"", buf, _countof(buf), GetIniPath().c_str());
    return std::wstring(buf);
}

std::wstring TrimWide(const std::wstring& s) {
    size_t a = 0;
    while (a < s.size() && std::iswspace(s[a])) ++a;
    size_t b = s.size();
    while (b > a && std::iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

void ShowToast(const std::wstring& msg, bool isError = false, uint64_t durationMs = 3400) {
    g_toastMsg = msg;
    g_toastError = isError;
    g_toastUntilMs = GetTickCount64() + durationMs;
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void PushSample(std::vector<float>& vec, float val) {
    if (vec.empty()) return;
    for (size_t i = 1; i < vec.size(); ++i) {
        vec[i - 1] = vec[i];
    }
    vec.back() = val;
}

std::wstring FormatBytesHuman(uint64_t bytes) {
    std::wostringstream ss;
    ss << std::fixed;
    if (bytes >= (1024ULL * 1024ULL * 1024ULL)) {
        ss << std::setprecision(2) << (static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0)) << L" GB";
    } else if (bytes >= (1024ULL * 1024ULL)) {
        ss << std::setprecision(1) << (static_cast<double>(bytes) / (1024.0 * 1024.0)) << L" MB";
    } else if (bytes >= 1024ULL) {
        ss << std::setprecision(0) << (static_cast<double>(bytes) / 1024.0) << L" KB";
    } else {
        ss << bytes << L" B";
    }
    return ss.str();
}

s2p::CodecType CodecFromIdx(int idx) {
    if (idx == 1) return s2p::CodecType::H264;
    if (idx == 2) return s2p::CodecType::HEVC;
    if (idx == 3) return s2p::CodecType::DeltaLossless;
    if (idx == 4) return s2p::CodecType::HEVC10;
    return s2p::CodecType::Auto;
}

int IdxFromCodec(s2p::CodecType c) {
    if (c == s2p::CodecType::H264) return 1;
    if (c == s2p::CodecType::HEVC) return 2;
    if (c == s2p::CodecType::DeltaLossless) return 3;
    if (c == s2p::CodecType::HEVC10) return 4;
    return 0;
}

void ReadStreamSettings(s2p::CodecType& outCodec, uint32_t& outBitrateMbps, uint32_t& outTargetFps) {
    outCodec = CodecFromIdx(g_codecIdx);
    if (!g_streamAdvanced) {
        outBitrateMbps = s2p::kBitrateAutoMbps;
        outTargetFps = 0;
    } else {
        outBitrateMbps = s2p::BitrateFromPresetIndex(g_brIdx);
        outTargetFps = s2p::FpsFromPresetIndex(g_fpsIdx);
    }
}

void ApplyLiveStreamReconfigureIfConnected() {
    s2p::CodecType codec{};
    uint32_t mbps = 0, fps = 0;
    ReadStreamSettings(codec, mbps, fps);

    SaveSetting(L"StreamAdvanced", g_streamAdvanced ? 1 : 0);
    SaveSetting(L"CodecIdx", g_codecIdx);
    if (g_streamAdvanced) {
        SaveSetting(L"BitrateMbps", static_cast<int>(mbps));
        SaveSetting(L"BitrateIdx", g_brIdx);
        SaveSetting(L"FpsSetting", static_cast<int>(fps));
        SaveSetting(L"FpsIdx", g_fpsIdx);
    }

    if (g_engine && g_engine->IsConnected() && !g_engine->IsDisconnecting()) {
        g_engine->ReconfigureStream(codec, mbps, fps);
    }
}

void SyncSurfacePowerAndDim(const s2p::SenderStatus& st) {
    const std::wstring iniPath = GetIniPath();
    const bool extActive = st.connected && st.usingExternalDisplays && !g_closing.load();

    if (extActive && g_lidBypass) {
        g_lidGuard.Engage(iniPath);
    } else if (g_lidGuard.IsEngaged()) {
        g_lidGuard.Restore(iniPath);
    }

    if (extActive && g_dimSurface && !g_dimSuppressAuto) {
        if (!g_dimOverlay.IsVisible() && !g_dimAttempted && g_engine) {
            g_dimAttempted = true;
            auto vRects = g_engine->GetActiveVirtualOutputRects();
            g_dimOverlay.Show(vRects, []() {
                if (!g_closing.load() && g_hwnd) {
                    PostMessageW(g_hwnd, WM_APP_DIM_DISMISSED, 0, 0);
                }
            });
        }
    } else {
        if (g_dimOverlay.IsVisible()) {
            g_dimOverlay.Hide(false);
        }
        if (!extActive) {
            g_dimSuppressAuto = false;
            g_dimAttempted = false;
        }
    }
}

void ApplySenderHotkeys(HWND hwnd) {
    if (!hwnd) return;
    UnregisterHotKey(hwnd, HOTKEY_ID_KVM);
    UnregisterHotKey(hwnd, HOTKEY_ID_CONNECT);
    UnregisterHotKey(hwnd, HOTKEY_ID_DIM);

    std::vector<s2p::HotkeyBinding> list = {
        g_hotkeys.toggleKvm, g_hotkeys.toggleConnect, g_hotkeys.toggleDim
    };
    auto conflicts = s2p::FindHotkeyConflicts(list);
    if (g_hotkeys.toggleKvm.IsValid() && !conflicts[0]) {
        RegisterHotKey(hwnd, HOTKEY_ID_KVM, g_hotkeys.toggleKvm.modifiers | MOD_NOREPEAT, g_hotkeys.toggleKvm.vk);
    }
    if (g_hotkeys.toggleConnect.IsValid() && !conflicts[1]) {
        RegisterHotKey(hwnd, HOTKEY_ID_CONNECT, g_hotkeys.toggleConnect.modifiers | MOD_NOREPEAT, g_hotkeys.toggleConnect.vk);
    }
    if (g_hotkeys.toggleDim.IsValid() && !conflicts[2]) {
        RegisterHotKey(hwnd, HOTKEY_ID_DIM, g_hotkeys.toggleDim.modifiers | MOD_NOREPEAT, g_hotkeys.toggleDim.vk);
    }
}

void EnsureSenderRemoteFirewallRuleAsync() {
    static std::atomic<bool> s_fwInFlight{false};
    if (s_fwInFlight.exchange(true)) return;
    std::thread([]() {
        auto runHidden = [](const std::wstring& cmdLine) -> DWORD {
            std::vector<wchar_t> buf(cmdLine.begin(), cmdLine.end());
            buf.push_back(L'\0');
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE,
                                CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                return 1;
            }
            WaitForSingleObject(pi.hProcess, 5000);
            DWORD code = 1;
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
            return code;
        };

        if (runHidden(L"netsh.exe advfirewall firewall show rule name=\"Screen2PC Sender Remote\"") != 0) {
            runHidden(L"netsh.exe advfirewall firewall add rule name=\"Screen2PC Sender Remote\" dir=in action=allow protocol=UDP localport=" +
                      std::to_wstring(s2p::kPortRemoteConnect));
        }
        s_fwInFlight.store(false);
    }).detach();
}

void RunDriverScript(HWND hwnd, bool install) {
    wchar_t exePath[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    std::wstring dir(exePath);
    size_t pos = dir.find_last_of(L"\\/");
    if (pos != std::wstring::npos) dir = dir.substr(0, pos);

    const wchar_t* name = install ? L"install_driver.ps1" : L"uninstall_driver.ps1";
    std::wstring script = dir + L"\\" + name;
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        script = dir + L"\\..\\..\\scripts\\" + name;
    }
    if (GetFileAttributesW(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        ShowToast(Tr(L"Treiber-Skript nicht gefunden", L"Driver script not found"), true);
        return;
    }
    std::wstring params = L"-NoProfile -ExecutionPolicy Bypass -File \"" + script + L"\"";
    HINSTANCE res = ShellExecuteW(hwnd, L"runas", L"powershell.exe", params.c_str(), dir.c_str(), SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) > 32) {
        ShowToast(install ? Tr(L"Treiber-Installation gestartet...", L"Driver installation started...")
                          : Tr(L"Treiber-Entfernung gestartet...", L"Driver removal started..."));
    }
}

bool AddTrayIcon(HWND hwnd) {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = s2p::LoadAppSmallIcon(GetModuleHandleW(nullptr));
    wcscpy_s(g_nid.szTip, L"Screen2PC Sender (Laptop)");
    if (g_trayIconAdded && Shell_NotifyIconW(NIM_MODIFY, &g_nid)) {
        return true;
    }
    g_trayIconAdded = (Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE);
    return g_trayIconAdded;
}

void ShowMainWindow(HWND hwnd, bool flashIfBackground = false);

void StartAsyncUpdateCheck(bool userInitiated) {
    if (g_closing.load() || g_updateBusy.exchange(true)) return;
    if (userInitiated && g_hwnd) KillTimer(g_hwnd, TIMER_UPDATE_CHECK);
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    if (g_updateThread.joinable()) g_updateThread.join();
    g_updateThread = std::thread([userInitiated]() {
        auto* res = new UpdateCheckResult{};
        res->info = s2p::CheckForGitHubUpdate();
        res->userInitiated = userInitiated;
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_UPDATE_CHECK_DONE, 0, reinterpret_cast<LPARAM>(res));
        } else {
            delete res;
            g_updateBusy = false;
        }
    });
}

std::wstring FormatUpdateSizeMb(uint64_t bytes) {
    if (bytes == 0) return L"";
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    wchar_t buf[32]{};
    swprintf_s(buf, L"%.1f MB", mb);
    return std::wstring(buf);
}

void OpenUpdateModal(HWND hwnd, const s2p::UpdateReleaseInfo& info, bool bringToFront) {
    if (!info.valid || !info.updateAvailable || g_closing.load()) return;
    g_pendingUpdate = info;
    g_updateModalError.clear();
    g_trustedModalOpen = false;
    g_updateModalOpen = true;
    g_ui.CloseDropdown();
    if (bringToFront && hwnd) {
        ShowMainWindow(hwnd, true);
    }
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
}

void BeginUpdateInstall(HWND hwnd) {
    if (!g_pendingUpdate.valid || !g_pendingUpdate.updateAvailable || g_closing.load()) return;
    if (g_updateInstalling || g_updateBusy.exchange(true)) return;
    g_updateInstalling = true;
    g_updateModalError.clear();
    g_updateModalOpen = true;
    if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);

    if (g_updateThread.joinable()) g_updateThread.join();
    s2p::UpdateReleaseInfo copyInfo = g_pendingUpdate;
    g_updateThread = std::thread([copyInfo]() {
        auto* dlRes = new UpdateDownloadResult{};
        dlRes->ok = s2p::DownloadAndLaunchSelfUpdate(copyInfo, false, true, dlRes->error);
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_UPDATE_DL_DONE, 0, reinterpret_cast<LPARAM>(dlRes));
        } else {
            delete dlRes;
            g_updateBusy = false;
        }
    });
}

std::vector<std::wstring> PickFilesDialog(HWND owner) {
    std::vector<wchar_t> buf(32768, L'\0');
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = L"Alle Dateien (*.*)\0*.*\0\0";
    ofn.lpstrFile = buf.data();
    ofn.nMaxFile = static_cast<DWORD>(buf.size());
    ofn.lpstrTitle = Tr(L"Dateien an PC senden", L"Send files to PC");
    ofn.Flags = OFN_EXPLORER | OFN_ALLOWMULTISELECT | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    std::vector<std::wstring> out;
    if (!GetOpenFileNameW(&ofn)) return out;

    const wchar_t* p = buf.data();
    std::wstring first = p;
    p += first.size() + 1;
    if (*p == L'\0') {
        out.push_back(first);
    } else {
        while (*p != L'\0') {
            std::wstring name = p;
            out.push_back(first + L"\\" + name);
            p += name.size() + 1;
        }
    }
    return out;
}

std::vector<std::wstring> PickFoldersDialog(HWND owner) {
    std::vector<std::wstring> out;
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (FAILED(hr) || !dlg) return out;

    DWORD opts = 0;
    if (SUCCEEDED(dlg->GetOptions(&opts))) {
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_ALLOWMULTISELECT | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
    }
    dlg->SetTitle(Tr(L"Ordner (inkl. Unterordner) an PC senden", L"Send folders (incl. subfolders) to PC"));
    if (SUCCEEDED(dlg->Show(owner))) {
        IShellItemArray* items = nullptr;
        if (SUCCEEDED(dlg->GetResults(&items)) && items) {
            DWORD count = 0;
            items->GetCount(&count);
            for (DWORD i = 0; i < count; ++i) {
                IShellItem* item = nullptr;
                if (SUCCEEDED(items->GetItemAt(i, &item)) && item) {
                    PWSTR path = nullptr;
                    if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                        out.emplace_back(path);
                        CoTaskMemFree(path);
                    }
                    item->Release();
                }
            }
            items->Release();
        }
    }
    dlg->Release();
    return out;
}

bool PrepareConnectThreadNonBlocking() {
    if (g_connectThreadRunning.load()) return false;
    if (g_connectThread.joinable()) g_connectThread.join();
    return true;
}

void StartConnectAttempt(const std::wstring& targetIpW, bool manualAction) {
    if (!g_engine || !g_hwnd || g_closing.load() || g_engine->IsDisconnecting()) return;
    if (g_connectBusy.exchange(true)) return;
    if (!PrepareConnectThreadNonBlocking()) {
        g_connectBusy = false;
        return;
    }

    std::wstring ipW = TrimWide(targetIpW);
    if (ipW.empty()) {
        g_connectBusy = false;
        if (manualAction) {
            ShowToast(Tr(L"Bitte PC auswählen oder IP-Adresse eingeben", L"Select a PC or enter an IP address"), true);
        }
        return;
    }

    if (manualAction) {
        SaveLastIp(ipW);
        g_userManualAction = true;
        g_userManualDisconnect = false;
        g_reconnectArmed = false;
        g_reconnectStep = 0;
    }

    s2p::SenderConfig cfg;
    cfg.targetIp = s2p::WideToUtf8(ipW);
    if (g_modeIdx == 1) cfg.mode = s2p::DisplayMode::ExtendPrimary;
    else if (g_modeIdx == 2) cfg.mode = s2p::DisplayMode::ExtendSecondary;
    else if (g_modeIdx == 3) cfg.mode = s2p::DisplayMode::MirrorPrimary;
    else cfg.mode = s2p::DisplayMode::ExtendAll;

    ReadStreamSettings(cfg.codec, cfg.bitrateMbps, cfg.targetFps);
    cfg.encryptionEnabled = g_encryptionEnabled;
    cfg.audioCompression = g_audioCompression;

    SaveSetting(L"ModeIdx", g_modeIdx);
    SaveSetting(L"StreamAdvanced", g_streamAdvanced ? 1 : 0);
    SaveSetting(L"CodecIdx", g_codecIdx);
    if (g_streamAdvanced) {
        SaveSetting(L"BitrateMbps", static_cast<int>(cfg.bitrateMbps));
        SaveSetting(L"BitrateIdx", g_brIdx);
        SaveSetting(L"FpsSetting", static_cast<int>(cfg.targetFps));
        SaveSetting(L"FpsIdx", g_fpsIdx);
    }

    g_versionMismatchPrompted = false;
    InvalidateRect(g_hwnd, nullptr, FALSE);

    g_connectThreadRunning = true;
    g_connectThread = std::thread([cfg]() {
        struct ExitGuard {
            ~ExitGuard() { g_connectThreadRunning = false; }
        } guard;
        if (g_engine && !g_closing.load()) {
            g_engine->Connect(cfg);
        }
        g_connectBusy = false;
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_CONNECT_DONE, 0, 0);
        }
    });
}

void SwitchDisplayModeWhileConnected() {
    if (!g_engine || !g_engine->IsConnected() || g_engine->IsDisconnecting() || g_closing.load()) return;
    std::wstring ipW = TrimWide(g_ipText);
    if (ipW.empty()) {
        ipW = s2p::Utf8ToWide(g_engine->GetStatus().peerIp);
    }
    if (ipW.empty()) return;

    if (g_connectBusy.exchange(true)) return;
    if (!PrepareConnectThreadNonBlocking()) {
        g_connectBusy = false;
        return;
    }

    g_userManualDisconnect = false;
    g_reconnectArmed = false;

    s2p::SenderConfig cfg;
    cfg.targetIp = s2p::WideToUtf8(ipW);
    if (g_modeIdx == 1) cfg.mode = s2p::DisplayMode::ExtendPrimary;
    else if (g_modeIdx == 2) cfg.mode = s2p::DisplayMode::ExtendSecondary;
    else if (g_modeIdx == 3) cfg.mode = s2p::DisplayMode::MirrorPrimary;
    else cfg.mode = s2p::DisplayMode::ExtendAll;
    ReadStreamSettings(cfg.codec, cfg.bitrateMbps, cfg.targetFps);
    cfg.encryptionEnabled = g_encryptionEnabled;
    cfg.audioCompression = g_audioCompression;

    InvalidateRect(g_hwnd, nullptr, FALSE);

    g_connectThreadRunning = true;
    g_connectThread = std::thread([cfg]() {
        struct ExitGuard {
            ~ExitGuard() { g_connectThreadRunning = false; }
        } guard;
        if (g_engine && !g_closing.load()) {
            // SwitchDisplayMode preserves active virtual displays across the session transition
            // so a lid-closed laptop never drops to 0 displays or triggers lid-close sleep.
            g_engine->SwitchDisplayMode(cfg);
        }
        g_connectBusy = false;
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_CONNECT_DONE, 0, 0);
        }
    });
}

void StartAsyncDiscovery() {
    if (g_scanning || g_closing.load()) return;
    g_scanning = true;
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

    if (g_scanThread.joinable()) g_scanThread.join();
    g_scanThread = std::thread([]() {
        auto* found = new std::vector<s2p::DiscoveredPeer>(s2p::SenderEngine::DiscoverPeers(800));
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_DISCOVERY_DONE, 0, reinterpret_cast<LPARAM>(found));
        } else {
            delete found;
            g_scanning = false;
        }
    });
}

void OnToggleConnect() {
    if (!g_engine || !g_hwnd) return;
    if (g_reconnectArmed && !g_engine->IsConnected() && !g_connectBusy.load()) {
        g_reconnectArmed = false;
        g_userManualDisconnect = true;
        InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    if (g_engine->IsDisconnecting()) return;
    if (g_connectBusy.exchange(true)) return;
    if (g_engine->IsConnected()) {
        if (!PrepareConnectThreadNonBlocking()) {
            g_connectBusy = false;
            return;
        }
        g_userManualAction = true;
        g_userManualDisconnect = true;
        g_reconnectArmed = false;
        g_dimOverlay.Hide(false);
        g_lidGuard.Restore(GetIniPath());
        InvalidateRect(g_hwnd, nullptr, FALSE);

        g_engine->SignalStop();
        g_connectThreadRunning = true;
        g_connectThread = std::thread([]() {
            struct ExitGuard {
                ~ExitGuard() { g_connectThreadRunning = false; }
            } guard;
            if (g_engine && !g_closing.load()) {
                g_engine->Disconnect();
            }
            g_connectBusy = false;
            if (!g_closing.load() && g_hwnd) {
                PostMessageW(g_hwnd, WM_CONNECT_DONE, 0, 0);
            }
        });
        return;
    }

    g_connectBusy = false;
    StartConnectAttempt(g_ipText, true);
}

void ApplyDesktopProfileUi(s2p::DesktopProfileId id) {
    g_activeProfile = id;
    SaveSetting(L"ActiveProfile", static_cast<int>(id));
    if (id == s2p::DesktopProfileId::Custom) {
        if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
        return;
    }
    const auto spec = s2p::GetDesktopProfileSpec(id);
    g_codecIdx = IdxFromCodec(spec.codec);
    g_streamAdvanced = spec.streamAdvanced;
    g_brIdx = s2p::FindBitratePresetIndex(spec.bitrateMbps);
    g_fpsIdx = s2p::FindFpsPresetIndex(spec.targetFps);
    g_kvmEnabled = spec.kvmEnabled;
    g_audioEnabled = spec.audioEnabled;
    g_dimSurface = spec.dimLaptop;
    g_dimSuppressAuto = false;

    SaveSetting(L"CodecIdx", g_codecIdx);
    SaveSetting(L"StreamAdvanced", g_streamAdvanced ? 1 : 0);
    SaveSetting(L"BitrateMbps", static_cast<int>(spec.bitrateMbps));
    SaveSetting(L"BitrateIdx", g_brIdx);
    SaveSetting(L"FpsSetting", static_cast<int>(spec.targetFps));
    SaveSetting(L"FpsIdx", g_fpsIdx);
    SaveSetting(L"KvmEnabled", g_kvmEnabled ? 1 : 0);
    SaveSetting(L"AudioEnabled", g_audioEnabled ? 1 : 0);
    SaveSetting(L"DimSurfaceOnExternal", g_dimSurface ? 1 : 0);

    if (g_engine) {
        g_engine->SetKvmEnabled(g_kvmEnabled);
        g_engine->SetAudioEnabled(g_audioEnabled);
        if (spec.displayModeOverride >= 0 && g_modeIdx != spec.displayModeOverride) {
            g_modeIdx = spec.displayModeOverride;
            SaveSetting(L"ModeIdx", g_modeIdx);
            if (g_engine->IsConnected()) {
                SwitchDisplayModeWhileConnected();
            }
        } else {
            ApplyLiveStreamReconfigureIfConnected();
        }
        SyncSurfacePowerAndDim(g_engine->GetStatus());
    }
    ShowToast(std::wstring(Tr(L"Profil aktiviert: ", L"Profile active: ")) +
              s2p::DesktopProfileShortLabel(id, s2p::lang::IsEnglish()));
}

s2p::BatteryProfileSnapshot BuildCurrentBatterySnapshot() {
    s2p::BatteryProfileSnapshot snap{};
    snap.profileId = static_cast<uint8_t>(g_activeProfile);
    s2p::CodecType c{};
    uint32_t br = 0, fps = 0;
    ReadStreamSettings(c, br, fps);
    snap.codec = static_cast<uint8_t>(c);
    snap.bitrateMbps = br;
    snap.targetFps = fps;
    snap.streamAdvanced = g_streamAdvanced;
    snap.displayMode = static_cast<uint8_t>(std::clamp(g_modeIdx, 0, 3));
    snap.audioEnabled = g_audioEnabled;
    snap.dimLaptop = g_dimSurface;
    return snap;
}

void ApplyBatteryAcRestoreUi(const s2p::BatteryProfileSnapshot& snap) {
    g_activeProfile = static_cast<s2p::DesktopProfileId>(std::clamp<int>(snap.profileId, 0, 3));
    g_codecIdx = IdxFromCodec(static_cast<s2p::CodecType>(snap.codec));
    g_streamAdvanced = snap.streamAdvanced;
    g_brIdx = s2p::FindBitratePresetIndex(snap.bitrateMbps);
    g_fpsIdx = s2p::FindFpsPresetIndex(snap.targetFps);
    g_audioEnabled = snap.audioEnabled;
    g_dimSurface = snap.dimLaptop;
    g_dimSuppressAuto = false;

    SaveSetting(L"ActiveProfile", static_cast<int>(g_activeProfile));
    SaveSetting(L"CodecIdx", g_codecIdx);
    SaveSetting(L"StreamAdvanced", g_streamAdvanced ? 1 : 0);
    SaveSetting(L"BitrateMbps", static_cast<int>(snap.bitrateMbps));
    SaveSetting(L"BitrateIdx", g_brIdx);
    SaveSetting(L"FpsSetting", static_cast<int>(snap.targetFps));
    SaveSetting(L"FpsIdx", g_fpsIdx);
    SaveSetting(L"AudioEnabled", g_audioEnabled ? 1 : 0);
    SaveSetting(L"DimSurfaceOnExternal", g_dimSurface ? 1 : 0);

    const int prevMode = std::clamp<int>(snap.displayMode, 0, 3);
    if (g_engine) {
        g_engine->SetAudioEnabled(g_audioEnabled);
        if (g_modeIdx != prevMode) {
            g_modeIdx = prevMode;
            SaveSetting(L"ModeIdx", g_modeIdx);
            if (g_engine->IsConnected()) {
                SwitchDisplayModeWhileConnected();
            }
        } else {
            ApplyLiveStreamReconfigureIfConnected();
        }
        SyncSurfacePowerAndDim(g_engine->GetStatus());
    } else {
        g_modeIdx = prevMode;
        SaveSetting(L"ModeIdx", g_modeIdx);
    }
    ShowToast(Tr(L"Netzteil erkannt: Vorheriges Profil wiederhergestellt",
                 L"AC power detected: Previous profile restored"));
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void CheckBatteryProfileSwitch(HWND hwnd) {
    if (g_closing.load()) return;
    const bool onBattery = s2p::QuerySystemOnBattery();
    const s2p::BatteryProfileSnapshot current = BuildCurrentBatterySnapshot();
    s2p::BatteryProfileSnapshot restore{};
    const auto action = g_batterySwitcher.Evaluate(g_autoBatteryProfile, onBattery, current, restore);
    if (action == s2p::BatterySwitchAction::EnterBatteryProfile) {
        ApplyDesktopProfileUi(s2p::DesktopProfileId::BatteryMobile);
        ShowToast(Tr(L"Akkubetrieb erkannt: Profil Akku/Mobil aktiviert",
                     L"Battery power detected: Battery/Mobile profile active"));
        if (hwnd) InvalidateRect(hwnd, nullptr, FALSE);
    } else if (action == s2p::BatterySwitchAction::RestoreAcProfile) {
        ApplyBatteryAcRestoreUi(restore);
    }
}

void SendWolForCurrentOrFirstPc() {
    if (!g_engine) return;
    auto list = g_engine->GetTrustedPcs();
    const std::wstring wantIp = TrimWide(g_ipText);
    const s2p::TrustedDeviceEntry* chosen = nullptr;
    for (const auto& entry : list) {
        if (!wantIp.empty() && entry.lastIp == wantIp && !entry.macStr.empty()) {
            chosen = &entry;
            break;
        }
    }
    if (!chosen) {
        for (const auto& entry : list) {
            if (!entry.macStr.empty()) {
                chosen = &entry;
                break;
            }
        }
    }
    if (!chosen) {
        ShowToast(Tr(L"Keine gespeicherte MAC-Adresse für Wake-on-LAN gefunden", L"No saved MAC address found for Wake-on-LAN"), true);
        return;
    }
    if (g_engine->SendWakeOnLanToTrustedPc(*chosen)) {
        ShowToast(std::wstring(Tr(L"Wake-on-LAN Paket gesendet an ", L"Wake-on-LAN packet sent to ")) +
                  (chosen->name.empty() ? chosen->macStr : chosen->name));
    } else {
        ShowToast(Tr(L"Wake-on-LAN fehlgeschlagen", L"Wake-on-LAN failed"), true);
    }
}

void OpenTrustedModal() {
    if (g_engine) g_trustedPcsCache = g_engine->GetTrustedPcs();
    g_trustedModalOpen = true;
    g_ui.CloseDropdown();
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
}

void ShowMainWindow(HWND hwnd, bool flashIfBackground) {
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    ShowWindow(hwnd, SW_SHOW);
    if (flashIfBackground) {
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    } else {
        SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }
    if (!SetForegroundWindow(hwnd) && flashIfBackground) {
        FLASHWINFO fw{};
        fw.cbSize = sizeof(fw);
        fw.hwnd = hwnd;
        fw.dwFlags = FLASHW_TRAY | FLASHW_TIMERNOFG;
        fw.uCount = 3;
        FlashWindowEx(&fw);
    }
}

void ShowTrayMenu(HWND hwnd) {
    POINT pt{};
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, IDM_SHOW, Tr(L"Fenster öffnen", L"Open Window"));
    AppendMenuW(menu, MF_STRING, IDM_TOGGLE,
                (g_engine && g_engine->IsConnected()) ? Tr(L"Trennen", L"Disconnect") : Tr(L"Verbinden", L"Connect"));

    const bool en = s2p::lang::IsEnglish();
    HMENU profMenu = CreatePopupMenu();
    const s2p::DesktopProfileId profIds[3] = {
        s2p::DesktopProfileId::WorkText, s2p::DesktopProfileId::VideoCinema, s2p::DesktopProfileId::BatteryMobile
    };
    for (auto pid : profIds) {
        const UINT flags = MF_STRING | ((g_activeProfile == pid) ? MF_CHECKED : MF_UNCHECKED);
        AppendMenuW(profMenu, flags, static_cast<UINT_PTR>(IDM_PROFILE_BASE + static_cast<int>(pid)),
                    s2p::DesktopProfileShortLabel(pid, en));
    }
    AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(profMenu), Tr(L"Profil", L"Profile"));

    AppendMenuW(menu, MF_STRING, IDM_OPEN_LOG, Tr(L"Diagnose-Log öffnen", L"Open Diagnostic Log"));
    AppendMenuW(menu, MF_STRING, IDM_OPEN_LOGDIR, Tr(L"Log-Ordner öffnen", L"Open Log Folder"));
    const bool updAvail = g_pendingUpdate.valid && g_pendingUpdate.updateAvailable;
    const std::wstring updMenu = updAvail
        ? (Tr(L"Update verfügbar: v", L"Update available: v") + s2p::FormatAppVersion(g_pendingUpdate.version))
        : Tr(L"Nach Updates suchen", L"Check for Updates");
    AppendMenuW(menu, MF_STRING, IDM_CHECK_UPDATE, updMenu.c_str());
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, Tr(L"Beenden", L"Exit"));
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

// ============================================================================
// Modal deadlock-free PIN prompt window on Surface
// ============================================================================

void FinishUiPinPrompt(bool submit) {
    auto req = g_uiPinReq;
    if (!req) return;

    if (submit && g_pinPromptWnd && IsWindow(g_pinPromptWnd)) {
        wchar_t pinBuf[16]{};
        GetDlgItemTextW(g_pinPromptWnd, IDC_PIN_EDIT, pinBuf, _countof(pinBuf));
        std::string digits;
        for (int i = 0; pinBuf[i] != L'\0'; ++i) {
            if (pinBuf[i] >= L'0' && pinBuf[i] <= L'9') {
                digits.push_back(static_cast<char>(pinBuf[i]));
            }
        }
        if (digits.size() != 6) {
            SetDlgItemTextW(g_pinPromptWnd, IDC_PIN_STATUS, Tr(L"Bitte genau 6 Ziffern eingeben!", L"Please enter exactly 6 digits!"));
            MessageBeep(MB_ICONWARNING);
            SetFocus(GetDlgItem(g_pinPromptWnd, IDC_PIN_EDIT));
            return;
        }
        {
            std::lock_guard<std::mutex> lk(req->mtx);
            req->outPin = digits;
            req->submitted = true;
            req->done = true;
        }
        req->cv.notify_all();
    } else {
        {
            std::lock_guard<std::mutex> lk(req->mtx);
            if (!req->done) {
                req->canceled = true;
                req->done = true;
            }
        }
        req->cv.notify_all();
    }

    g_uiPinReq.reset();
    if (g_pinPromptWnd && IsWindow(g_pinPromptWnd)) {
        DestroyWindow(g_pinPromptWnd);
    }
}

void LayoutPinPromptControls(HWND hwnd, UINT dpi) {
    g_pinDpi = dpi;
    if (g_pinFont) DeleteObject(g_pinFont);
    if (g_pinBigFont) DeleteObject(g_pinBigFont);
    g_pinFont = CreateFontW(-DpiScale(14, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_pinBigFont = CreateFontW(-DpiScale(28, dpi), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    auto mv = [&](int id, int x, int y, int w, int h, HFONT font = nullptr) {
        HWND c = GetDlgItem(hwnd, id);
        if (!c) return;
        MoveWindow(c, DpiScale(x, dpi), DpiScale(y, dpi), DpiScale(w, dpi), DpiScale(h, dpi), TRUE);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : g_pinFont), TRUE);
    };

    mv(IDC_PIN_INFO,   16,  14, 398, 56);
    mv(IDC_PIN_STATUS, 16,  76, 398, 36);
    mv(IDC_PIN_EDIT,  115, 120, 200, 44, g_pinBigFont);
    mv(IDOK,           98, 184, 112, 34);
    mv(IDCANCEL,      220, 184, 112, 34);
}

LRESULT CALLBACK PinPromptWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        const bool dark = ResolveDarkTheme();
        g_pinTheme.Init(dark);
        auto addCtrl = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int id) -> HWND {
            return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                   0, 0, 10, 10, hwnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   GetModuleHandleW(nullptr), nullptr);
        };
        addCtrl(L"STATIC", L"", 0, IDC_PIN_INFO);
        addCtrl(L"STATIC", L"", 0, IDC_PIN_STATUS);
        HWND ed = addCtrl(L"EDIT", L"", WS_BORDER | ES_CENTER | ES_NUMBER | WS_TABSTOP, IDC_PIN_EDIT);
        SendMessageW(ed, EM_SETLIMITTEXT, 6, 0);
        addCtrl(L"BUTTON", Tr(L"Koppeln", L"Pair"), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK);
        addCtrl(L"BUTTON", Tr(L"Abbrechen", L"Cancel"), BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL);

        LayoutPinPromptControls(hwnd, GetWindowDpiSafe(hwnd));
        s2p::ui::ApplyWindowTheme(hwnd, dark);
        s2p::ui::ApplyChildTheme(ed, dark);
        if (g_uiPinReq) {
            std::wostringstream info;
            info << L"PC: " << g_uiPinReq->pcName << L" (" << s2p::Utf8ToWide(g_uiPinReq->pcIp) << L")\r\n";
            if (g_uiPinReq->pcVersion.major > 0 || g_uiPinReq->pcVersion.minor > 0) {
                info << L"Receiver: v" << s2p::FormatVersionTuple(g_uiPinReq->pcVersion) << L"\r\n";
            }
            info << Tr(L"Gib die 6-stellige PIN vom PC-Bildschirm ein:", L"Enter the 6-digit PIN from the PC screen:");
            SetDlgItemTextW(hwnd, IDC_PIN_INFO, info.str().c_str());

            std::wostringstream st;
            st << g_uiPinReq->message << Tr(L" (Verbleibende Versuche: ", L" (Remaining attempts: ")
               << static_cast<int>(g_uiPinReq->remainingAttempts) << L")";
            SetDlgItemTextW(hwnd, IDC_PIN_STATUS, st.str().c_str());
        }
        SetFocus(ed);
        return 0;
    }
    case WM_DPICHANGED: {
        RECT* suggested = reinterpret_cast<RECT*>(lp);
        if (suggested) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        LayoutPinPromptControls(hwnd, HIWORD(wp));
        return 0;
    }
    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        if (g_pinTheme.brushWindow) {
            FillRect(reinterpret_cast<HDC>(wp), &rc, g_pinTheme.brushWindow);
            return 1;
        }
        break;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORDLG:
        return s2p::ui::HandleCtlColor(msg, wp, g_pinTheme, false);
    case WM_COMMAND:
        if (LOWORD(wp) == IDOK) {
            FinishUiPinPrompt(true);
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            FinishUiPinPrompt(false);
            return 0;
        }
        break;
    case WM_CLOSE:
        FinishUiPinPrompt(false);
        return 0;
    case WM_DESTROY:
        if (g_uiPinReq) {
            auto req = g_uiPinReq;
            g_uiPinReq.reset();
            {
                std::lock_guard<std::mutex> lk(req->mtx);
                if (!req->done) {
                    req->canceled = true;
                    req->done = true;
                }
            }
            req->cv.notify_all();
        }
        if (g_hwnd && IsWindow(g_hwnd)) EnableWindow(g_hwnd, TRUE);
        if (g_pinFont) { DeleteObject(g_pinFont); g_pinFont = nullptr; }
        if (g_pinBigFont) { DeleteObject(g_pinBigFont); g_pinBigFont = nullptr; }
        g_pinTheme.Destroy();
        g_pinPromptWnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void OpenPinPromptWindow(HWND owner, const std::shared_ptr<SenderPinRequest>& req) {
    if (!req || g_closing.load()) return;
    if (g_pinPromptWnd && IsWindow(g_pinPromptWnd)) {
        DestroyWindow(g_pinPromptWnd);
        g_pinPromptWnd = nullptr;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PinPromptWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hIcon = s2p::LoadAppLargeIcon();
        wc.hIconSm = s2p::LoadAppSmallIcon();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = L"Screen2PCPinPromptWnd";
        RegisterClassExW(&wc);
        registered = true;
    }
    ShowMainWindow(owner);
    g_uiPinReq = req;
    const UINT dpi = GetWindowDpiSafe(owner);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    RECT wr{ 0, 0, DpiScale(kPinBaseW, dpi), DpiScale(kPinBaseH, dpi) };
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, dpi);
    RECT ownerRc{};
    GetWindowRect(owner, &ownerRc);
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    int x = ownerRc.left + ((ownerRc.right - ownerRc.left) - w) / 2;
    int y = ownerRc.top + ((ownerRc.bottom - ownerRc.top) - h) / 2;
    EnableWindow(owner, FALSE);
    g_pinPromptWnd = CreateWindowExW(
        0, L"Screen2PCPinPromptWnd", Tr(L"Screen2PC Kopplungs-PIN", L"Screen2PC Pairing PIN"),
        style, x, y, w, h, owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_pinPromptWnd) {
        ShowWindow(g_pinPromptWnd, SW_SHOW);
        UpdateWindow(g_pinPromptWnd);
        SetForegroundWindow(g_pinPromptWnd);
        SetFocus(GetDlgItem(g_pinPromptWnd, IDC_PIN_EDIT));
    } else {
        EnableWindow(owner, TRUE);
        FinishUiPinPrompt(false);
    }
}

void CancelActivePinPrompt() {
    if (g_pinPromptWnd && IsWindow(g_pinPromptWnd)) {
        DestroyWindow(g_pinPromptWnd);
        g_pinPromptWnd = nullptr;
    }
    std::shared_ptr<SenderPinRequest> req;
    {
        std::lock_guard<std::mutex> lk(g_pinReqMutex);
        req = g_activePinReq;
    }
    if (req) {
        {
            std::lock_guard<std::mutex> lk(req->mtx);
            req->canceled = true;
            req->done = true;
        }
        req->cv.notify_all();
    }
}

// ============================================================================
// Direct2D / Mica UI Rendering (5 Tabs)
// ============================================================================

std::vector<std::wstring> GetCodecOptions() {
    const bool en = s2p::lang::IsEnglish();
    return {
        en ? L"Auto-Hybrid (GPU <-> Lossless)" : L"Auto-Hybrid (GPU <-> Kristallklar)",
        en ? L"H.264 (AMF Direct)" : L"H.264 (AMF Direct)",
        en ? L"HEVC / H.265 (Crisp · Recommended)" : L"HEVC / H.265 (Scharf · Empfohlen)",
        en ? L"Delta Lossless (QOI · Crisp Text)" : L"Delta Lossless (QOI · Kristallklar)",
        en ? L"HEVC 10-Bit (P010 HDR)" : L"HEVC 10-Bit (P010 HDR)"
    };
}

std::vector<std::wstring> GetDisplayModeLabels() {
    return {
        Tr(L"Alle erweitern", L"Extend all"),
        Tr(L"Nur Monitor 1", L"Monitor 1 only"),
        Tr(L"Nur Monitor 2", L"Monitor 2 only"),
        Tr(L"Spiegeln", L"Mirror primary")
    };
}

void RenderSenderUi(HWND hwnd, HDC targetDc) {
    UINT dpi = GetWindowDpiSafe(hwnd);
    if (!g_surface.BeginPaint(hwnd, dpi)) return;
    g_ui.BeginFrame();

    auto* rt = g_surface.RenderTarget();
    const auto& pal = g_surface.Palette();
    const float vpW = g_surface.ViewportWidthDip();
    const float vpH = g_surface.ViewportHeightDip();
    const bool en = s2p::lang::IsEnglish();

    s2p::SenderStatus st{};
    if (g_engine) st = g_engine->GetStatus();

    const float sideW = 216.0f;

    // 1. Left Sidebar
    {
        D2D1_RECT_F sideRc{ 0.0f, 0.0f, sideW, vpH };
        rt->FillRectangle(sideRc, g_surface.Brush(pal.bgSidebar));
        rt->DrawLine(D2D1::Point2F(sideW, 0.0f), D2D1::Point2F(sideW, vpH), g_surface.Brush(pal.border), 1.0f);

        // Brand Header
        g_ui.DrawIcon(g_surface, s2p::d2d::IconKind::AppLogo,
                      D2D1::RectF(16.0f, 18.0f, 42.0f, 44.0f), pal.accent);
        g_ui.DrawTextBox(g_surface, L"Screen2PC", D2D1::RectF(50.0f, 15.0f, sideW - 12.0f, 34.0f),
                         g_surface.FontTitle(), pal.textPrimary);
        std::wstring sub = L"v" + s2p::FormatAppVersion(s2p::CurrentAppVersion()) + L" · Laptop";
        g_ui.DrawTextBox(g_surface, sub, D2D1::RectF(50.0f, 33.0f, sideW - 12.0f, 48.0f),
                         g_surface.FontCaption(), pal.textSecondary);

        // 5 Nav Tabs
        struct NavItem { int idx; s2p::d2d::IconKind ic; const wchar_t* de; const wchar_t* enL; };
        const NavItem navs[] = {
            { 0, s2p::d2d::IconKind::Dashboard,   L"Dashboard",     L"Dashboard" },
            { 1, s2p::d2d::IconKind::Monitors,    L"Monitore",      L"Monitors" },
            { 2, s2p::d2d::IconKind::Transfer,    L"Dateitransfer", L"File Transfer" },
            { 3, s2p::d2d::IconKind::Settings,    L"Einstellungen", L"Settings" },
            { 4, s2p::d2d::IconKind::Diagnostics, L"Diagnose",      L"Diagnostics" }
        };
        float ny = 66.0f;
        for (const auto& n : navs) {
            D2D1_RECT_F navRc{ 10.0f, ny, sideW - 10.0f, ny + 36.0f };
            g_ui.DrawSidebarNavItem(g_surface, ID_NAV_BASE + n.idx, navRc, n.ic,
                                    en ? n.enL : n.de, g_activeTab == n.idx);
            ny += 40.0f;
        }

        const bool hasPendingUpd = g_pendingUpdate.valid && g_pendingUpdate.updateAvailable;
        float minCardTop = ny + 8.0f;
        if (hasPendingUpd) {
            const D2D1_RECT_F updBtnRc{ 12.0f, ny + 6.0f, sideW - 12.0f, ny + 40.0f };
            const std::wstring updBtnLbl = L"Update v" + s2p::FormatAppVersion(g_pendingUpdate.version);
            g_ui.DrawButton(g_surface, ID_BTN_SIDEBAR_UPDATE, updBtnRc, updBtnLbl,
                            s2p::d2d::ButtonKind::AccentSoft, true, s2p::d2d::IconKind::Download);
            minCardTop = ny + 48.0f;
        }

        // Bottom Connection & Driver Status Card
        D2D1_RECT_F cardRc{ 12.0f, std::max(minCardTop, vpH - 114.0f), sideW - 12.0f, vpH - 12.0f };
        g_ui.DrawCard(g_surface, cardRc, false, false, st.connected, 10.0f);

        D2D1_COLOR_F dotCol = pal.neutralDot;
        std::wstring statusHdr = Tr(L"Bereit", L"Ready");
        if (st.connected) {
            dotCol = pal.success;
            statusHdr = st.peerName.empty() ? Tr(L"Verbunden", L"Connected") : st.peerName;
        } else if (g_connectBusy.load() || st.connecting || g_reconnectArmed) {
            dotCol = pal.warning;
            statusHdr = g_reconnectArmed ? Tr(L"Reconnect...", L"Reconnecting...")
                                         : Tr(L"Verbinde...", L"Connecting...");
        }
        g_ui.DrawStatusDot(g_surface, cardRc.left + 14.0f, cardRc.top + 18.0f, 4.5f, dotCol);
        g_ui.DrawTextBox(g_surface, statusHdr,
                         D2D1::RectF(cardRc.left + 26.0f, cardRc.top + 8.0f, cardRc.right - 10.0f, cardRc.top + 28.0f),
                         g_surface.FontBodyBold(), pal.textPrimary);

        std::wstring peerLine = st.connected
            ? (s2p::Utf8ToWide(st.peerIp) + L" · " + std::to_wstring(st.streams.size()) + L" Mon.")
            : (st.driverActive ? Tr(L"VDD Treiber aktiv", L"VDD driver active")
                               : Tr(L"Kein VDD Treiber", L"No VDD driver"));
        g_ui.DrawTextBox(g_surface, peerLine,
                         D2D1::RectF(cardRc.left + 12.0f, cardRc.top + 30.0f, cardRc.right - 10.0f, cardRc.top + 48.0f),
                         g_surface.FontCaption(), pal.textSecondary);

        // Network quality pill / driver badge
        s2p::NetworkQualityLevel nq = s2p::NetworkQualityLevel::Good;
        if (!st.streams.empty()) {
            nq = static_cast<s2p::NetworkQualityLevel>(st.streams[0].networkQuality);
        }
        std::wstring badgeTxt = st.connected
            ? s2p::NetworkQualityLabel(nq, en)
            : (st.driverActive ? Tr(L"Bereit für LAN", L"Ready for LAN") : Tr(L"Nur Spiegeln", L"Mirror only"));
        D2D1_COLOR_F bFg = st.connected
            ? (nq == s2p::NetworkQualityLevel::Good ? pal.success : (nq == s2p::NetworkQualityLevel::Warning ? pal.warning : pal.danger))
            : (st.driverActive ? pal.accent : pal.warning);
        D2D1_COLOR_F bBg = D2D1::ColorF(bFg.r, bFg.g, bFg.b, 0.16f);
        g_ui.DrawPillBadge(g_surface,
                           D2D1::RectF(cardRc.left + 12.0f, cardRc.top + 56.0f, cardRc.right - 12.0f, cardRc.top + 80.0f),
                           badgeTxt, bFg, bBg, st.connected);
    }

    // 2. Scrollable Main Content Viewport
    const D2D1_RECT_F vpRc{ sideW + 14.0f, 12.0f, vpW - 12.0f, vpH - 12.0f };
    const float cw = vpRc.right - vpRc.left - 12.0f; // leave 12 DIP for scrollbar
    const float left = vpRc.left;
    const float scrollY = g_ui.ScrollY();
    float y = vpRc.top + 4.0f - scrollY;
    const float contentTopOrigin = y;

    rt->PushAxisAlignedClip(vpRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (g_activeTab == 0) {
        // ==================== TAB 0: DASHBOARD ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Dashboard & Schnellsteuerung", L"Dashboard & Quick Control"),
                         D2D1::RectF(left, y, left + cw - 150.0f, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        if (st.connected && st.encrypted) {
            g_ui.DrawPillBadge(g_surface,
                               D2D1::RectF(left + cw - 138.0f, y + 1.0f, left + cw, y + 25.0f),
                               st.encryptionLabel.empty() ? L"AES-256-GCM" : st.encryptionLabel,
                               pal.success, D2D1::ColorF(pal.success.r, pal.success.g, pal.success.b, 0.16f), true);
        } else if (!g_encryptionEnabled) {
            g_ui.DrawPillBadge(g_surface,
                               D2D1::RectF(left + cw - 138.0f, y + 1.0f, left + cw, y + 25.0f),
                               Tr(L"Unverschlüsselt", L"Unencrypted"),
                               pal.warning, D2D1::ColorF(pal.warning.r, pal.warning.g, pal.warning.b, 0.16f), false);
        }
        y += 32.0f;

        // 1-Click Desktop Profiles Bar
        g_ui.DrawTextBox(g_surface, Tr(L"DESKTOP-PROFILE (1-KLICK)", L"DESKTOP PROFILES (1-CLICK)"),
                         D2D1::RectF(left, y, left + cw, y + 18.0f), g_surface.FontCaption(), pal.textSecondary);
        y += 22.0f;
        const float gap3 = 10.0f;
        const float pw = (cw - 2.0f * gap3) / 3.0f;
        const s2p::DesktopProfileId profIds[3] = {
            s2p::DesktopProfileId::WorkText, s2p::DesktopProfileId::VideoCinema, s2p::DesktopProfileId::BatteryMobile
        };
        const s2p::d2d::IconKind profIcons[3] = {
            s2p::d2d::IconKind::Briefcase, s2p::d2d::IconKind::Film, s2p::d2d::IconKind::Bolt
        };
        for (int i = 0; i < 3; ++i) {
            D2D1_RECT_F prc{ left + i * (pw + gap3), y, left + i * (pw + gap3) + pw, y + 58.0f };
            bool active = (g_activeProfile == profIds[i]);
            bool hov = (g_ui.HotId() == ID_PROFILE_BASE + static_cast<int>(profIds[i]));
            g_ui.DrawCard(g_surface, prc, false, hov, active, 8.0f);
            g_ui.DrawIcon(g_surface, profIcons[i],
                          D2D1::RectF(prc.left + 12.0f, prc.top + 12.0f, prc.left + 28.0f, prc.top + 28.0f),
                          active ? pal.accent : pal.textSecondary);
            g_ui.DrawTextBox(g_surface, s2p::DesktopProfileShortLabel(profIds[i], en),
                             D2D1::RectF(prc.left + 34.0f, prc.top + 9.0f, prc.right - 10.0f, prc.top + 30.0f),
                             g_surface.FontBodyBold(), active ? pal.accent : pal.textPrimary);
            g_ui.DrawTextBox(g_surface, s2p::DesktopProfileSubtitle(profIds[i], en),
                             D2D1::RectF(prc.left + 12.0f, prc.top + 32.0f, prc.right - 10.0f, prc.top + 50.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            g_ui.AddHit({ ID_PROFILE_BASE + static_cast<int>(profIds[i]), 0, s2p::d2d::HitKind::Button, prc, 0, 0, true });
        }
        y += 70.0f;

        // 4 Live KPI Cards with Sparklines
        double sumFps = 0.0, sumMbps = 0.0, avgEnc = 0.0, jitterMs = 0.0;
        s2p::NetworkQualityLevel nq = s2p::NetworkQualityLevel::Good;
        if (!st.streams.empty()) {
            for (const auto& s : st.streams) {
                sumFps = std::max(sumFps, s.fps);
                sumMbps += s.mbps;
                avgEnc += s.avgEncodeMs;
            }
            avgEnc /= static_cast<double>(st.streams.size());
            jitterMs = st.streams[0].networkJitterMs;
            nq = static_cast<s2p::NetworkQualityLevel>(st.streams[0].networkQuality);
        }
        const float kw = (cw - 3.0f * 10.0f) / 4.0f;
        struct KpiSpec { const wchar_t* title; std::wstring val; const std::vector<float>* hist; float minV; float maxV; D2D1_COLOR_F col; };
        std::wostringstream sFps, sMbps, sEnc, sQual;
        sFps << std::fixed << std::setprecision(1) << sumFps;
        sMbps << std::fixed << std::setprecision(1) << sumMbps << L" Mbit";
        sEnc << std::fixed << std::setprecision(1) << avgEnc << L" ms";
        sQual << s2p::NetworkQualityLabel(nq, en);

        D2D1_COLOR_F qualCol = (nq == s2p::NetworkQualityLevel::Good) ? pal.success
                             : ((nq == s2p::NetworkQualityLevel::Warning) ? pal.warning : pal.danger);
        const KpiSpec kpis[4] = {
            { L"FPS", sFps.str(), &g_histFps, 0.0f, 125.0f, pal.accent },
            { Tr(L"Bitrate", L"Bitrate"), sMbps.str(), &g_histMbps, 0.0f, 160.0f, pal.accent },
            { Tr(L"Encode", L"Encode"), sEnc.str(), &g_histEncMs, 0.0f, 25.0f, pal.success },
            { Tr(L"LAN-Qualität", L"LAN Quality"), sQual.str(), &g_histJitterMs, 0.0f, 18.0f, qualCol }
        };
        for (int i = 0; i < 4; ++i) {
            D2D1_RECT_F krc{ left + i * (kw + 10.0f), y, left + i * (kw + 10.0f) + kw, y + 76.0f };
            g_ui.DrawCard(g_surface, krc, false, false, false, 8.0f);
            g_ui.DrawTextBox(g_surface, kpis[i].title,
                             D2D1::RectF(krc.left + 10.0f, krc.top + 6.0f, krc.right - 10.0f, krc.top + 22.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            g_ui.DrawTextBox(g_surface, kpis[i].val,
                             D2D1::RectF(krc.left + 10.0f, krc.top + 22.0f, krc.right - 10.0f, krc.top + 46.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            g_ui.DrawSparkline(g_surface,
                               D2D1::RectF(krc.left + 10.0f, krc.top + 49.0f, krc.right - 10.0f, krc.bottom - 7.0f),
                               *kpis[i].hist, kpis[i].minV, kpis[i].maxV, kpis[i].col);
        }
        y += 88.0f;

        // Card: PC im LAN & Verbindung
        {
            D2D1_RECT_F crc{ left, y, left + cw, y + 132.0f };
            g_ui.DrawCard(g_surface, crc);
            g_ui.DrawTextBox(g_surface, Tr(L"PC im LAN & Verbindung", L"PC on LAN & Connection"),
                             D2D1::RectF(crc.left + 14.0f, crc.top + 10.0f, crc.right - 14.0f, crc.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            // Row 1: Discovered PCs dropdown + Scan
            std::wstring peerDropLbl = Tr(L"Keine PCs gefunden (Suchen klicken)", L"No PCs found (click Scan)");
            if (g_selectedPeerIdx >= 0 && g_selectedPeerIdx < static_cast<int>(g_peers.size())) {
                const auto& p = g_peers[g_selectedPeerIdx];
                peerDropLbl = p.pcName + L" (" + s2p::Utf8ToWide(p.ip) + L" · " + std::to_wstring(p.monitors.size()) + L" Mon.)";
            } else if (!g_peers.empty()) {
                peerDropLbl = g_peers[0].pcName + L" (" + s2p::Utf8ToWide(g_peers[0].ip) + L")";
            }
            g_rcDropPeers = D2D1::RectF(crc.left + 14.0f, crc.top + 38.0f, crc.right - 118.0f, crc.top + 70.0f);
            g_ui.DrawDropdown(g_surface, ID_DROP_PEERS, g_rcDropPeers, peerDropLbl, !g_peers.empty());
            g_ui.DrawButton(g_surface, ID_BTN_SCAN,
                            D2D1::RectF(crc.right - 110.0f, crc.top + 38.0f, crc.right - 14.0f, crc.top + 70.0f),
                            g_scanning ? Tr(L"Suche...", L"Scanning...") : Tr(L"Suchen", L"Scan"),
                            s2p::d2d::ButtonKind::Secondary, !g_scanning);

            // Row 2: IP Input + Connect/Disconnect + WoL + Trusted (responsive)
            const float row2Avail = cw - 28.0f - 24.0f;
            const float ipW = std::min(190.0f, row2Avail * 0.28f);
            const float btnRem = std::max(120.0f, row2Avail - ipW);
            const float connW = btnRem * 0.36f;
            const float wolW = btnRem * 0.32f;
            float rx = crc.left + 14.0f;
            g_ui.DrawTextBoxInput(g_surface, ID_INPUT_IP,
                                  D2D1::RectF(rx, crc.top + 80.0f, rx + ipW, crc.top + 114.0f),
                                  g_ipText, Tr(L"PC-IP (z.B. 192.168...)", L"PC IP address"), true, 64);
            rx += ipW + 8.0f;

            std::wstring connLbl = Tr(L"Verbinden", L"Connect");
            s2p::d2d::ButtonKind connKind = s2p::d2d::ButtonKind::Primary;
            bool connEnabled = !g_connectBusy.load() && !(g_engine && g_engine->IsDisconnecting());
            if (st.connected) {
                connLbl = Tr(L"Trennen", L"Disconnect");
                connKind = s2p::d2d::ButtonKind::Danger;
            } else if (g_reconnectArmed) {
                connLbl = Tr(L"Reconnect stop", L"Stop retry");
                connKind = s2p::d2d::ButtonKind::WarningSoft;
                connEnabled = true;
            } else if (g_connectBusy.load()) {
                connLbl = Tr(L"Verbinde...", L"Connecting...");
            }
            g_ui.DrawButton(g_surface, ID_BTN_CONNECT,
                            D2D1::RectF(rx, crc.top + 80.0f, rx + connW, crc.top + 114.0f),
                            connLbl, connKind, connEnabled);
            rx += connW + 8.0f;

            g_ui.DrawButton(g_surface, ID_BTN_WOL,
                            D2D1::RectF(rx, crc.top + 80.0f, rx + wolW, crc.top + 114.0f),
                            L"Wake-on-LAN", s2p::d2d::ButtonKind::AccentSoft, true, s2p::d2d::IconKind::Bolt);
            rx += wolW + 8.0f;

            g_ui.DrawButton(g_surface, ID_BTN_TRUSTED,
                            D2D1::RectF(rx, crc.top + 80.0f, crc.right - 14.0f, crc.top + 114.0f),
                            Tr(L"Vertraute PCs", L"Trusted PCs"),
                            s2p::d2d::ButtonKind::Secondary, true, s2p::d2d::IconKind::Shield);

            y += 144.0f;
        }

        // Card: Stream-Steuerung (Auto vs Erweitert) + Quick Toggles
        {
            const float cardH = g_streamAdvanced ? 228.0f : 186.0f;
            D2D1_RECT_F src{ left, y, left + cw, y + cardH };
            g_ui.DrawCard(g_surface, src);
            g_ui.DrawTextBox(g_surface, Tr(L"Stream-Qualität & Schnellschalter", L"Stream Quality & Quick Toggles"),
                             D2D1::RectF(src.left + 14.0f, src.top + 12.0f, src.right - 220.0f, src.top + 34.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            g_ui.DrawSegmentedSwitch(g_surface, ID_SEG_STREAM_MODE,
                                     D2D1::RectF(src.right - 208.0f, src.top + 10.0f, src.right - 14.0f, src.top + 38.0f),
                                     L"Auto", Tr(L"Erweitert", L"Advanced"), g_streamAdvanced);

            auto codecs = GetCodecOptions();
            if (!g_streamAdvanced) {
                const float cW = (cw - 28.0f - 12.0f) * 0.45f;
                g_rcDropCodec = D2D1::RectF(src.left + 14.0f, src.top + 48.0f, src.left + 14.0f + cW, src.top + 80.0f);
                g_ui.DrawDropdown(g_surface, ID_DROP_CODEC, g_rcDropCodec,
                                  codecs[std::clamp(g_codecIdx, 0, static_cast<int>(codecs.size()) - 1)]);
                g_ui.DrawTextBox(g_surface,
                                 Tr(L"Auto: Höchste Textschärfe, dynamisches FPS (>= 20 FPS) statt Unschärfe.",
                                    L"Auto: Peak text sharpness, variable FPS (>= 20 FPS) under load."),
                                 D2D1::RectF(g_rcDropCodec.right + 12.0f, src.top + 48.0f, src.right - 14.0f, src.top + 80.0f),
                                 g_surface.FontCaption(), pal.textSecondary);
            } else {
                const float sqAvail = cw - 28.0f - 16.0f;
                const float cW = sqAvail * 0.42f;
                const float bW = sqAvail * 0.29f;
                const uint32_t mbps = s2p::BitrateFromPresetIndex(g_brIdx);
                const uint32_t fps = s2p::FpsFromPresetIndex(g_fpsIdx);
                g_rcDropCodec = D2D1::RectF(src.left + 14.0f, src.top + 48.0f, src.left + 14.0f + cW, src.top + 80.0f);
                g_rcDropBitrate = D2D1::RectF(g_rcDropCodec.right + 8.0f, src.top + 48.0f, g_rcDropCodec.right + 8.0f + bW, src.top + 80.0f);
                g_rcDropFps = D2D1::RectF(g_rcDropBitrate.right + 8.0f, src.top + 48.0f, src.right - 14.0f, src.top + 80.0f);
                g_ui.DrawDropdown(g_surface, ID_DROP_CODEC, g_rcDropCodec,
                                  codecs[std::clamp(g_codecIdx, 0, static_cast<int>(codecs.size()) - 1)]);
                g_ui.DrawDropdown(g_surface, ID_DROP_BITRATE, g_rcDropBitrate, s2p::FormatBitrateLabel(mbps));
                g_ui.DrawDropdown(g_surface, ID_DROP_FPS, g_rcDropFps, s2p::FormatFpsLabel(fps));
            }

            const float togTop = g_streamAdvanced ? (src.top + 96.0f) : (src.top + 92.0f);
            const float halfW = (cw - 36.0f) * 0.5f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_KVM,
                                  D2D1::RectF(src.left + 12.0f, togTop, src.left + 12.0f + halfW, togTop + 38.0f),
                                  Tr(L"KVM (Maus & Tastatur)", L"KVM (Mouse & Keyboard)"),
                                  Tr(L"PC steuert Laptop", L"PC controls laptop"), g_kvmEnabled);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_CLIPBOARD,
                                  D2D1::RectF(src.left + 22.0f + halfW, togTop, src.right - 12.0f, togTop + 38.0f),
                                  Tr(L"Zwischenablage sync", L"Clipboard sync"),
                                  Tr(L"Text & Bilder bidirektional", L"Bidirectional text & images"), g_clipboardEnabled);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUDIO,
                                  D2D1::RectF(src.left + 12.0f, togTop + 44.0f, src.left + 12.0f + halfW, togTop + 82.0f),
                                  Tr(L"Audio-Stream (WASAPI)", L"Audio Stream (WASAPI)"),
                                  Tr(L"Laptop-Ton am PC", L"Stream laptop audio to PC"), g_audioEnabled);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_DIM,
                                  D2D1::RectF(src.left + 22.0f + halfW, togTop + 44.0f, src.right - 12.0f, togTop + 82.0f),
                                  Tr(L"Laptop-Display abdunkeln", L"Dim laptop display"),
                                  Tr(L"Spart Akku (ESC zum Wecken)", L"Saves battery (ESC wakes)"), g_dimSurface);
            y += cardH + 12.0f;
        }
    } else if (g_activeTab == 1) {
        // ==================== TAB 1: MONITORE ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Monitore, Display-Modus & Energie", L"Monitors, Display Mode & Power"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        // Visual Monitor Cards
        {
            D2D1_RECT_F mc{ left, y, left + cw, y + 166.0f };
            g_ui.DrawCard(g_surface, mc);
            g_ui.DrawTextBox(g_surface, Tr(L"Aktive Bildschirmanordnung", L"Active Display Topology"),
                             D2D1::RectF(mc.left + 14.0f, mc.top + 10.0f, mc.right - 14.0f, mc.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            const int priW = std::max(800, GetSystemMetrics(SM_CXSCREEN));
            const int priH = std::max(600, GetSystemMetrics(SM_CYSCREEN));
            std::wstring priRes = std::to_wstring(priW) + L"×" + std::to_wstring(priH);

            int cardsCount = 1;
            if (g_modeIdx == 0) cardsCount = std::max(2, static_cast<int>(st.streams.size()) + 1);
            else if (g_modeIdx == 1 || g_modeIdx == 2) cardsCount = 2;
            else cardsCount = 1; // Mirror

            const float cardGap = 14.0f;
            const float availW = cw - 28.0f - (cardsCount - 1) * cardGap;
            const float singleW = std::min(220.0f, availW / static_cast<float>(cardsCount));
            const float totalRowW = singleW * cardsCount + (cardsCount - 1) * cardGap;
            float cx = mc.left + (cw - totalRowW) * 0.5f;

            // Laptop Screen
            {
                D2D1_RECT_F cardRc{ cx, mc.top + 38.0f, cx + singleW, mc.bottom - 10.0f };
                D2D1_RECT_F prevRc{ cx + 8.0f, mc.top + 42.0f, cx + singleW - 8.0f, mc.top + 108.0f };
                g_ui.DrawMonitorCard(g_surface, ID_DISP_MODE_BASE + g_modeIdx, 0, cardRc, prevRc,
                                     L"LAPTOP", priRes, L"Surface",
                                     g_modeIdx == 3 ? Tr(L"Gespiegelt", L"Mirrored") : Tr(L"Lokal", L"Local"),
                                     g_modeIdx == 3 && st.connected, false);
                cx += singleW + cardGap;
            }
            for (int m = 1; m < cardsCount; ++m) {
                const size_t sIdx = static_cast<size_t>(m - 1);
                bool active = st.connected && sIdx < st.streams.size();
                std::wstring resTxt = active
                    ? (std::to_wstring(st.streams[sIdx].width) + L"×" + std::to_wstring(st.streams[sIdx].height))
                    : ((m == 1) ? L"2560×1440" : L"1920×1080");
                std::wstring stTxt = active ? st.streams[sIdx].codecName : Tr(L"Virtuell (Bereit)", L"Virtual (Ready)");
                D2D1_RECT_F cardRc{ cx, mc.top + 38.0f, cx + singleW, mc.bottom - 10.0f };
                D2D1_RECT_F prevRc{ cx + 8.0f, mc.top + 42.0f, cx + singleW - 8.0f, mc.top + 108.0f };
                g_ui.DrawMonitorCard(g_surface, ID_DISP_MODE_BASE + g_modeIdx, m, cardRc, prevRc,
                                     (m == 1 && g_modeIdx == 2) ? L"PC #2" : (L"PC #" + std::to_wstring(m)),
                                     resTxt, L"Gaming PC", stTxt, active, active);
                cx += singleW + cardGap;
            }
            y += 178.0f;
        }

        // Card: Display Mode Presets (4 fixed modes, no per-monitor res/scaling overrides)
        {
            D2D1_RECT_F dm{ left, y, left + cw, y + 96.0f };
            g_ui.DrawCard(g_surface, dm);
            g_ui.DrawTextBox(g_surface, Tr(L"Display-Modus", L"Display Mode"),
                             D2D1::RectF(dm.left + 14.0f, dm.top + 10.0f, dm.right - 14.0f, dm.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            auto labels = GetDisplayModeLabels();
            const float bw = (cw - 28.0f - 3.0f * 8.0f) / 4.0f;
            for (int i = 0; i < 4; ++i) {
                D2D1_RECT_F brc{ dm.left + 14.0f + i * (bw + 8.0f), dm.top + 40.0f,
                                 dm.left + 14.0f + i * (bw + 8.0f) + bw, dm.top + 78.0f };
                g_ui.DrawButton(g_surface, ID_DISP_MODE_BASE + i, brc, labels[i],
                                (g_modeIdx == i) ? s2p::d2d::ButtonKind::Primary : s2p::d2d::ButtonKind::Secondary);
            }
            y += 108.0f;
        }

        // Card: Virtual Display Driver + Power & Automation
        {
            D2D1_RECT_F pc{ left, y, left + cw, y + 236.0f };
            g_ui.DrawCard(g_surface, pc);
            g_ui.DrawTextBox(g_surface, Tr(L"Virtueller Display-Treiber & Energie", L"Virtual Display Driver & Power"),
                             D2D1::RectF(pc.left + 14.0f, pc.top + 10.0f, pc.right - 250.0f, pc.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            const bool drvOk = s2p::VirtualDisplayCtl::IsDriverActive();
            g_ui.DrawPillBadge(g_surface, D2D1::RectF(pc.right - 220.0f, pc.top + 10.0f, pc.right - 14.0f, pc.top + 34.0f),
                               drvOk ? Tr(L"IddCx 1.2 Aktiv", L"IddCx 1.2 Active") : Tr(L"Treiber inaktiv", L"Driver inactive"),
                               drvOk ? pal.success : pal.warning,
                               D2D1::ColorF((drvOk ? pal.success : pal.warning).r,
                                            (drvOk ? pal.success : pal.warning).g,
                                            (drvOk ? pal.success : pal.warning).b, 0.16f), true);

            g_ui.DrawButton(g_surface, ID_BTN_DRV_INSTALL,
                            D2D1::RectF(pc.left + 14.0f, pc.top + 42.0f, pc.left + 210.0f, pc.top + 74.0f),
                            Tr(L"Treiber installieren / reparieren", L"Install / repair driver"),
                            s2p::d2d::ButtonKind::Secondary);
            g_ui.DrawButton(g_surface, ID_BTN_DRV_UNINSTALL,
                            D2D1::RectF(pc.left + 220.0f, pc.top + 42.0f, pc.left + 380.0f, pc.top + 74.0f),
                            Tr(L"Treiber entfernen", L"Uninstall driver"),
                            s2p::d2d::ButtonKind::Secondary);

            float ty = pc.top + 86.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_LID_BYPASS,
                                  D2D1::RectF(pc.left + 12.0f, ty, pc.right - 12.0f, ty + 34.0f),
                                  Tr(L"Bei geschlossenem Deckel aktiv bleiben (LidCloseGuard)", L"Stay active when lid is closed (LidCloseGuard)"),
                                  L"", g_lidBypass);
            ty += 36.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUTOCONNECT,
                                  D2D1::RectF(pc.left + 12.0f, ty, pc.right - 12.0f, ty + 34.0f),
                                  Tr(L"Beim App-Start automatisch verbinden", L"Auto-connect on startup"),
                                  L"", g_autoConnect);
            ty += 36.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUTORECONNECT,
                                  D2D1::RectF(pc.left + 12.0f, ty, pc.right - 12.0f, ty + 34.0f),
                                  Tr(L"Bei Verbindungsabbruch automatisch neu verbinden", L"Auto-reconnect if dropped"),
                                  L"", g_autoReconnect);
            ty += 36.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_ALLOW_REMOTE,
                                  D2D1::RectF(pc.left + 12.0f, ty, pc.right - 12.0f, ty + 34.0f),
                                  Tr(L"PC darf Verbindung vom Tray aus starten (Remote-Connect)", L"Allow PC to trigger connect remotely"),
                                  L"", g_allowRemote);
            y += 248.0f;
        }
    } else if (g_activeTab == 2) {
        // ==================== TAB 2: DATEITRANSFER ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Dateitransfer & Verlauf", L"File Transfer & History"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        // Drop Zone + Action Buttons + Progress
        {
            D2D1_RECT_F dz{ left, y, left + cw, y + 188.0f };
            g_ui.DrawCard(g_surface, dz);

            D2D1_RECT_F dashRc{ dz.left + 14.0f, dz.top + 14.0f, dz.right - 14.0f, dz.top + 96.0f };
            bool dzHov = (g_ui.HotId() == ID_DROP_ZONE);
            g_ui.DrawCard(g_surface, dashRc, true, dzHov, false, 8.0f);
            g_ui.DrawIcon(g_surface, s2p::d2d::IconKind::Upload,
                          D2D1::RectF(dashRc.left + (dashRc.right - dashRc.left) * 0.5f - 12.0f, dashRc.top + 12.0f,
                                      dashRc.left + (dashRc.right - dashRc.left) * 0.5f + 12.0f, dashRc.top + 36.0f),
                          pal.accent);
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Dateien oder Ordner hier ablegen (oder klicken)", L"Drop files or folders here (or click)"),
                             D2D1::RectF(dashRc.left + 16.0f, dashRc.top + 40.0f, dashRc.right - 16.0f, dashRc.top + 62.0f),
                             g_surface.FontBodyBold(), pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            g_ui.DrawTextBox(g_surface,
                             st.connected ? Tr(L"Direktübertragung über dedizierten TCP-Kanal (Port 48214)",
                                               L"Direct transfer over dedicated TCP channel (Port 48214)")
                                          : Tr(L"Verbindung zum PC erforderlich für Dateiübertragung",
                                               L"Connect to PC to transfer files"),
                             D2D1::RectF(dashRc.left + 16.0f, dashRc.top + 62.0f, dashRc.right - 16.0f, dashRc.top + 82.0f),
                             g_surface.FontCaption(), pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            g_ui.AddHit({ ID_DROP_ZONE, 0, s2p::d2d::HitKind::DropZone, dashRc, 0, 0, true });

            const bool showCancel = st.fileStats.transferring;
            const int btnCount = showCancel ? 4 : 3;
            const float bw = (cw - 28.0f - static_cast<float>(btnCount - 1) * 8.0f) / static_cast<float>(btnCount);
            float bx = dz.left + 14.0f;
            g_ui.DrawButton(g_surface, ID_BTN_SENDFILES, D2D1::RectF(bx, dz.top + 106.0f, bx + bw, dz.top + 138.0f),
                            Tr(L"Dateien wählen", L"Choose files"), s2p::d2d::ButtonKind::Primary,
                            st.fileStats.active, s2p::d2d::IconKind::Upload);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_SENDFOLDERS, D2D1::RectF(bx, dz.top + 106.0f, bx + bw, dz.top + 138.0f),
                            Tr(L"Ordner wählen", L"Choose folders"), s2p::d2d::ButtonKind::Secondary,
                            st.fileStats.active, s2p::d2d::IconKind::Folder);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_OPENDL, D2D1::RectF(bx, dz.top + 106.0f, showCancel ? (bx + bw) : (dz.right - 14.0f), dz.top + 138.0f),
                            Tr(L"Empfangsordner", L"Download folder"), s2p::d2d::ButtonKind::Secondary);
            if (showCancel) {
                bx += bw + 8.0f;
                g_ui.DrawButton(g_surface, ID_BTN_CANCELFILE, D2D1::RectF(bx, dz.top + 106.0f, dz.right - 14.0f, dz.top + 138.0f),
                                Tr(L"Abbrechen", L"Cancel"), s2p::d2d::ButtonKind::Danger);
            }

            // Progress bar & label
            float frac = 0.0f;
            std::wstring progTxt = Tr(L"Bereit", L"Idle");
            if (st.fileStats.transferring) {
                uint64_t tot = std::max<uint64_t>(st.fileStats.batchTotalBytes, st.fileStats.currentFileTotal);
                uint64_t done = (st.fileStats.batchTotalBytes > 0) ? st.fileStats.batchCompletedBytes : st.fileStats.currentFileBytes;
                frac = tot > 0 ? static_cast<float>(done) / static_cast<float>(tot) : 0.0f;
                int pct = static_cast<int>(std::clamp(frac * 100.0f, 0.0f, 100.0f));
                std::wostringstream ps;
                ps << (st.fileStats.isSending ? Tr(L"Sende: ", L"Sending: ") : Tr(L"Empfange: ", L"Receiving: "))
                   << st.fileStats.currentFileName << L" · " << pct << L"% · "
                   << std::fixed << std::setprecision(1) << st.fileStats.currentSpeedMBps << L" MB/s";
                progTxt = ps.str();
            } else if (!st.fileStats.lastEvent.empty()) {
                progTxt = st.fileStats.lastEvent;
                if (st.fileStats.batchCompleted) frac = 1.0f;
            }
            g_ui.DrawTextBox(g_surface, progTxt,
                             D2D1::RectF(dz.left + 14.0f, dz.top + 146.0f, dz.right - 14.0f, dz.top + 164.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            g_ui.DrawProgressBar(g_surface,
                                 D2D1::RectF(dz.left + 14.0f, dz.top + 168.0f, dz.right - 14.0f, dz.top + 176.0f),
                                 frac, frac >= 0.99f ? pal.success : pal.accent);
            y += 200.0f;
        }

        // History list
        auto hist = g_engine ? g_engine->GetFileTransferHistory() : std::vector<s2p::FileTransferHistoryItem>{};
        const size_t showCount = std::min<size_t>(hist.size(), 15);
        const float histH = 58.0f + (showCount > 0 ? static_cast<float>(showCount) * 34.0f : 36.0f);
        {
            D2D1_RECT_F hc{ left, y, left + cw, y + histH };
            g_ui.DrawCard(g_surface, hc);
            g_ui.DrawTextBox(g_surface, Tr(L"Letzte Übertragungen", L"Recent Transfers"),
                             D2D1::RectF(hc.left + 14.0f, hc.top + 10.0f, hc.right - 150.0f, hc.top + 34.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            g_ui.DrawButton(g_surface, ID_BTN_CLEAR_HIST,
                            D2D1::RectF(hc.right - 134.0f, hc.top + 10.0f, hc.right - 14.0f, hc.top + 36.0f),
                            Tr(L"Verlauf leeren", L"Clear history"), s2p::d2d::ButtonKind::Secondary, !hist.empty());

            float ry = hc.top + 46.0f;
            if (showCount == 0) {
                g_ui.DrawTextBox(g_surface, Tr(L"Noch keine Übertragungen in dieser Sitzung.", L"No transfers in this session yet."),
                                 D2D1::RectF(hc.left + 14.0f, ry, hc.right - 14.0f, ry + 28.0f),
                                 g_surface.FontBody(), pal.textSecondary);
            } else {
                for (size_t i = 0; i < showCount; ++i) {
                    const auto& item = hist[i];
                    g_ui.DrawIcon(g_surface, item.isSend ? s2p::d2d::IconKind::Upload : s2p::d2d::IconKind::Download,
                                  D2D1::RectF(hc.left + 14.0f, ry + 6.0f, hc.left + 30.0f, ry + 22.0f),
                                  item.isSend ? pal.accent : pal.success);
                    std::wstring meta = item.name + L"  ·  " + FormatBytesHuman(item.bytes) +
                                        (item.timestamp.empty() ? L"" : (L"  ·  " + item.timestamp));
                    g_ui.DrawTextBox(g_surface, meta,
                                     D2D1::RectF(hc.left + 36.0f, ry, hc.right - 146.0f, ry + 28.0f),
                                     g_surface.FontBody(), pal.textPrimary);
                    if (!item.fullPath.empty()) {
                        g_ui.DrawButton(g_surface, ID_BTN_HIST_EXPL_BASE + static_cast<int>(i),
                                        D2D1::RectF(hc.right - 136.0f, ry + 2.0f, hc.right - 14.0f, ry + 28.0f),
                                        Tr(L"Im Explorer", L"Show file"), s2p::d2d::ButtonKind::Secondary);
                    }
                    ry += 34.0f;
                }
            }
            y += histH + 12.0f;
        }
    } else if (g_activeTab == 3) {
        // ==================== TAB 3: EINSTELLUNGEN ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Einstellungen & Tastenkürzel", L"Settings & Hotkeys"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        // Card: Darstellung & System
        {
            D2D1_RECT_F sc{ left, y, left + cw, y + 186.0f };
            g_ui.DrawCard(g_surface, sc);
            g_ui.DrawTextBox(g_surface, Tr(L"Darstellung, Sprache & Updates", L"Appearance, Language & Updates"),
                             D2D1::RectF(sc.left + 14.0f, sc.top + 10.0f, sc.right - 14.0f, sc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            const wchar_t* themeLbls[3] = {
                Tr(L"Design: System (Auto)", L"Theme: System (Auto)"),
                Tr(L"Design: Dunkel (Mica)", L"Theme: Dark (Mica)"),
                Tr(L"Design: Hell (Mica)", L"Theme: Light (Mica)")
            };
            const wchar_t* langLbls[3] = { L"Sprache / Language: Auto", L"Sprache: Deutsch", L"Language: English" };
            const float half = (cw - 36.0f) * 0.5f;
            g_rcDropTheme = D2D1::RectF(sc.left + 14.0f, sc.top + 42.0f, sc.left + 14.0f + half, sc.top + 74.0f);
            g_rcDropLang  = D2D1::RectF(sc.left + 22.0f + half, sc.top + 42.0f, sc.right - 14.0f, sc.top + 74.0f);
            g_ui.DrawDropdown(g_surface, ID_DROP_THEME, g_rcDropTheme, themeLbls[std::clamp(g_themeMode, 0, 2)]);
            g_ui.DrawDropdown(g_surface, ID_DROP_LANG, g_rcDropLang, langLbls[std::clamp(g_langMode, 0, 2)]);

            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUTOSTART,
                                  D2D1::RectF(sc.left + 12.0f, sc.top + 86.0f, sc.left + 12.0f + half, sc.top + 122.0f),
                                  Tr(L"Mit Windows starten", L"Start with Windows"), L"", g_autostart);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUTOUPDATE,
                                  D2D1::RectF(sc.left + 22.0f + half, sc.top + 86.0f, sc.right - 12.0f, sc.top + 122.0f),
                                  Tr(L"Automatisch auf Updates prüfen", L"Auto-check for updates"), L"", g_autoUpdate);

            std::wstring updLbl = g_updateBusy.load() ? Tr(L"Prüfe...", L"Checking...")
                : (g_pendingUpdate.valid && g_pendingUpdate.updateAvailable
                    ? Tr(L"Update installieren: v", L"Install update: v") + s2p::FormatAppVersion(g_pendingUpdate.version)
                    : Tr(L"Nach Updates suchen (v", L"Check for updates (v") + s2p::FormatAppVersion(s2p::CurrentAppVersion()) + L")");
            const bool updAvail = g_pendingUpdate.valid && g_pendingUpdate.updateAvailable;
            g_ui.DrawButton(g_surface, ID_BTN_UPDATE,
                            D2D1::RectF(sc.left + 14.0f, sc.top + 134.0f, sc.left + 14.0f + half, sc.top + 168.0f),
                            updLbl, updAvail ? s2p::d2d::ButtonKind::Primary : s2p::d2d::ButtonKind::Secondary,
                            !g_updateBusy.load());
            g_ui.DrawButton(g_surface, ID_BTN_TRUSTED,
                            D2D1::RectF(sc.left + 22.0f + half, sc.top + 134.0f, sc.right - 14.0f, sc.top + 168.0f),
                            Tr(L"Vertraute PCs verwalten", L"Manage trusted PCs"),
                            s2p::d2d::ButtonKind::Secondary, true, s2p::d2d::IconKind::Shield);
            y += 198.0f;
        }

        // Card: Sicherheit, Audio & Akku-Automatik (v2.1)
        {
            D2D1_RECT_F secRc{ left, y, left + cw, y + 158.0f };
            g_ui.DrawCard(g_surface, secRc);
            g_ui.DrawTextBox(g_surface, Tr(L"Sicherheit, Audio & Akku-Automatik", L"Security, Audio & Battery Automation"),
                             D2D1::RectF(secRc.left + 14.0f, secRc.top + 10.0f, secRc.right - 14.0f, secRc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            float ty = secRc.top + 40.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_ENCRYPT,
                                  D2D1::RectF(secRc.left + 12.0f, ty, secRc.right - 12.0f, ty + 36.0f),
                                  Tr(L"LAN-Verschlüsselung (ECDH + AES-256-GCM)", L"LAN Encryption (ECDH + AES-256-GCM)"),
                                  Tr(L"Schützt Video, Audio, KVM & Dateien (ab nächster Verbindung)", L"Protects video, audio, KVM & files (next connection)"),
                                  g_encryptionEnabled);
            ty += 38.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUDIOCOMP,
                                  D2D1::RectF(secRc.left + 12.0f, ty, secRc.right - 12.0f, ty + 36.0f),
                                  Tr(L"Audio-Kompression (4-Bit IMA-ADPCM)", L"Audio Compression (4-Bit IMA-ADPCM)"),
                                  Tr(L"Spart ~74% WLAN-Bandbreite ohne spürbare Latenz", L"Saves ~74% Wi-Fi bandwidth without extra latency"),
                                  g_audioCompression);
            ty += 38.0f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUTOBAT,
                                  D2D1::RectF(secRc.left + 12.0f, ty, secRc.right - 12.0f, ty + 36.0f),
                                  Tr(L"Akku-Automatik (Bei Akkubetrieb auf Akku/Mobil wechseln)", L"Auto Battery Profile (Switch to Battery/Mobile on DC)"),
                                  Tr(L"Stellt bei Netzanschluss vorheriges Profil wieder her", L"Restores previous profile when plugged back into AC"),
                                  g_autoBatteryProfile);
            y += 170.0f;
        }

        // Card: Interactive Hotkeys
        {
            D2D1_RECT_F hkRc{ left, y, left + cw, y + 196.0f };
            g_ui.DrawCard(g_surface, hkRc);
            g_ui.DrawTextBox(g_surface, Tr(L"Globale Tastenkürzel (Laptop)", L"Global Hotkeys (Laptop)"),
                             D2D1::RectF(hkRc.left + 14.0f, hkRc.top + 10.0f, hkRc.right - 160.0f, hkRc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            g_ui.DrawButton(g_surface, ID_BTN_HK_RESET,
                            D2D1::RectF(hkRc.right - 144.0f, hkRc.top + 10.0f, hkRc.right - 14.0f, hkRc.top + 34.0f),
                            Tr(L"Standard", L"Reset"), s2p::d2d::ButtonKind::Secondary);

            std::vector<s2p::HotkeyBinding> list = {
                g_hotkeys.toggleKvm, g_hotkeys.toggleConnect, g_hotkeys.toggleDim
            };
            auto conflicts = s2p::FindHotkeyConflicts(list);
            const wchar_t* labels[3] = {
                Tr(L"KVM (Maus/Tastatur) umschalten", L"Toggle KVM (Mouse/Keyboard)"),
                Tr(L"Verbinden / Trennen", L"Connect / Disconnect"),
                Tr(L"Laptop-Display abdunkeln umschalten", L"Toggle Laptop Display Dim")
            };
            float hy = hkRc.top + 44.0f;
            for (int i = 0; i < 3; ++i) {
                bool rec = (g_recordingHotkeyIdx == i);
                std::wstring keyTxt = rec ? Tr(L"Taste drücken...", L"Press key...") : s2p::FormatHotkey(list[i]);
                g_ui.DrawHotkeyRow(g_surface, ID_HOTKEY_ROW_BASE + i,
                                   D2D1::RectF(hkRc.left + 14.0f, hy, hkRc.right - 14.0f, hy + 34.0f),
                                   labels[i], keyTxt, rec, !rec && conflicts[i]);
                hy += 38.0f;
            }
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Klicken und neue Kombination drücken (ESC bricht Aufnahme ab).",
                                L"Click a pill and press a new key combination (ESC cancels)."),
                             D2D1::RectF(hkRc.left + 14.0f, hkRc.bottom - 28.0f, hkRc.right - 14.0f, hkRc.bottom - 8.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            y += 208.0f;
        }
    } else {
        // ==================== TAB 4: DIAGNOSE ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Diagnose & Protokoll", L"Diagnostics & Log"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        {
            D2D1_RECT_F dc{ left, y, left + cw, y + 124.0f };
            g_ui.DrawCard(g_surface, dc);
            std::wostringstream summary;
            summary << L"Version: v" << s2p::FormatAppVersion(s2p::CurrentAppVersion())
                    << L"  |  " << (st.driverActive ? Tr(L"Virtual Display Treiber aktiv", L"VDD Active") : Tr(L"Virtual Display Treiber inaktiv", L"VDD Inactive"))
                    << L"  |  " << (st.encrypted ? (st.encryptionLabel.empty() ? L"AES-256-GCM" : st.encryptionLabel)
                                                 : (g_encryptionEnabled ? Tr(L"TLS/GCM bereit", L"AES-GCM ready") : Tr(L"Unverschlüsselt", L"Unencrypted")))
                    << L"\r\nStatus: " << st.stateText;
            if (!st.streams.empty()) {
                const auto& s0 = st.streams[0];
                summary << L"\r\nStream #0: " << s0.width << L"×" << s0.height << L" · " << s0.codecName
                        << L" · " << std::fixed << std::setprecision(1) << s0.fps << L" FPS · Enc "
                        << s0.avgEncodeMs << L" ms · Jitter " << s0.networkJitterMs << L" ms · FEC L"
                        << static_cast<int>(st.fecLevel);
                if (st.fileQosLimitBps > 0) {
                    summary << L" · QoS " << (st.fileQosLimitBps / (1024ull * 1024ull)) << L" MB/s";
                }
            }
            g_ui.DrawTextBox(g_surface, summary.str(),
                             D2D1::RectF(dc.left + 14.0f, dc.top + 10.0f, dc.right - 14.0f, dc.top + 74.0f),
                             g_surface.FontBody(), pal.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

            const float bw = (cw - 28.0f - 32.0f) * 0.2f;
            float bx = dc.left + 14.0f;
            g_ui.DrawButton(g_surface, ID_BTN_OPEN_LOGDIR, D2D1::RectF(bx, dc.top + 80.0f, bx + bw, dc.top + 112.0f),
                            Tr(L"Log-Ordner", L"Log Folder"), s2p::d2d::ButtonKind::Secondary, true, s2p::d2d::IconKind::Folder);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_OPEN_LOG, D2D1::RectF(bx, dc.top + 80.0f, bx + bw, dc.top + 112.0f),
                            Tr(L"Log öffnen", L"Open Log"), s2p::d2d::ButtonKind::Secondary);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_COPY_LOG, D2D1::RectF(bx, dc.top + 80.0f, bx + bw, dc.top + 112.0f),
                            Tr(L"Log kopieren", L"Copy Log"), s2p::d2d::ButtonKind::Secondary);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_DIAG_ZIP, D2D1::RectF(bx, dc.top + 80.0f, bx + bw, dc.top + 112.0f),
                            Tr(L"Diagnose-ZIP", L"Export ZIP"), s2p::d2d::ButtonKind::AccentSoft, true, s2p::d2d::IconKind::Download);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_FIREWALL, D2D1::RectF(bx, dc.top + 80.0f, dc.right - 14.0f, dc.top + 112.0f),
                            Tr(L"Firewall UDP", L"Firewall UDP"), s2p::d2d::ButtonKind::Secondary);
            y += 136.0f;
        }

        {
            auto lines = s2p::Logger::Instance().GetRecentLines(32);
            const float lh = std::max(280.0f, 36.0f + static_cast<float>(lines.size()) * 16.0f);
            D2D1_RECT_F lc{ left, y, left + cw, y + lh };
            g_ui.DrawCard(g_surface, lc);
            float ly = lc.top + 12.0f;
            for (const auto& ln : lines) {
                g_ui.DrawTextBox(g_surface, ln,
                                 D2D1::RectF(lc.left + 12.0f, ly, lc.right - 12.0f, ly + 16.0f),
                                 g_surface.FontMono(), pal.textSecondary);
                ly += 16.0f;
            }
            y += lh + 12.0f;
        }
    }

    const float totalContentH = std::max(0.0f, y - contentTopOrigin + 10.0f);
    rt->PopAxisAlignedClip();
    g_ui.DrawScrollBar(g_surface, vpRc, totalContentH);

    // 3. Inline Modal Overlay (Vertraute PCs)
    if (g_trustedModalOpen) {
        g_ui.AddHit({ ID_MODAL_BACKDROP, 0, s2p::d2d::HitKind::ModalBackdrop,
                      D2D1::RectF(0, 0, vpW, vpH), 0, 0, true });
        rt->FillRectangle(D2D1::RectF(0, 0, vpW, vpH), g_surface.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.52f)));

        const float mw = std::min(620.0f, vpW - 60.0f);
        const float mh = std::min(430.0f, vpH - 60.0f);
        D2D1_RECT_F mrc{ (vpW - mw) * 0.5f, (vpH - mh) * 0.5f, (vpW + mw) * 0.5f, (vpH + mh) * 0.5f };
        rt->FillRoundedRectangle(D2D1::RoundedRect(mrc, 12.0f, 12.0f), g_surface.Brush(pal.bgPopup));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(mrc, 12.0f, 12.0f), g_surface.Brush(pal.borderStrong), 1.4f);

        g_ui.DrawTextBox(g_surface, Tr(L"Vertraute PCs (PIN-Kopplung & MAC)", L"Trusted PCs (PIN Pairing & MAC)"),
                         D2D1::RectF(mrc.left + 18.0f, mrc.top + 14.0f, mrc.right - 110.0f, mrc.top + 38.0f),
                         g_surface.FontTitle(), pal.textPrimary);
        g_ui.DrawButton(g_surface, ID_MODAL_CLOSE,
                        D2D1::RectF(mrc.right - 98.0f, mrc.top + 14.0f, mrc.right - 16.0f, mrc.top + 42.0f),
                        Tr(L"Schließen", L"Close"), s2p::d2d::ButtonKind::Secondary);

        float ry = mrc.top + 56.0f;
        if (g_trustedPcsCache.empty()) {
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Noch keine vertrauten PCs gespeichert. Nach erfolgreicher PIN-Kopplung erscheinen PCs hier.",
                                L"No trusted PCs saved yet. PCs appear here after PIN pairing."),
                             D2D1::RectF(mrc.left + 18.0f, ry, mrc.right - 18.0f, ry + 32.0f),
                             g_surface.FontBody(), pal.textSecondary);
        } else {
            const size_t maxRows = std::min<size_t>(g_trustedPcsCache.size(), 8);
            for (size_t i = 0; i < maxRows; ++i) {
                const auto& e = g_trustedPcsCache[i];
                D2D1_RECT_F rowRc{ mrc.left + 16.0f, ry, mrc.right - 16.0f, ry + 36.0f };
                g_ui.DrawCard(g_surface, rowRc, false, false, false, 6.0f);
                std::wstring macTxt = !e.macStr.empty() ? e.macStr : L"LAN";
                std::wstring line = (e.name.empty() ? L"PC" : e.name) + L" · " + e.lastIp + L" · " + macTxt;
                g_ui.DrawTextBox(g_surface, line, D2D1::RectF(rowRc.left + 10.0f, rowRc.top, rowRc.right - 178.0f, rowRc.bottom),
                                 g_surface.FontBody(), pal.textPrimary);
                g_ui.DrawButton(g_surface, ID_MODAL_WOL_BASE + static_cast<int>(i),
                                D2D1::RectF(rowRc.right - 170.0f, rowRc.top + 4.0f, rowRc.right - 96.0f, rowRc.bottom - 4.0f),
                                L"WoL", s2p::d2d::ButtonKind::AccentSoft, !e.macStr.empty());
                g_ui.DrawButton(g_surface, ID_MODAL_DEL_BASE + static_cast<int>(i),
                                D2D1::RectF(rowRc.right - 88.0f, rowRc.top + 4.0f, rowRc.right - 8.0f, rowRc.bottom - 4.0f),
                                Tr(L"Entf.", L"Remove"), s2p::d2d::ButtonKind::Danger);
                ry += 42.0f;
            }
        }
        g_ui.DrawButton(g_surface, ID_MODAL_CLEAR_ALL,
                        D2D1::RectF(mrc.left + 16.0f, mrc.bottom - 48.0f, mrc.left + 170.0f, mrc.bottom - 14.0f),
                        Tr(L"Alle entfernen", L"Clear all"), s2p::d2d::ButtonKind::Danger, !g_trustedPcsCache.empty());
    }

    if (g_updateModalOpen && g_pendingUpdate.valid && g_pendingUpdate.updateAvailable) {
        s2p::d2d::D2DUiContext::UpdateModalIds uids{};
        uids.backdropId = ID_UPD_MODAL_BACKDROP;
        uids.closeId    = ID_UPD_MODAL_CLOSE;
        uids.installId  = ID_UPD_MODAL_INSTALL;
        uids.laterId    = ID_UPD_MODAL_LATER;
        uids.skipId     = ID_UPD_MODAL_SKIP;
        uids.githubId   = ID_UPD_MODAL_GITHUB;

        s2p::d2d::D2DUiContext::UpdateModalData udata{};
        udata.currentVersion = s2p::FormatAppVersion(s2p::CurrentAppVersion());
        udata.newVersion     = s2p::FormatAppVersion(g_pendingUpdate.version);
        udata.tagName        = g_pendingUpdate.tagName;
        udata.subtitle       = !g_pendingUpdate.releaseName.empty() ? g_pendingUpdate.releaseName : g_pendingUpdate.tagName;
        udata.sizeText       = FormatUpdateSizeMb(g_pendingUpdate.assetSize);
        udata.errorText      = g_updateModalError;
        udata.isInstalling   = g_updateInstalling;
        udata.english        = en;
        udata.bodyText = Tr(
            L"Eine neue Version von Screen2PC ist auf GitHub verfügbar. Klicke auf „Jetzt installieren“, um das Update automatisch herunterzuladen, zu installieren und neu zu starten.\n\n(Der Virtual Display Treiber wird nur bei Änderungen aktualisiert.)",
            L"A new version of Screen2PC is available on GitHub. Click \"Install Now\" to automatically download, install, and restart Screen2PC.\n\n(The Virtual Display Driver is only updated if changed.)");
        g_ui.DrawUpdateModal(g_surface, uids, udata);
    }

    // 4. Floating Popups & Toasts (after clip!)
    g_ui.DrawOpenDropdownPopup(g_surface);

    if (!g_toastMsg.empty()) {
        if (GetTickCount64() >= g_toastUntilMs) {
            g_toastMsg.clear();
        } else {
            g_ui.DrawToast(g_surface, g_toastMsg, g_toastError ? pal.danger : pal.success);
        }
    }

    g_ui.EndFrame(totalContentH, vpRc.bottom - vpRc.top);
    g_surface.EndPaint(targetDc);
}

void HandleUiClick(HWND hwnd, const s2p::d2d::UiInteractionResult& res) {
    if (res.dropdownId != 0 && res.dropdownIndex >= 0) {
        const int idx = res.dropdownIndex;
        if (res.dropdownId == ID_DROP_PEERS) {
            if (idx >= 0 && idx < static_cast<int>(g_peers.size())) {
                g_selectedPeerIdx = idx;
                g_ipText = s2p::Utf8ToWide(g_peers[idx].ip);
                SaveLastIp(g_ipText);
            }
        } else if (res.dropdownId == ID_DROP_CODEC) {
            g_codecIdx = std::clamp(idx, 0, 4);
            g_activeProfile = s2p::DesktopProfileId::Custom;
            SaveSetting(L"ActiveProfile", 0);
            ApplyLiveStreamReconfigureIfConnected();
        } else if (res.dropdownId == ID_DROP_BITRATE) {
            g_brIdx = std::clamp(idx, 0, static_cast<int>(s2p::kBitratePresetCount) - 1);
            g_activeProfile = s2p::DesktopProfileId::Custom;
            SaveSetting(L"ActiveProfile", 0);
            ApplyLiveStreamReconfigureIfConnected();
        } else if (res.dropdownId == ID_DROP_FPS) {
            g_fpsIdx = std::clamp(idx, 0, static_cast<int>(s2p::kFpsPresetCount) - 1);
            g_activeProfile = s2p::DesktopProfileId::Custom;
            SaveSetting(L"ActiveProfile", 0);
            ApplyLiveStreamReconfigureIfConnected();
        } else if (res.dropdownId == ID_DROP_THEME) {
            g_themeMode = std::clamp(idx, 0, 2);
            SaveSetting(L"ThemeMode", g_themeMode);
            g_surface.ApplyTheme(hwnd, ResolveDarkTheme());
        } else if (res.dropdownId == ID_DROP_LANG) {
            g_langMode = std::clamp(idx, 0, 2);
            s2p::lang::SetLangMode(g_langMode);
            SaveSetting(L"Language", g_langMode);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (res.textSubmittedId == ID_INPUT_IP) {
        SaveLastIp(g_ipText);
        OnToggleConnect();
        return;
    }

    const int id = res.clickedId;
    if (id == 0) return;

    if (id >= ID_NAV_BASE && id <= ID_NAV_BASE + 4) {
        g_activeTab = id - ID_NAV_BASE;
        g_recordingHotkeyIdx = -1;
        g_ui.SetScrollY(0.0f);
        g_ui.CloseDropdown();
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (id >= ID_PROFILE_BASE + 1 && id <= ID_PROFILE_BASE + 3) {
        ApplyDesktopProfileUi(static_cast<s2p::DesktopProfileId>(id - ID_PROFILE_BASE));
        return;
    }

    if (id == ID_DROP_PEERS) {
        std::vector<std::wstring> items;
        for (const auto& p : g_peers) {
            std::wstring lbl = p.pcName + L" (" + s2p::Utf8ToWide(p.ip) + L" · " + std::to_wstring(p.monitors.size()) + L" Mon.)";
            if (p.versionMismatch) lbl += L" [v-Konflikt]";
            items.push_back(lbl);
        }
        g_ui.OpenDropdown(ID_DROP_PEERS, g_rcDropPeers, items, g_selectedPeerIdx);
        return;
    }
    if (id == ID_DROP_CODEC) {
        g_ui.OpenDropdown(ID_DROP_CODEC, g_rcDropCodec, GetCodecOptions(), g_codecIdx);
        return;
    }
    if (id == ID_DROP_BITRATE) {
        std::vector<std::wstring> items;
        for (size_t i = 0; i < s2p::kBitratePresetCount; ++i) {
            items.push_back(s2p::FormatBitrateLabel(s2p::kBitratePresetsMbps[i]));
        }
        g_ui.OpenDropdown(ID_DROP_BITRATE, g_rcDropBitrate, items, g_brIdx);
        return;
    }
    if (id == ID_DROP_FPS) {
        std::vector<std::wstring> items;
        for (size_t i = 0; i < s2p::kFpsPresetCount; ++i) {
            items.push_back(s2p::FormatFpsLabel(s2p::kFpsPresets[i]));
        }
        g_ui.OpenDropdown(ID_DROP_FPS, g_rcDropFps, items, g_fpsIdx);
        return;
    }
    if (id == ID_DROP_THEME) {
        g_ui.OpenDropdown(ID_DROP_THEME, g_rcDropTheme,
                          { Tr(L"System (Auto)", L"System (Auto)"), Tr(L"Dunkel (Mica)", L"Dark (Mica)"), Tr(L"Hell (Mica)", L"Light (Mica)") },
                          g_themeMode);
        return;
    }
    if (id == ID_DROP_LANG) {
        g_ui.OpenDropdown(ID_DROP_LANG, g_rcDropLang,
                          { L"Auto (OS)", L"Deutsch", L"English" }, g_langMode);
        return;
    }

    if (id == ID_SEG_STREAM_MODE) {
        g_streamAdvanced = (res.clickedSubIndex == 1);
        g_activeProfile = s2p::DesktopProfileId::Custom;
        SaveSetting(L"ActiveProfile", 0);
        ApplyLiveStreamReconfigureIfConnected();
        return;
    }

    switch (id) {
    case ID_BTN_SCAN:       StartAsyncDiscovery(); break;
    case ID_BTN_CONNECT:    OnToggleConnect(); break;
    case ID_BTN_WOL:        SendWolForCurrentOrFirstPc(); break;
    case ID_BTN_TRUSTED:    OpenTrustedModal(); break;

    case ID_TOG_KVM:
        g_kvmEnabled = !g_kvmEnabled;
        g_activeProfile = s2p::DesktopProfileId::Custom;
        SaveSetting(L"ActiveProfile", 0);
        SaveSetting(L"KvmEnabled", g_kvmEnabled ? 1 : 0);
        if (g_engine) g_engine->SetKvmEnabled(g_kvmEnabled);
        break;
    case ID_TOG_CLIPBOARD:
        g_clipboardEnabled = !g_clipboardEnabled;
        SaveSetting(L"ClipboardSync", g_clipboardEnabled ? 1 : 0);
        if (g_engine) g_engine->SetClipboardEnabled(g_clipboardEnabled);
        break;
    case ID_TOG_AUDIO:
        g_audioEnabled = !g_audioEnabled;
        g_activeProfile = s2p::DesktopProfileId::Custom;
        SaveSetting(L"ActiveProfile", 0);
        SaveSetting(L"AudioEnabled", g_audioEnabled ? 1 : 0);
        if (g_engine) g_engine->SetAudioEnabled(g_audioEnabled);
        break;
    case ID_TOG_DIM:
        g_dimSurface = !g_dimSurface;
        g_dimSuppressAuto = false;
        g_activeProfile = s2p::DesktopProfileId::Custom;
        SaveSetting(L"ActiveProfile", 0);
        SaveSetting(L"DimSurfaceOnExternal", g_dimSurface ? 1 : 0);
        if (g_engine) SyncSurfacePowerAndDim(g_engine->GetStatus());
        break;

    case ID_BTN_DRV_INSTALL:   RunDriverScript(hwnd, true); break;
    case ID_BTN_DRV_UNINSTALL: RunDriverScript(hwnd, false); break;
    case ID_TOG_LID_BYPASS:
        g_lidBypass = !g_lidBypass;
        SaveSetting(L"LidCloseBypass", g_lidBypass ? 1 : 0);
        if (g_engine) SyncSurfacePowerAndDim(g_engine->GetStatus());
        break;
    case ID_TOG_AUTOCONNECT:
        g_autoConnect = !g_autoConnect;
        SaveSetting(L"AutoConnect", g_autoConnect ? 1 : 0);
        break;
    case ID_TOG_AUTORECONNECT:
        g_autoReconnect = !g_autoReconnect;
        SaveSetting(L"AutoReconnect", g_autoReconnect ? 1 : 0);
        if (!g_autoReconnect) g_reconnectArmed = false;
        break;
    case ID_TOG_ALLOW_REMOTE:
        g_allowRemote = !g_allowRemote;
        SaveSetting(L"AllowRemoteConnect", g_allowRemote ? 1 : 0);
        if (g_engine) {
            g_engine->SetAllowRemoteConnect(g_allowRemote);
            if (g_allowRemote) EnsureSenderRemoteFirewallRuleAsync();
        }
        break;

    case ID_DROP_ZONE:
    case ID_BTN_SENDFILES:
        if (g_engine) {
            auto files = PickFilesDialog(hwnd);
            if (!files.empty()) {
                size_t n = g_engine->SendFiles(files);
                if (n > 0) ShowToast(std::to_wstring(n) + Tr(L" Datei(en) eingereiht", L" file(s) queued"));
            }
        }
        break;
    case ID_BTN_SENDFOLDERS:
        if (g_engine) {
            auto folders = PickFoldersDialog(hwnd);
            if (!folders.empty()) {
                size_t n = g_engine->SendFiles(folders);
                if (n > 0) ShowToast(std::to_wstring(n) + Tr(L" Datei(en) aus Ordner(n) eingereiht", L" file(s) queued from folder(s)"));
            }
        }
        break;
    case ID_BTN_OPENDL: {
        std::wstring dlDir = s2p::FileTransfer::DefaultDownloadDir();
        if (g_engine) {
            auto st = g_engine->GetStatus();
            if (!st.fileStats.downloadDir.empty()) dlDir = st.fileStats.downloadDir;
        }
        CreateDirectoryW(dlDir.c_str(), nullptr);
        ShellExecuteW(hwnd, L"open", dlDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    }
    case ID_BTN_CANCELFILE:
        if (g_engine) g_engine->CancelFileTransfer();
        break;
    case ID_BTN_CLEAR_HIST:
        if (g_engine) g_engine->ClearFileTransferHistory();
        ShowToast(Tr(L"Verlauf geleert", L"History cleared"));
        break;

    case ID_TOG_AUTOSTART: {
        bool want = !g_autostart;
        if (s2p::SetAutostartEnabled(want, s2p::kAutostartSenderValueName)) {
            g_autostart = want;
        } else {
            ShowToast(Tr(L"Autostart konnte nicht geändert werden", L"Could not update autostart"), true);
        }
        break;
    }
    case ID_TOG_AUTOUPDATE:
        g_autoUpdate = !g_autoUpdate;
        SaveSetting(L"AutoUpdateCheck", g_autoUpdate ? 1 : 0);
        if (g_autoUpdate) {
            g_updateRetryCount = 0;
            g_nextPeriodicUpdateMs = GetTickCount64() + s2p::kAutoUpdatePeriodicIntervalMs;
            StartAsyncUpdateCheck(false);
        } else {
            KillTimer(hwnd, TIMER_UPDATE_CHECK);
            g_nextPeriodicUpdateMs = 0;
        }
        break;
    case ID_BTN_SIDEBAR_UPDATE:
    case ID_BTN_UPDATE:
        if (g_pendingUpdate.valid && g_pendingUpdate.updateAvailable) {
            OpenUpdateModal(hwnd, g_pendingUpdate, false);
        } else {
            StartAsyncUpdateCheck(true);
        }
        break;
    case ID_BTN_HK_RESET:
        g_hotkeys = s2p::SenderHotkeys{};
        g_recordingHotkeyIdx = -1;
        s2p::SaveSenderHotkeys(GetIniPath(), g_hotkeys);
        ApplySenderHotkeys(hwnd);
        ShowToast(Tr(L"Standard-Tastenkürzel wiederhergestellt", L"Default hotkeys restored"));
        break;

    case ID_BTN_OPEN_LOGDIR:
        ShellExecuteW(hwnd, L"open", s2p::Logger::Instance().GetLogDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case ID_BTN_OPEN_LOG:
        ShellExecuteW(hwnd, L"open", s2p::Logger::Instance().GetLogPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case ID_BTN_COPY_LOG: {
        auto lines = s2p::Logger::Instance().GetRecentLines(80);
        std::wostringstream out;
        for (const auto& l : lines) out << l << L"\r\n";
        std::wstring text = out.str();
        if (OpenClipboard(hwnd)) {
            EmptyClipboard();
            HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
            if (hMem) {
                void* p = GlobalLock(hMem);
                if (p) {
                    memcpy(p, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(hMem);
                    SetClipboardData(CF_UNICODETEXT, hMem);
                } else {
                    GlobalFree(hMem);
                }
            }
            CloseClipboard();
            ShowToast(Tr(L"Diagnose-Protokoll kopiert", L"Diagnostics log copied"));
        }
        break;
    }
    case ID_BTN_FIREWALL:
        EnsureSenderRemoteFirewallRuleAsync();
        ShowToast(Tr(L"Firewall-Prüfung (UDP 48218) gestartet", L"Firewall rule check (UDP 48218) started"));
        break;

    case ID_TOG_ENCRYPT:
        g_encryptionEnabled = !g_encryptionEnabled;
        SaveSetting(L"EncryptionEnabled", g_encryptionEnabled ? 1 : 0);
        ShowToast(Tr(L"LAN-Verschlüsselung ab nächster Verbindung aktiv",
                     L"LAN encryption takes effect on next connection"));
        break;
    case ID_TOG_AUDIOCOMP:
        g_audioCompression = !g_audioCompression;
        SaveSetting(L"AudioCompression", g_audioCompression ? 1 : 0);
        if (g_engine) g_engine->SetAudioCompression(g_audioCompression);
        break;
    case ID_TOG_AUTOBAT:
        g_autoBatteryProfile = !g_autoBatteryProfile;
        SaveSetting(L"AutoBatteryProfile", g_autoBatteryProfile ? 1 : 0);
        CheckBatteryProfileSwitch(hwnd);
        break;
    case ID_BTN_DIAG_ZIP: {
        std::wostringstream rep;
        rep << L"Role: Sender (Laptop)\r\nVersion: " << s2p::FormatAppVersion(s2p::CurrentAppVersion()) << L"\r\n";
        int batPct = -1;
        const bool onBat = s2p::QuerySystemOnBattery(&batPct);
        rep << L"Power: " << (onBat ? L"Battery" : L"AC") << L" (" << batPct << L"%)\r\n";
        rep << L"EncryptionEnabled: " << (g_encryptionEnabled ? 1 : 0)
            << L" | AudioCompression: " << (g_audioCompression ? 1 : 0)
            << L" | AutoBattery: " << (g_autoBatteryProfile ? 1 : 0) << L"\r\n";
        if (g_engine) {
            const auto st = g_engine->GetStatus();
            rep << L"State: " << st.stateText << L" | Connected: " << (st.connected ? 1 : 0)
                << L" | Encrypted: " << (st.encrypted ? 1 : 0)
                << L" | FEC Level: " << static_cast<int>(st.fecLevel)
                << L" | QoS Limit: " << st.fileQosLimitBps << L" B/s\r\n";
            for (const auto& s : st.streams) {
                rep << L"Stream #" << s.monitorIndex << L": " << s.width << L"x" << s.height
                    << L" | " << s.codecName << L" | " << s.fps << L" FPS | Enc "
                    << s.avgEncodeMs << L" ms | Jitter " << s.networkJitterMs << L" ms\r\n";
            }
        }
        std::wstring zipPath;
        if (s2p::ExportDiagnosticBundle(L"Sender", GetIniPath(), rep.str(), zipPath)) {
            std::wstring arg = L"/select,\"" + zipPath + L"\"";
            ShellExecuteW(hwnd, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
            ShowToast(Tr(L"Diagnose-ZIP erstellt", L"Diagnostic ZIP exported"));
        } else {
            ShowToast(Tr(L"Diagnose-ZIP fehlgeschlagen", L"Failed to export diagnostic ZIP"), true);
        }
        break;
    }

    case ID_MODAL_BACKDROP:
    case ID_MODAL_CLOSE:
        g_trustedModalOpen = false;
        break;
    case ID_MODAL_CLEAR_ALL:
        if (g_engine && g_engine->ClearAllTrustedPcs()) {
            g_trustedPcsCache.clear();
            ShowToast(Tr(L"Alle vertrauten PCs entfernt", L"Cleared all trusted PCs"));
        }
        break;

    case ID_UPD_MODAL_BACKDROP:
    case ID_UPD_MODAL_CLOSE:
    case ID_UPD_MODAL_LATER:
        if (!g_updateInstalling) {
            g_dismissedUpdateTag = g_pendingUpdate.tagName;
            g_updateModalError.clear();
            g_updateModalOpen = false;
        }
        break;
    case ID_UPD_MODAL_SKIP:
        if (!g_updateInstalling) {
            g_skippedUpdateTag = g_pendingUpdate.tagName;
            g_dismissedUpdateTag = g_pendingUpdate.tagName;
            SaveSettingStr(L"SkippedUpdateTag", g_skippedUpdateTag);
            g_updateModalError.clear();
            g_updateModalOpen = false;
            ShowToast(Tr(L"Version wird künftig nicht automatisch vorgeschlagen",
                         L"This version will not auto-prompt again"));
        }
        break;
    case ID_UPD_MODAL_GITHUB:
        ShellExecuteW(hwnd, L"open",
                      (!g_pendingUpdate.htmlUrl.empty()
                           ? g_pendingUpdate.htmlUrl.c_str()
                           : L"https://github.com/Aminomed/Screen2PC/releases"),
                      nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case ID_UPD_MODAL_INSTALL:
        BeginUpdateInstall(hwnd);
        break;

    default:
        if (id >= ID_DISP_MODE_BASE && id <= ID_DISP_MODE_BASE + 3) {
            int nextMode = id - ID_DISP_MODE_BASE;
            if (nextMode != g_modeIdx) {
                g_modeIdx = nextMode;
                SaveSetting(L"ModeIdx", g_modeIdx);
                if (g_engine && g_engine->IsConnected()) {
                    SwitchDisplayModeWhileConnected();
                }
            }
        } else if (id >= ID_HOTKEY_ROW_BASE && id <= ID_HOTKEY_ROW_BASE + 2) {
            int slot = id - ID_HOTKEY_ROW_BASE;
            g_recordingHotkeyIdx = (g_recordingHotkeyIdx == slot) ? -1 : slot;
        } else if (id >= ID_BTN_HIST_EXPL_BASE && id < ID_BTN_HIST_EXPL_BASE + 20) {
            int idx = id - ID_BTN_HIST_EXPL_BASE;
            if (g_engine) {
                auto hist = g_engine->GetFileTransferHistory();
                if (idx >= 0 && idx < static_cast<int>(hist.size()) && !hist[idx].fullPath.empty()) {
                    std::wstring arg = L"/select,\"" + hist[idx].fullPath + L"\"";
                    ShellExecuteW(hwnd, L"open", L"explorer.exe", arg.c_str(), nullptr, SW_SHOWNORMAL);
                }
            }
        } else if (id >= ID_MODAL_WOL_BASE && id < ID_MODAL_WOL_BASE + 30) {
            int idx = id - ID_MODAL_WOL_BASE;
            if (g_engine && idx >= 0 && idx < static_cast<int>(g_trustedPcsCache.size())) {
                if (g_engine->SendWakeOnLanToTrustedPc(g_trustedPcsCache[idx])) {
                    ShowToast(Tr(L"Wake-on-LAN Paket gesendet", L"Wake-on-LAN packet sent"));
                } else {
                    ShowToast(Tr(L"Wake-on-LAN fehlgeschlagen", L"Wake-on-LAN failed"), true);
                }
            }
        } else if (id >= ID_MODAL_DEL_BASE && id < ID_MODAL_DEL_BASE + 30) {
            int idx = id - ID_MODAL_DEL_BASE;
            if (g_engine && idx >= 0 && idx < static_cast<int>(g_trustedPcsCache.size())) {
                if (g_engine->RemoveTrustedPcByKey(g_trustedPcsCache[idx].key)) {
                    g_trustedPcsCache = g_engine->GetTrustedPcs();
                }
            }
        }
        break;
    }
    InvalidateRect(hwnd, nullptr, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_wmShowExisting != 0 && msg == g_wmShowExisting) {
        ShowMainWindow(hwnd);
        return 0;
    }
    if (g_wmTaskbarCreated != 0 && msg == g_wmTaskbarCreated) {
        g_trayIconAdded = false;
        if (!AddTrayIcon(hwnd)) {
            g_trayRetryCount = 0;
            SetTimer(hwnd, TIMER_TRAY_RETRY, 1000, nullptr);
        }
        return 0;
    }

    if (g_recordingHotkeyIdx >= 0 && (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN)) {
        const uint32_t vk = static_cast<uint32_t>(wp);
        if (vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
            vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
            vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
            vk == VK_LWIN || vk == VK_RWIN) {
            return 0;
        }
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool alt = (GetKeyState(VK_MENU) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool win = ((GetKeyState(VK_LWIN) & 0x8000) != 0) || ((GetKeyState(VK_RWIN) & 0x8000) != 0);
        if (vk == VK_ESCAPE && !ctrl && !alt && !shift && !win) {
            g_recordingHotkeyIdx = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        s2p::HotkeyBinding nb{};
        nb.vk = vk;
        if (ctrl) nb.modifiers |= MOD_CONTROL;
        if (alt) nb.modifiers |= MOD_ALT;
        if (shift) nb.modifiers |= MOD_SHIFT;
        if (win) nb.modifiers |= MOD_WIN;

        if (g_recordingHotkeyIdx == 0) g_hotkeys.toggleKvm = nb;
        else if (g_recordingHotkeyIdx == 1) g_hotkeys.toggleConnect = nb;
        else if (g_recordingHotkeyIdx == 2) g_hotkeys.toggleDim = nb;

        g_recordingHotkeyIdx = -1;
        s2p::SaveSenderHotkeys(GetIniPath(), g_hotkeys);
        ApplySenderHotkeys(hwnd);
        ShowToast(Tr(L"Tastenkürzel gespeichert: ", L"Hotkey saved: ") + s2p::FormatHotkey(nb));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    switch (msg) {
    case WM_CREATE: {
        if (g_wmTaskbarCreated != 0) ChangeWindowMessageFilterEx(hwnd, g_wmTaskbarCreated, MSGFLT_ALLOW, nullptr);
        if (g_wmShowExisting != 0) ChangeWindowMessageFilterEx(hwnd, g_wmShowExisting, MSGFLT_ALLOW, nullptr);

        g_themeMode = std::clamp(LoadSetting(L"ThemeMode", 0), 0, 2);
        g_langMode = std::clamp(LoadSetting(L"Language", 0), 0, 2);
        s2p::lang::SetLangMode(g_langMode);
        g_activeProfile = static_cast<s2p::DesktopProfileId>(std::clamp(LoadSetting(L"ActiveProfile", 0), 0, 3));

        g_modeIdx = std::clamp(LoadSetting(L"ModeIdx", 0), 0, 3);
        g_streamAdvanced = (LoadSetting(L"StreamAdvanced", 0) != 0);
        g_codecIdx = std::clamp(LoadSetting(L"CodecIdx", 0), 0, 4);
        g_brIdx = s2p::ResolveSavedBitratePresetIndex(LoadSetting(L"BitrateMbps", -1), LoadSetting(L"BitrateIdx", -1));
        int savedFps = LoadSetting(L"FpsSetting", -1);
        g_fpsIdx = (savedFps >= 0) ? s2p::FindFpsPresetIndex(static_cast<uint32_t>(savedFps))
                                   : std::clamp(LoadSetting(L"FpsIdx", 0), 0, static_cast<int>(s2p::kFpsPresetCount) - 1);
        g_ipText = LoadLastIp();
        g_kvmEnabled = (LoadSetting(L"KvmEnabled", 1) != 0);
        g_clipboardEnabled = (LoadSetting(L"ClipboardSync", 1) != 0);
        g_audioEnabled = (LoadSetting(L"AudioEnabled", 1) != 0);
        g_dimSurface = (LoadSetting(L"DimSurfaceOnExternal", 0) != 0);
        g_lidBypass = (LoadSetting(L"LidCloseBypass", 1) != 0);
        g_autoConnect = (LoadSetting(L"AutoConnect", 1) != 0);
        g_autoReconnect = (LoadSetting(L"AutoReconnect", 1) != 0);
        g_allowRemote = (LoadSetting(L"AllowRemoteConnect", 1) != 0);
        g_autoUpdate = (LoadSetting(L"AutoUpdateCheck", 1) != 0);
        g_encryptionEnabled = (LoadSetting(L"EncryptionEnabled", 1) != 0);
        g_audioCompression = (LoadSetting(L"AudioCompression", 1) != 0);
        g_autoBatteryProfile = (LoadSetting(L"AutoBatteryProfile", 1) != 0);
        g_skippedUpdateTag = TrimWide(LoadSettingStr(L"SkippedUpdateTag"));
        g_autostart = s2p::IsAutostartEnabled(s2p::kAutostartSenderValueName);
        g_hotkeys = s2p::LoadSenderHotkeys(GetIniPath());

        if (g_engine) {
            g_engine->SetKvmEnabled(g_kvmEnabled);
            g_engine->SetClipboardEnabled(g_clipboardEnabled);
            g_engine->SetAudioEnabled(g_audioEnabled);
            g_engine->SetAudioCompression(g_audioCompression);
            g_engine->SetAllowRemoteConnect(g_allowRemote);
        }

        g_surface.Init(hwnd, ResolveDarkTheme());
        ApplySenderHotkeys(hwnd);
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, TIMER_TELEMETRY, 300, nullptr);
        SetTimer(hwnd, TIMER_BATTERY, 1500, nullptr);
        CheckBatteryProfileSwitch(hwnd);
        if (!AddTrayIcon(hwnd)) {
            g_trayRetryCount = 0;
            SetTimer(hwnd, TIMER_TRAY_RETRY, 1000, nullptr);
        }
        StartAsyncDiscovery();
        if (g_autoUpdate) {
            g_updateRetryCount = 0;
            g_nextPeriodicUpdateMs = GetTickCount64() + s2p::kAutoUpdatePeriodicIntervalMs;
            SetTimer(hwnd, TIMER_UPDATE_CHECK, s2p::kAutoUpdateInitialDelayMs, nullptr);
        }
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RenderSenderUi(hwnd, hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
        if (mmi) {
            UINT dpi = GetWindowDpiSafe(hwnd);
            RECT r{ 0, 0, DpiScale(static_cast<int>(kMinWinW), dpi), DpiScale(static_cast<int>(kMinWinH), dpi) };
            AdjustWindowRectExForDpi(&r, static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_STYLE)), FALSE, 0, dpi);
            mmi->ptMinTrackSize.x = r.right - r.left;
            mmi->ptMinTrackSize.y = r.bottom - r.top;
        }
        return 0;
    }

    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_DPICHANGED: {
        const RECT* suggested = reinterpret_cast<const RECT*>(lp);
        if (suggested) {
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_SETTINGCHANGE:
        if (g_themeMode == 0) {
            g_surface.ApplyTheme(hwnd, ResolveDarkTheme());
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        break;

    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN:
    case WM_LBUTTONUP:
    case WM_MOUSEWHEEL:
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_CHAR: {
        if (msg == WM_KEYDOWN && wp == VK_ESCAPE) {
            if (g_updateModalOpen && !g_updateInstalling) {
                g_dismissedUpdateTag = g_pendingUpdate.tagName;
                g_updateModalError.clear();
                g_updateModalOpen = false;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
            if (g_trustedModalOpen) {
                g_trustedModalOpen = false;
                InvalidateRect(hwnd, nullptr, FALSE);
                return 0;
            }
        }
        auto res = g_ui.HandleMessage(hwnd, msg, wp, lp, GetWindowDpiSafe(hwnd));
        if (res.clickedId != 0 || (res.dropdownId != 0 && res.dropdownIndex >= 0) || res.textSubmittedId != 0) {
            HandleUiClick(hwnd, res);
        } else if (res.needRepaint) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        if (res.handled) return 0;
        break;
    }

    case WM_DROPFILES: {
        HDROP hDrop = reinterpret_cast<HDROP>(wp);
        UINT count = DragQueryFileW(hDrop, 0xFFFFFFFFu, nullptr, 0);
        std::vector<std::wstring> files;
        files.reserve(count);
        for (UINT i = 0; i < count; ++i) {
            UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
            if (len > 0 && len < 32768) {
                std::wstring path(len, L'\0');
                DragQueryFileW(hDrop, i, path.data(), len + 1);
                files.push_back(std::move(path));
            }
        }
        DragFinish(hDrop);
        if (!files.empty() && g_engine) {
            if (!g_engine->IsConnected()) {
                ShowToast(Tr(L"Bitte zuerst mit dem PC verbinden", L"Please connect to PC first"), true);
            } else {
                size_t n = g_engine->SendFiles(files);
                if (n > 0) ShowToast(std::to_wstring(n) + Tr(L" Datei(en) eingereiht", L" file(s) queued"));
            }
        }
        return 0;
    }

    case WM_HOTKEY:
        if (wp == HOTKEY_ID_KVM) {
            g_kvmEnabled = !g_kvmEnabled;
            SaveSetting(L"KvmEnabled", g_kvmEnabled ? 1 : 0);
            if (g_engine) g_engine->SetKvmEnabled(g_kvmEnabled);
            ShowToast(g_kvmEnabled ? Tr(L"KVM aktiviert", L"KVM enabled") : Tr(L"KVM deaktiviert", L"KVM disabled"));
        } else if (wp == HOTKEY_ID_CONNECT) {
            OnToggleConnect();
        } else if (wp == HOTKEY_ID_DIM) {
            g_dimSurface = !g_dimSurface;
            g_dimSuppressAuto = false;
            SaveSetting(L"DimSurfaceOnExternal", g_dimSurface ? 1 : 0);
            if (g_engine) SyncSurfacePowerAndDim(g_engine->GetStatus());
        }
        return 0;

    case WM_POWERBROADCAST:
        if (wp == PBT_APMPOWERSTATUSCHANGE) {
            CheckBatteryProfileSwitch(hwnd);
        }
        return TRUE;

    case WM_TIMER:
        s2p::Logger::Instance().TouchUiHeartbeat();
        if (wp == TIMER_BATTERY) {
            CheckBatteryProfileSwitch(hwnd);
            return 0;
        }
        if (wp == TIMER_TRAY_RETRY) {
            ++g_trayRetryCount;
            if (AddTrayIcon(hwnd) || g_trayRetryCount >= 60) {
                KillTimer(hwnd, TIMER_TRAY_RETRY);
            }
            return 0;
        }
        if (wp == TIMER_UPDATE_CHECK) {
            KillTimer(hwnd, TIMER_UPDATE_CHECK);
            if (g_autoUpdate && !g_closing.load() && !g_updateInstalling) {
                StartAsyncUpdateCheck(false);
            }
            return 0;
        }
        if (wp == TIMER_TELEMETRY && g_engine) {
            auto st = g_engine->GetStatus();
            if (g_wasConnected && !st.connected) {
                g_dimOverlay.Hide(false);
                g_lidGuard.Restore(GetIniPath());
                if (!g_userManualDisconnect && !st.authRejected && !st.versionMismatch &&
                    !st.remoteStopped && g_autoReconnect && !TrimWide(g_ipText).empty() && !g_closing.load()) {
                    g_reconnectArmed = true;
                    g_reconnectStep = 0;
                    g_nextReconnectTick = GetTickCount64() + kReconnectBackoffsMs[0];
                }
            } else if (st.connected) {
                g_reconnectArmed = false;
                g_reconnectStep = 0;
                g_userManualDisconnect = false;
            }
            g_wasConnected = st.connected;
            SyncSurfacePowerAndDim(st);

            // Update tray tooltip if changed
            std::wstring tip = st.connected
                ? (L"Screen2PC: " + (st.peerName.empty() ? L"Verbunden" : st.peerName))
                : L"Screen2PC Sender (Laptop)";
            if (g_trayIconAdded && tip != g_lastTrayTip) {
                g_lastTrayTip = tip;
                wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
                Shell_NotifyIconW(NIM_MODIFY, &g_nid);
            }

            // Sample sparklines
            const uint64_t nowMs = GetTickCount64();
            if (nowMs - g_lastSparkSampleMs >= 320) {
                g_lastSparkSampleMs = nowMs;
                float fps = 0.0f, mbps = 0.0f, enc = 0.0f, jit = 0.0f;
                if (!st.streams.empty()) {
                    for (const auto& s : st.streams) {
                        fps = std::max(fps, static_cast<float>(s.fps));
                        mbps += static_cast<float>(s.mbps);
                        enc += static_cast<float>(s.avgEncodeMs);
                    }
                    enc /= static_cast<float>(st.streams.size());
                    jit = static_cast<float>(st.streams[0].networkJitterMs);
                }
                PushSample(g_histFps, fps);
                PushSample(g_histMbps, mbps);
                PushSample(g_histEncMs, enc);
                PushSample(g_histJitterMs, jit);
            }

            if (g_reconnectArmed && !st.connected && !g_engine->IsDisconnecting() &&
                !g_connectBusy.load() && !g_connectThreadRunning.load() &&
                !g_closing.load() && !g_userManualDisconnect && g_autoReconnect &&
                GetTickCount64() >= g_nextReconnectTick) {
                StartConnectAttempt(g_ipText, false);
            }

            if (g_autoUpdate && g_nextPeriodicUpdateMs != 0 && nowMs >= g_nextPeriodicUpdateMs &&
                !g_updateBusy.load() && !g_updateInstalling && !g_closing.load()) {
                g_nextPeriodicUpdateMs = nowMs + s2p::kAutoUpdatePeriodicIntervalMs;
                g_updateRetryCount = 0;
                StartAsyncUpdateCheck(false);
            }

            if (IsWindowVisible(hwnd)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
        return 0;

    case WM_DISCOVERY_DONE: {
        auto* found = reinterpret_cast<std::vector<s2p::DiscoveredPeer>*>(lp);
        if (found) {
            g_peers = *found;
            delete found;
        } else {
            g_peers.clear();
        }
        g_scanning = false;

        const std::wstring curIpW = TrimWide(g_ipText);
        const std::wstring savedIpW = TrimWide(LoadLastIp());
        int matchedCur = -1, matchedSaved = -1, firstCompat = -1;
        for (size_t i = 0; i < g_peers.size(); ++i) {
            const std::wstring pIpW = s2p::Utf8ToWide(g_peers[i].ip);
            if (firstCompat < 0 && !g_peers[i].versionMismatch) firstCompat = static_cast<int>(i);
            if (!curIpW.empty() && pIpW == curIpW) matchedCur = static_cast<int>(i);
            if (!savedIpW.empty() && pIpW == savedIpW) matchedSaved = static_cast<int>(i);
        }
        if (!g_peers.empty()) {
            g_selectedPeerIdx = (matchedCur >= 0) ? matchedCur : ((matchedSaved >= 0) ? matchedSaved : (firstCompat >= 0 ? firstCompat : 0));
            if (curIpW.empty()) {
                g_ipText = s2p::Utf8ToWide(g_peers[g_selectedPeerIdx].ip);
            }
        } else {
            g_selectedPeerIdx = -1;
        }

        if (!g_initialAutoConnectHandled) {
            g_initialAutoConnectHandled = true;
            if (g_autoConnect && !g_userManualAction && g_engine && !g_engine->IsConnected() &&
                !g_connectBusy.load() && !g_closing.load()) {
                std::wstring targetIpW;
                if (matchedSaved >= 0 && !g_peers[matchedSaved].versionMismatch) targetIpW = s2p::Utf8ToWide(g_peers[matchedSaved].ip);
                else if (!savedIpW.empty()) targetIpW = savedIpW;
                else if (firstCompat >= 0) targetIpW = s2p::Utf8ToWide(g_peers[firstCompat].ip);
                if (!targetIpW.empty()) {
                    g_ipText = targetIpW;
                    StartConnectAttempt(targetIpW, false);
                }
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_SHOW_PIN_PROMPT: {
        auto* holder = reinterpret_cast<std::shared_ptr<SenderPinRequest>*>(lp);
        std::shared_ptr<SenderPinRequest> req;
        if (holder) { req = *holder; delete holder; }
        if (req && !g_closing.load()) OpenPinPromptWindow(hwnd, req);
        return 0;
    }

    case WM_APP_DIM_DISMISSED:
        g_dimSuppressAuto = true;
        g_dimSurface = false;
        SaveSetting(L"DimSurfaceOnExternal", 0);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_APP_HUD_SYNC: {
        auto* hmsg = reinterpret_cast<HudControlMsg*>(lp);
        if (hmsg) {
            if (hmsg->profileId <= 3) {
                g_activeProfile = static_cast<s2p::DesktopProfileId>(hmsg->profileId);
                SaveSetting(L"ActiveProfile", static_cast<int>(hmsg->profileId));
            }
            if (hmsg->codec == s2p::CodecType::Auto || hmsg->codec == s2p::CodecType::H264 ||
                hmsg->codec == s2p::CodecType::HEVC || hmsg->codec == s2p::CodecType::HEVC10 ||
                hmsg->codec == s2p::CodecType::DeltaLossless) {
                g_codecIdx = IdxFromCodec(hmsg->codec);
                SaveSetting(L"CodecIdx", g_codecIdx);
            }
            if (hmsg->targetFps != 0xFFFFFFFFu) {
                g_fpsIdx = s2p::FindFpsPresetIndex(hmsg->targetFps);
                SaveSetting(L"FpsSetting", static_cast<int>(hmsg->targetFps));
                SaveSetting(L"FpsIdx", g_fpsIdx);
                g_streamAdvanced = (hmsg->targetFps > 0);
                SaveSetting(L"StreamAdvanced", g_streamAdvanced ? 1 : 0);
            }
            if (hmsg->audioControl == 1) { g_audioEnabled = true; SaveSetting(L"AudioEnabled", 1); }
            else if (hmsg->audioControl == 2) { g_audioEnabled = false; SaveSetting(L"AudioEnabled", 0); }

            if (hmsg->dimControl == 1) { g_dimSurface = true; g_dimSuppressAuto = false; SaveSetting(L"DimSurfaceOnExternal", 1); }
            else if (hmsg->dimControl == 2) { g_dimSurface = false; SaveSetting(L"DimSurfaceOnExternal", 0); }

            if (hmsg->profileId == static_cast<uint8_t>(s2p::DesktopProfileId::BatteryMobile) && g_modeIdx != 1) {
                g_modeIdx = 1;
                SaveSetting(L"ModeIdx", 1);
                if (g_engine && g_engine->IsConnected()) SwitchDisplayModeWhileConnected();
            }
            if (g_engine) SyncSurfacePowerAndDim(g_engine->GetStatus());
            delete hmsg;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_CONNECT_DONE:
        if (g_engine && !g_closing.load()) {
            auto st = g_engine->GetStatus();
            if (!st.connected && g_reconnectArmed) {
                if (st.authRejected || st.versionMismatch || st.remoteStopped || g_userManualDisconnect) {
                    g_reconnectArmed = false;
                } else {
                    g_reconnectStep = std::min<int>(g_reconnectStep + 1, static_cast<int>(_countof(kReconnectBackoffsMs)) - 1);
                    g_nextReconnectTick = GetTickCount64() + kReconnectBackoffsMs[g_reconnectStep];
                }
            }
            if (!st.connected && st.versionMismatch && !g_versionMismatchPrompted) {
                g_versionMismatchPrompted = true;
                ShowMainWindow(hwnd);
                std::wostringstream msg;
                msg << st.lastError << L"\r\n\r\n"
                    << Tr(L"Möchtest du jetzt auf GitHub nach der aktuellen Version suchen?",
                          L"Check GitHub for the latest version now?");
                if (MessageBoxW(hwnd, msg.str().c_str(), Tr(L"Screen2PC Versionskonflikt", L"Screen2PC Version Mismatch"),
                                MB_YESNO | MB_ICONWARNING) == IDYES) {
                    StartAsyncUpdateCheck(true);
                }
            }
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_UPDATE_CHECK_DONE: {
        auto* res = reinterpret_cast<UpdateCheckResult*>(lp);
        g_updateBusy = false;
        if (res && !g_closing.load()) {
            if (res->info.valid) {
                g_updateRetryCount = 0;
                if (g_autoUpdate) {
                    g_nextPeriodicUpdateMs = GetTickCount64() + s2p::kAutoUpdatePeriodicIntervalMs;
                }
                if (res->info.updateAvailable) {
                    g_pendingUpdate = res->info;
                    if (res->userInitiated ||
                        (!g_updateModalOpen && s2p::ShouldAutoPromptUpdate(res->info, g_skippedUpdateTag, g_dismissedUpdateTag))) {
                        OpenUpdateModal(hwnd, res->info, true);
                    }
                } else {
                    g_pendingUpdate = s2p::UpdateReleaseInfo{};
                    if (res->userInitiated) {
                        const std::wstring upToDateMsg = Tr(L"Screen2PC ist aktuell (v", L"Screen2PC is up to date (v") +
                                                         s2p::FormatAppVersion(s2p::CurrentAppVersion()) + L")";
                        ShowToast(upToDateMsg);
                        if (!IsWindowVisible(hwnd) && g_trayIconAdded) {
                            g_nid.uFlags = NIF_INFO;
                            g_nid.dwInfoFlags = NIIF_INFO;
                            wcscpy_s(g_nid.szInfoTitle, L"Screen2PC Update");
                            wcsncpy_s(g_nid.szInfo, upToDateMsg.c_str(), _TRUNCATE);
                            Shell_NotifyIconW(NIM_MODIFY, &g_nid);
                            g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
                        }
                    }
                }
            } else {
                if (res->userInitiated) {
                    const std::wstring failMsg = Tr(L"Update-Prüfung fehlgeschlagen", L"Update check failed");
                    ShowToast(failMsg, true);
                    if (!IsWindowVisible(hwnd) && g_trayIconAdded) {
                        g_nid.uFlags = NIF_INFO;
                        g_nid.dwInfoFlags = NIIF_WARNING;
                        wcscpy_s(g_nid.szInfoTitle, L"Screen2PC Update");
                        wcsncpy_s(g_nid.szInfo, failMsg.c_str(), _TRUNCATE);
                        Shell_NotifyIconW(NIM_MODIFY, &g_nid);
                        g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
                    }
                } else if (g_autoUpdate) {
                    const uint32_t delayMs = s2p::NextAutoUpdateRetryDelayMs(g_updateRetryCount);
                    if (delayMs > 0) {
                        ++g_updateRetryCount;
                        s2p::Logger::Instance().Log(
                            s2p::LogLevel::Info, "Updater",
                            L"Startup update check failed; retrying in " + std::to_wstring(delayMs / 1000u) +
                            L"s (attempt " + std::to_wstring(g_updateRetryCount) + L"): " + res->info.error);
                        SetTimer(hwnd, TIMER_UPDATE_CHECK, delayMs, nullptr);
                    }
                }
            }
        }
        delete res;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_UPDATE_DL_DONE: {
        auto* dlRes = reinterpret_cast<UpdateDownloadResult*>(lp);
        g_updateBusy = false;
        g_updateInstalling = false;
        if (dlRes && dlRes->ok) {
            delete dlRes;
            DestroyWindow(hwnd);
            return 0;
        }
        if (dlRes && !g_closing.load()) {
            g_updateModalError = Tr(L"Update konnte nicht gestartet werden:\n",
                                    L"Failed to start update:\n") + dlRes->error;
            g_updateModalOpen = true;
            ShowMainWindow(hwnd, true);
        }
        delete dlRes;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_COMMAND: {
        const int cmd = LOWORD(wp);
        if (cmd == IDM_SHOW) ShowMainWindow(hwnd);
        else if (cmd == IDM_TOGGLE) OnToggleConnect();
        else if (cmd >= IDM_PROFILE_BASE + 1 && cmd <= IDM_PROFILE_BASE + 3) {
            ApplyDesktopProfileUi(static_cast<s2p::DesktopProfileId>(cmd - IDM_PROFILE_BASE));
        }
        else if (cmd == IDM_OPEN_LOG) ShellExecuteW(hwnd, L"open", s2p::Logger::Instance().GetLogPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (cmd == IDM_OPEN_LOGDIR) ShellExecuteW(hwnd, L"open", s2p::Logger::Instance().GetLogDirectory().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        else if (cmd == IDM_CHECK_UPDATE) {
            if (g_pendingUpdate.valid && g_pendingUpdate.updateAvailable) {
                OpenUpdateModal(hwnd, g_pendingUpdate, true);
            } else {
                StartAsyncUpdateCheck(true);
            }
        }
        else if (cmd == IDM_EXIT) DestroyWindow(hwnd);
        return 0;
    }

    case WM_TRAYICON:
        if (lp == WM_LBUTTONDBLCLK) ShowMainWindow(hwnd);
        else if (lp == WM_RBUTTONUP) ShowTrayMenu(hwnd);
        else if (lp == NIN_BALLOONUSERCLICK) {
            ShowMainWindow(hwnd, true);
            if (g_pendingUpdate.valid && g_pendingUpdate.updateAvailable) {
                OpenUpdateModal(hwnd, g_pendingUpdate, false);
            }
        }
        return 0;

    case WM_REMOTE_CONNECT_REQ: {
        auto* req = reinterpret_cast<RemoteConnectRequestMsg*>(lp);
        if (req && !g_closing.load() && g_engine && !g_engine->IsConnected() && !g_connectBusy.load()) {
            std::wstring ipW = s2p::Utf8ToWide(req->pcIp);
            if (!ipW.empty()) {
                g_ipText = ipW;
                SaveLastIp(ipW);
                StartConnectAttempt(ipW, false);
            }
        }
        delete req;
        return 0;
    }

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_QUERYENDSESSION:
        return TRUE;

    case WM_ENDSESSION:
        if (wp) DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        s2p::Logger::Instance().StopUiWatchdog();
        g_closing = true;
        g_reconnectArmed = false;
        KillTimer(hwnd, TIMER_TELEMETRY);
        KillTimer(hwnd, TIMER_TRAY_RETRY);
        KillTimer(hwnd, TIMER_UPDATE_CHECK);
        KillTimer(hwnd, TIMER_BATTERY);
        UnregisterHotKey(hwnd, HOTKEY_ID_KVM);
        UnregisterHotKey(hwnd, HOTKEY_ID_CONNECT);
        UnregisterHotKey(hwnd, HOTKEY_ID_DIM);
        g_dimOverlay.Hide(false);
        g_lidGuard.Restore(GetIniPath());
        CancelActivePinPrompt();
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayIconAdded = false;
        if (g_engine) {
            g_engine->StopRemoteConnectListener();
            g_engine->SignalStop();
        }
        if (g_connectThread.joinable()) g_connectThread.join();
        if (g_scanThread.joinable()) g_scanThread.join();
        if (g_updateThread.joinable()) g_updateThread.join();
        if (g_engine) g_engine->Disconnect();
        g_surface.Shutdown();
        s2p::Logger::Instance().Flush();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, PWSTR lpCmdLine, int nCmdShow) {
    if (s2p::HasCliFlag(lpCmdLine, L"--install-autostart")) {
        return s2p::SetAutostartEnabled(true, s2p::kAutostartSenderValueName) ? 0 : 1;
    }
    if (s2p::HasCliFlag(lpCmdLine, L"--uninstall-autostart")) {
        return s2p::SetAutostartEnabled(false, s2p::kAutostartSenderValueName) ? 0 : 1;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    const bool startInTray = s2p::HasTrayLaunchFlag(lpCmdLine);
    g_wmShowExisting = RegisterWindowMessageW(L"Screen2PC_Sender_ShowWindow");
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    HANDLE hSingleMutex = CreateMutexW(nullptr, FALSE, L"Local\\Screen2PC_Sender_SingleInstance");
    if (hSingleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!startInTray) {
            HWND existing = nullptr;
            for (int i = 0; i < 10; ++i) {
                existing = FindWindowW(L"Screen2PCSenderWnd", nullptr);
                if (existing) break;
                Sleep(50);
            }
            if (existing && g_wmShowExisting != 0) PostMessageW(existing, g_wmShowExisting, 0, 0);
        }
        CloseHandle(hSingleMutex);
        CoUninitialize();
        timeEndPeriod(1);
        return 0;
    }

    s2p::RefreshAutostartPathIfNeeded(s2p::kAutostartSenderValueName);
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    s2p::Logger::Instance().Init(L"Screen2PC_Sender.log");
    s2p::Logger::Instance().InstallCrashHandler();
    s2p::Logger::Instance().TouchUiHeartbeat();
    s2p::Logger::Instance().StartUiWatchdog(2000);

    s2p::LidCloseGuard::RecoverStaleStateOnStartup(GetIniPath());
    if (s2p::VirtualDisplayCtl::IsDriverActive()) {
        s2p::VirtualDisplayCtl::ClearMonitors();
    } else {
        s2p::VirtualDisplayCtl::DeleteConfigFile();
    }

    s2p::WinsockGuard wsa;
    if (!wsa.Ok()) {
        if (!startInTray) {
            MessageBoxW(nullptr, L"Winsock2 Initialisierung fehlgeschlagen.", L"Screen2PC Sender", MB_ICONERROR);
        }
        if (hSingleMutex) CloseHandle(hSingleMutex);
        CoUninitialize();
        timeEndPeriod(1);
        return 1;
    }

    s2p::SenderEngine engine;
    g_engine = &engine;
    engine.SetConfigIniPath(GetIniPath());
    const bool allowRemoteInit = (LoadSetting(L"AllowRemoteConnect", 1) != 0);
    engine.SetAllowRemoteConnect(allowRemoteInit);
    engine.SetRemoteConnectCallback([](const std::string& pcIp, const std::wstring& pcName) {
        if (g_closing.load() || !g_hwnd || !IsWindow(g_hwnd)) return;
        auto* msg = new RemoteConnectRequestMsg{ pcIp, pcName };
        if (!PostMessageW(g_hwnd, WM_REMOTE_CONNECT_REQ, 0, reinterpret_cast<LPARAM>(msg))) {
            delete msg;
        }
    });
    engine.SetHudStreamControlCallback([](s2p::CodecType codec, uint32_t targetFps,
                                          uint8_t profileId, uint8_t audioControl, uint8_t dimControl) {
        if (g_closing.load() || !g_hwnd || !IsWindow(g_hwnd)) return;
        auto* msg = new HudControlMsg{ codec, targetFps, profileId, audioControl, dimControl };
        if (!PostMessageW(g_hwnd, WM_APP_HUD_SYNC, 0, reinterpret_cast<LPARAM>(msg))) {
            delete msg;
        }
    });
    engine.StartRemoteConnectListener();
    if (allowRemoteInit) EnsureSenderRemoteFirewallRuleAsync();

    engine.SetPinPromptCallback([](const std::wstring& pcName,
                                   const std::string& pcIp,
                                   const s2p::AppVersionTuple& pcVersion,
                                   uint8_t remainingAttempts,
                                   const std::wstring& message,
                                   std::string& outPin) -> bool {
        if (g_closing.load() || !g_hwnd || !IsWindow(g_hwnd)) return false;
        auto req = std::make_shared<SenderPinRequest>();
        req->pcName = pcName;
        req->pcIp = pcIp;
        req->pcVersion = pcVersion;
        req->remainingAttempts = remainingAttempts;
        req->message = message;
        {
            std::lock_guard<std::mutex> lk(g_pinReqMutex);
            g_activePinReq = req;
        }
        auto* holder = new std::shared_ptr<SenderPinRequest>(req);
        if (!PostMessageW(g_hwnd, WM_SHOW_PIN_PROMPT, 0, reinterpret_cast<LPARAM>(holder))) {
            delete holder;
            std::lock_guard<std::mutex> lk(g_pinReqMutex);
            if (g_activePinReq == req) g_activePinReq.reset();
            return false;
        }
        {
            std::unique_lock<std::mutex> lk(req->mtx);
            while (!req->done && !req->canceled && !g_closing.load()) {
                req->cv.wait_for(lk, std::chrono::milliseconds(100));
            }
        }
        {
            std::lock_guard<std::mutex> lk(g_pinReqMutex);
            if (g_activePinReq == req) g_activePinReq.reset();
        }
        if (g_closing.load() || req->canceled || !req->submitted) return false;
        outPin = req->outPin;
        return true;
    });

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = s2p::LoadAppLargeIcon(hInst);
    wc.hIconSm = s2p::LoadAppSmallIcon(hInst);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"Screen2PCSenderWnd";
    RegisterClassExW(&wc);

    std::wstring title = L"Screen2PC v" + s2p::FormatAppVersion(s2p::CurrentAppVersion()) + L" · Laptop";
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    UINT sysDpi = GetDpiForSystem();
    if (sysDpi < 72) sysDpi = 96;
    RECT wr{ 0, 0, DpiScale(static_cast<int>(kDefaultWinW), sysDpi), DpiScale(static_cast<int>(kDefaultWinH), sysDpi) };
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, sysDpi);

    g_hwnd = CreateWindowExW(
        0, wc.lpszClassName, title.c_str(), style,
        CW_USEDEFAULT, CW_USEDEFAULT, wr.right - wr.left, wr.bottom - wr.top,
        nullptr, nullptr, hInst, nullptr);

    if (g_hwnd) {
        UINT realDpi = GetWindowDpiSafe(g_hwnd);
        if (realDpi != sysDpi) {
            RECT r2{ 0, 0, DpiScale(static_cast<int>(kDefaultWinW), realDpi), DpiScale(static_cast<int>(kDefaultWinH), realDpi) };
            AdjustWindowRectExForDpi(&r2, style, FALSE, 0, realDpi);
            SetWindowPos(g_hwnd, nullptr, 0, 0, r2.right - r2.left, r2.bottom - r2.top,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
    }

    if (!startInTray && g_hwnd) {
        ShowWindow(g_hwnd, (nCmdShow == SW_HIDE) ? SW_SHOW : nCmdShow);
        UpdateWindow(g_hwnd);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (g_pinPromptWnd && IsWindow(g_pinPromptWnd) && IsDialogMessageW(g_pinPromptWnd, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    g_dimOverlay.Hide(false);
    g_lidGuard.Restore(GetIniPath());
    engine.Disconnect();
    if (hSingleMutex) CloseHandle(hSingleMutex);
    CoUninitialize();
    timeEndPeriod(1);
    return 0;
}
