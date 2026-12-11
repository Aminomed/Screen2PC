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
#include <cmath>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../common/AppIcon.h"
#include "../common/AudioStream.h"
#include "../common/Autostart.h"
#include "../common/ColorProfile.h"
#include "../common/D2DUi.h"
#include "../common/DesktopProfiles.h"
#include "../common/DiagnosticBundle.h"
#include "../common/DisplayTopology.h"
#include "../common/Hotkeys.h"
#include "../common/KvmInput.h"
#include "../common/Lang.h"
#include "../common/Logger.h"
#include "../common/NetSocket.h"
#include "../common/NetworkQuality.h"
#include "../common/Pairing.h"
#include "../common/UiTheme.h"
#include "../common/Updater.h"
#include "../common/WakeOnLan.h"
#include "ReceiverEngine.h"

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

constexpr UINT WM_TRAYICON            = WM_APP + 10;
constexpr UINT WM_UPDATE_CHECK_DONE   = WM_APP + 11;
constexpr UINT WM_UPDATE_DL_DONE      = WM_APP + 12;
constexpr UINT WM_DISCONNECT_DONE     = WM_APP + 13;
constexpr UINT WM_PIN_SHOW            = WM_APP + 14;
constexpr UINT WM_PIN_DISMISS         = WM_APP + 15;
constexpr UINT WM_VERSION_MISMATCH    = WM_APP + 16;
constexpr UINT WM_REMOTE_PROBE_DONE   = WM_APP + 17;
constexpr UINT WM_REMOTE_CONNECT_DONE = WM_APP + 18;
constexpr UINT WM_APP_HUD_SYNC        = WM_APP + 19;

constexpr UINT_PTR TIMER_TELEMETRY    = 1;
constexpr UINT_PTR TIMER_TRAY_RETRY   = 2;
constexpr UINT_PTR TIMER_UPDATE_CHECK = 3;

// D2DUi Control IDs
constexpr int ID_NAV_BASE           = 100; // 100..104
constexpr int ID_PROFILE_BASE       = 110; // 111..113

constexpr int ID_DROP_LAPTOPS       = 120;
constexpr int ID_BTN_PROBE          = 121;
constexpr int ID_BTN_REMOTE_CONN    = 122;
constexpr int ID_BTN_WOL            = 123;
constexpr int ID_BTN_SHOW_STREAMS   = 124;
constexpr int ID_BTN_DISCONN        = 125;

constexpr int ID_TOG_AUDIO          = 130;
constexpr int ID_TOG_AUDIO_MUTE     = 131;
constexpr int ID_SLD_AUDIO_VOL      = 132;
constexpr int ID_DROP_AUDIO_DEV     = 133;
constexpr int ID_TOG_SMOOTH         = 134;
constexpr int ID_TOG_KVM            = 135;
constexpr int ID_TOG_FULLSCR        = 136;

constexpr int ID_MON_CARD_BASE      = 140; // 140..147
constexpr int ID_TOG_CLR_HDR        = 150;
constexpr int ID_SLD_CLR_BRIGHT     = 151;
constexpr int ID_SLD_CLR_CONTRAST   = 152;
constexpr int ID_SLD_CLR_GAMMA      = 153;
constexpr int ID_SLD_CLR_SAT        = 154;
constexpr int ID_SLD_CLR_RED        = 155;
constexpr int ID_SLD_CLR_GREEN      = 156;
constexpr int ID_SLD_CLR_BLUE       = 157;
constexpr int ID_BTN_CLR_RESET      = 158;

constexpr int ID_DROP_ZONE          = 170;
constexpr int ID_BTN_SENDFILES      = 171;
constexpr int ID_BTN_SENDFOLDERS    = 172;
constexpr int ID_BTN_OPENDL         = 173;
constexpr int ID_BTN_CANCELFILE     = 174;
constexpr int ID_BTN_CLEAR_HIST     = 175;
constexpr int ID_BTN_HIST_EXPL_BASE = 180; // 180..199

constexpr int ID_DROP_EDGE_KVM      = 200;
constexpr int ID_SLD_MOUSE_SPEED    = 201;
constexpr int ID_SLD_SCROLL_SPEED   = 202;
constexpr int ID_TOG_CLIPBOARD      = 203;
constexpr int ID_TOG_HUD_VISIBLE    = 204;
constexpr int ID_TOG_HUD_AUTOHIDE   = 205;
constexpr int ID_DROP_KVM_KB        = 206;
constexpr int ID_HOTKEY_ROW_BASE    = 210; // 210..214
constexpr int ID_BTN_HK_RESET       = 215;

constexpr int ID_DROP_THEME         = 220;
constexpr int ID_DROP_LANG          = 221;
constexpr int ID_TOG_AUTOSTART      = 222;
constexpr int ID_TOG_AUTOUPDATE     = 223;
constexpr int ID_BTN_UPDATE         = 224;
constexpr int ID_BTN_FIREWALL       = 225;
constexpr int ID_BTN_TRUSTED        = 226;
constexpr int ID_TOG_ENCRYPT        = 227;

constexpr int ID_BTN_OPEN_LOGDIR    = 240;
constexpr int ID_BTN_OPEN_LOG       = 241;
constexpr int ID_BTN_COPY_LOG       = 242;
constexpr int ID_BTN_DIAG_ZIP       = 243;
constexpr int ID_EDGE_MAP_BASE      = 250; // 250..254 (Off, Left, Right, Top, Bottom)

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

// Non-blocking Pin Popup Win32 controls
constexpr int IDC_PINP_TITLE        = 601;
constexpr int IDC_PINP_INFO         = 602;
constexpr int IDC_PINP_CODE         = 603;
constexpr int IDC_PINP_CHK_REMEMBER = 604;
constexpr int IDC_PINP_BTN_REJECT   = 605;

// Global panic-release hotkey ID (hook-free RegisterHotKey)
constexpr int HOTKEY_ID_PANIC_RELEASE = 1001;

// Tray menu IDs
constexpr int IDM_SHOW                = 3001;
constexpr int IDM_EXIT                = 3002;
constexpr int IDM_CHECK_UPDATE        = 3003;
constexpr int IDM_OPEN_LOG            = 3004;
constexpr int IDM_OPEN_LOGDIR         = 3005;
constexpr int IDM_SHOW_STREAMS        = 3006;
constexpr int IDM_PROFILE_BASE        = 3010; // 3011..3013
constexpr int IDM_REMOTE_CONNECT_BASE = 3100;
constexpr int kMaxTrayRemoteLaptops   = 12;

constexpr float kDefaultWinW = 940.0f;
constexpr float kDefaultWinH = 650.0f;
constexpr float kMinWinW     = 780.0f;
constexpr float kMinWinH     = 520.0f;
constexpr int   kPinPopBaseW = 430;
constexpr int   kPinPopBaseH = 258;

struct UpdateCheckResult {
    s2p::UpdateReleaseInfo info;
    bool userInitiated = false;
};

struct UpdateDownloadResult {
    bool ok = false;
    std::wstring error;
};

struct VersionMismatchNotice {
    uint16_t remoteProtoVer = 0;
    s2p::AppVersionTuple remoteAppVer{};
    std::wstring message;
};

struct RemoteConnectDoneMsg {
    s2p::RemoteConnectTriggerResult result;
    bool fromTray = false;
};

s2p::ReceiverEngine* g_engine = nullptr;
HWND g_hwnd = nullptr;
HWND g_pinPopupWnd = nullptr;
HFONT g_pinPopFont = nullptr;
HFONT g_pinPopBigFont = nullptr;
s2p::ui::ThemePalette g_pinTheme;

s2p::d2d::D2DWindowSurface g_surface;
s2p::d2d::D2DUiContext g_ui;

int g_activeTab = 0; // 0=Dashboard, 1=Monitore, 2=Transfer, 3=Settings, 4=Diagnostics
int g_themeMode = 0; // 0=System, 1=Dark, 2=Light
int g_langMode = 0;  // 0=Auto, 1=DE, 2=EN
s2p::DesktopProfileId g_activeProfile = s2p::DesktopProfileId::Custom;

// Preferences & Live UI state
bool g_startFullscreen = true;
bool g_clipboardEnabled = true;
bool g_kvmEnabled = true;
bool g_hudVisible = true;
bool g_hudAutoHide = false;
bool g_smoothVSync = false;
bool g_audioEnabled = true;
bool g_audioMuted = false;
uint32_t g_audioVolumePct = 100;
std::wstring g_audioOutputDeviceId;
std::vector<s2p::AudioOutputDevice> g_audioDevices;
s2p::EdgeKvmMode g_edgeKvmMode = s2p::EdgeKvmMode::Off;
uint32_t g_mouseSpeedPct = 150;
uint32_t g_scrollSpeedPct = 200;
bool g_encryptionEnabled = true;
s2p::KvmKeyboardMode g_kvmKbMode = s2p::KvmKeyboardMode::ScancodeLaptop;
bool g_autoUpdate = true;
bool g_autostart = false;

s2p::ReceiverHotkeys g_hotkeys{};
int g_recordingHotkeyIdx = -1; // -1 none, 0..4 slot

uint32_t g_selectedColorMon = 0;
bool g_colorIniDirty = false;
bool g_audioVolIniDirty = false;
bool g_kvmSpeedIniDirty = false;

// Trusted laptops / Remote connect
bool g_trustedModalOpen = false;
std::vector<s2p::TrustedDeviceEntry> g_trustedCache;
std::vector<s2p::TrustedDeviceEntry> g_remoteLaptops;
std::vector<s2p::RemoteLaptopProbeResult> g_remoteProbeCache;
int g_selectedLaptopIdx = 0;
std::wstring g_remoteStatusBanner;
uint64_t g_remoteStatusUntilMs = 0;

// Dropdown anchors recorded per render
D2D1_RECT_F g_rcDropLaptops{};
D2D1_RECT_F g_rcDropAudioDev{};
D2D1_RECT_F g_rcDropEdgeKvm{};
D2D1_RECT_F g_rcDropKvmKb{};
D2D1_RECT_F g_rcDropTheme{};
D2D1_RECT_F g_rcDropLang{};

// Sparklines history
std::vector<float> g_histFps(36, 0.0f);
std::vector<float> g_histMbps(36, 0.0f);
std::vector<float> g_histDecMs(36, 0.0f);
std::vector<float> g_histJitterMs(36, 0.0f);
uint64_t g_lastSparkSampleMs = 0;

// Toast
std::wstring g_toastMsg;
uint64_t g_toastUntilMs = 0;
bool g_toastError = false;

// Tray & async workers
NOTIFYICONDATAW g_nid{};
bool g_trayIconAdded = false;
int g_trayRetryCount = 0;
std::wstring g_lastTrayTip;
UINT g_wmShowExisting = 0;
UINT g_wmTaskbarCreated = 0;

std::thread g_disconnThread;
std::thread g_updateThread;
std::thread g_remoteProbeThread;
std::thread g_remoteConnectThread;
std::atomic<bool> g_closing{false};
std::atomic<bool> g_disconnBusy{false};
std::atomic<bool> g_updateBusy{false};
std::atomic<bool> g_remoteProbeBusy{false};
std::atomic<bool> g_remoteConnectBusy{false};
bool g_updateModalOpen = false;
bool g_updateInstalling = false;
std::wstring g_updateModalError;
std::wstring g_skippedUpdateTag;
std::wstring g_dismissedUpdateTag;
int g_updateRetryCount = 0;
uint64_t g_nextPeriodicUpdateMs = 0;
bool g_verPromptOpen = false;
uint64_t g_lastVerPromptTick = 0;
s2p::UpdateReleaseInfo g_pendingUpdate{};

std::shared_ptr<s2p::PinPopupSession> g_activePinSession;
bool g_lastSessionActiveUi = false;
uint32_t g_lastNotifiedBatchId = 0;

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

std::wstring GetReceiverIniPath() {
    wchar_t buf[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", buf, MAX_PATH);
    std::wstring dir = (n > 0 && n < MAX_PATH) ? std::wstring(buf) + L"\\Screen2PC" : L".";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\receiver.ini";
}

bool LoadBoolPref(const wchar_t* key, int defVal) {
    return GetPrivateProfileIntW(L"Receiver", key, defVal, GetReceiverIniPath().c_str()) != 0;
}

void SaveBoolPref(const wchar_t* key, bool val) {
    WritePrivateProfileStringW(L"Receiver", key, val ? L"1" : L"0", GetReceiverIniPath().c_str());
}

uint32_t LoadUintPref(const wchar_t* key, uint32_t defVal) {
    return static_cast<uint32_t>(
        GetPrivateProfileIntW(L"Receiver", key, static_cast<int>(defVal), GetReceiverIniPath().c_str()));
}

void SaveUintPref(const wchar_t* key, uint32_t val) {
    WritePrivateProfileStringW(L"Receiver", key, std::to_wstring(val).c_str(), GetReceiverIniPath().c_str());
}

std::wstring LoadStrPref(const wchar_t* key, const wchar_t* defVal = L"") {
    wchar_t buf[512]{};
    GetPrivateProfileStringW(L"Receiver", key, defVal, buf, _countof(buf), GetReceiverIniPath().c_str());
    return std::wstring(buf);
}

void SaveStrPref(const wchar_t* key, const std::wstring& val) {
    WritePrivateProfileStringW(L"Receiver", key, val.c_str(), GetReceiverIniPath().c_str());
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

void RefreshAudioDeviceList() {
    g_audioDevices = s2p::EnumerateAudioOutputDevices();
}

void OpenFirewallPortsElevated() {
    const wchar_t* cmdArgs =
        L"/c netsh advfirewall firewall delete rule name=\"Screen2PC\" >nul 2>&1 & "
        L"netsh advfirewall firewall delete rule name=\"Screen2PC Discovery\" >nul 2>&1 & "
        L"netsh advfirewall firewall add rule name=\"Screen2PC\" dir=in action=allow protocol=TCP localport=48211-48215 & "
        L"netsh advfirewall firewall add rule name=\"Screen2PC Discovery\" dir=in action=allow protocol=UDP localport=48210,48215,48216,48217,48219";
    ShellExecuteW(g_hwnd, L"runas", L"cmd.exe", cmdArgs, nullptr, SW_HIDE);
}

bool AddTrayIcon(HWND hwnd) {
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon = s2p::LoadAppSmallIcon(GetModuleHandleW(nullptr));
    wcscpy_s(g_nid.szTip, L"Screen2PC Receiver (Gaming PC)");
    if (g_trayIconAdded && Shell_NotifyIconW(NIM_MODIFY, &g_nid)) {
        return true;
    }
    g_trayIconAdded = (Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE);
    return g_trayIconAdded;
}

void RefreshRemoteLaptopList() {
    if (!g_engine) return;
    g_remoteLaptops = g_engine->GetTrustedDevices();
    if (g_selectedLaptopIdx >= static_cast<int>(g_remoteLaptops.size())) {
        g_selectedLaptopIdx = g_remoteLaptops.empty() ? -1 : 0;
    }
    if (g_selectedLaptopIdx < 0 && !g_remoteLaptops.empty()) {
        g_selectedLaptopIdx = 0;
    }
}

void StartAsyncRemoteProbe() {
    if (g_closing.load() || !g_engine) return;
    if (g_remoteProbeBusy.exchange(true)) return;
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);
    if (g_remoteProbeThread.joinable()) g_remoteProbeThread.join();
    g_remoteProbeThread = std::thread([]() {
        auto* found = new std::vector<s2p::RemoteLaptopProbeResult>(g_engine->ProbeRemoteLaptops(650));
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_REMOTE_PROBE_DONE, 0, reinterpret_cast<LPARAM>(found));
        } else {
            delete found;
            g_remoteProbeBusy = false;
        }
    });
}

void StartAsyncRemoteConnect(const s2p::TrustedDeviceEntry& laptop, bool fromTray) {
    if (g_closing.load() || !g_engine) return;
    if (g_engine->GetStatus().sessionActive) return;
    if (g_remoteConnectBusy.exchange(true)) return;

    g_remoteStatusBanner = Tr(L"Sende Verbindungsanfrage an ", L"Sending connect request to ") +
                           (laptop.name.empty() ? L"Laptop" : laptop.name) + L"...";
    g_remoteStatusUntilMs = GetTickCount64() + 8000;
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, FALSE);

    if (g_remoteConnectThread.joinable()) g_remoteConnectThread.join();
    g_remoteConnectThread = std::thread([laptop, fromTray]() {
        auto* msg = new RemoteConnectDoneMsg{};
        msg->result = g_engine->RequestLaptopConnect(laptop, 1500);
        msg->fromTray = fromTray;
        if (!g_closing.load() && g_hwnd) {
            PostMessageW(g_hwnd, WM_REMOTE_CONNECT_DONE, 0, reinterpret_cast<LPARAM>(msg));
        } else {
            delete msg;
            g_remoteConnectBusy = false;
        }
    });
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
        dlRes->ok = s2p::DownloadAndLaunchSelfUpdate(copyInfo, false, false, dlRes->error);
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
    ofn.lpstrTitle = Tr(L"Dateien an Laptop senden", L"Send files to Laptop");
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
    dlg->SetTitle(Tr(L"Ordner (inkl. Unterordner) an Laptop senden", L"Send folders (incl. subfolders) to Laptop"));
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

void ApplyReceiverPanicHotkey(HWND hwnd) {
    if (!hwnd) return;
    UnregisterHotKey(hwnd, HOTKEY_ID_PANIC_RELEASE);
    if (g_hotkeys.panicRelease.IsValid() && !s2p::HasReceiverHotkeyConflict(g_hotkeys)) {
        RegisterHotKey(hwnd, HOTKEY_ID_PANIC_RELEASE,
                       g_hotkeys.panicRelease.modifiers | MOD_NOREPEAT,
                       g_hotkeys.panicRelease.vk);
    }
}

void ShowTrayMenu(HWND hwnd) {
    POINT pt{};
    GetCursorPos(&pt);
    HMENU menu = CreatePopupMenu();

    if (g_engine && !g_engine->GetStatus().sessionActive) {
        g_remoteLaptops = g_engine->GetTrustedDevices();
        const int maxItems = static_cast<int>(std::min<size_t>(g_remoteLaptops.size(), kMaxTrayRemoteLaptops));
        for (int i = 0; i < maxItems; ++i) {
            std::wstring name = g_remoteLaptops[i].name.empty() ? L"Laptop" : g_remoteLaptops[i].name;
            std::wstring label = Tr(L"Mit ", L"Connect to ") + name + Tr(L" verbinden", L"");
            AppendMenuW(menu, MF_STRING | (g_remoteConnectBusy.load() ? MF_GRAYED : MF_ENABLED),
                        static_cast<UINT_PTR>(IDM_REMOTE_CONNECT_BASE + i), label.c_str());
        }
        if (maxItems > 0) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING, IDM_SHOW, Tr(L"Statusfenster öffnen", L"Open Status Window"));
    bool hasHidden = g_engine && g_engine->HasHiddenStreamWindows();
    AppendMenuW(menu, MF_STRING | (hasHidden ? MF_ENABLED : MF_GRAYED),
                IDM_SHOW_STREAMS, Tr(L"Streamfenster wieder einblenden", L"Show Stream Windows"));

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
// Non-Blocking Topmost PIN Popup Window on PC
// ============================================================================

void LayoutPinPopupControls(HWND hwnd, UINT dpi) {
    if (g_pinPopFont) DeleteObject(g_pinPopFont);
    if (g_pinPopBigFont) DeleteObject(g_pinPopBigFont);
    g_pinPopFont = CreateFontW(-DpiScale(14, dpi), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    g_pinPopBigFont = CreateFontW(-DpiScale(38, dpi), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                  DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                  CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"Consolas");

    auto mv = [&](int id, int x, int y, int w, int h, HFONT font = nullptr) {
        HWND c = GetDlgItem(hwnd, id);
        if (!c) return;
        MoveWindow(c, DpiScale(x, dpi), DpiScale(y, dpi), DpiScale(w, dpi), DpiScale(h, dpi), TRUE);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : g_pinPopFont), TRUE);
    };

    mv(IDC_PINP_TITLE,        16,  12, 398, 22);
    mv(IDC_PINP_INFO,         16,  38, 398, 56);
    mv(IDC_PINP_CODE,         16, 102, 398, 54, g_pinPopBigFont);
    mv(IDC_PINP_CHK_REMEMBER, 16, 168, 398, 24);
    mv(IDC_PINP_BTN_REJECT,  140, 204, 150, 34);
}

void PopulatePinPopupContent() {
    if (!g_pinPopupWnd || !g_activePinSession) return;
    const auto& req = g_activePinSession->req;

    std::wostringstream info;
    info << Tr(L"Gerät: ", L"Device: ") << (req.senderName.empty() ? L"Laptop" : req.senderName)
         << L"  (IP: " << s2p::Utf8ToWide(req.senderIp) << L")\r\n";
    if (!s2p::IsAllZero(req.senderMac, 6)) {
        info << Tr(L"MAC-Adresse: ", L"MAC Address: ") << s2p::FormatMacAddress(req.senderMac) << L"\r\n";
    } else if (!s2p::IsAllZero(req.senderDeviceId, 16)) {
        info << Tr(L"Geräte-ID: ", L"Device ID: ") << s2p::FormatHex(req.senderDeviceId, 8) << L"... (LAN)\r\n";
    } else {
        info << Tr(L"MAC-Adresse: Unbekannt\r\n", L"MAC Address: Unknown\r\n");
    }
    info << Tr(L"Diese einmalige 6-stellige PIN am Laptop eingeben:", L"Enter this one-time 6-digit PIN on your laptop:");
    SetDlgItemTextW(g_pinPopupWnd, IDC_PINP_INFO, info.str().c_str());

    std::wstring pinW = s2p::Utf8ToWide(req.pinCode);
    if (pinW.size() == 6) pinW.insert(3, L"  ");
    SetDlgItemTextW(g_pinPopupWnd, IDC_PINP_CODE, pinW.c_str());

    SendDlgItemMessageW(g_pinPopupWnd, IDC_PINP_CHK_REMEMBER, BM_SETCHECK,
                        g_activePinSession->remember.load() ? BST_CHECKED : BST_UNCHECKED, 0);
}

LRESULT CALLBACK PinPopupWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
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
        addCtrl(L"STATIC", Tr(L"Neue Screen2PC Verbindungsanfrage", L"New Screen2PC Connection Request"), 0, IDC_PINP_TITLE);
        addCtrl(L"STATIC", L"", 0, IDC_PINP_INFO);
        addCtrl(L"STATIC", L"------", SS_CENTER | SS_SUNKEN, IDC_PINP_CODE);
        addCtrl(L"BUTTON", Tr(L"Dieses Gerät dauerhaft merken (MAC speichern)", L"Remember this device permanently (save MAC)"),
                BS_AUTOCHECKBOX | WS_TABSTOP, IDC_PINP_CHK_REMEMBER);
        addCtrl(L"BUTTON", Tr(L"Ablehnen", L"Reject"), BS_PUSHBUTTON | WS_TABSTOP, IDC_PINP_BTN_REJECT);

        LayoutPinPopupControls(hwnd, GetWindowDpiSafe(hwnd));
        s2p::ui::ApplyWindowTheme(hwnd, dark);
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
    case WM_DPICHANGED: {
        RECT* suggested = reinterpret_cast<RECT*>(lp);
        if (suggested) {
            SetWindowPos(hwnd, HWND_TOPMOST, suggested->left, suggested->top,
                         suggested->right - suggested->left, suggested->bottom - suggested->top,
                         SWP_NOACTIVATE);
        }
        LayoutPinPopupControls(hwnd, HIWORD(wp));
        return 0;
    }
    case WM_COMMAND:
        if (LOWORD(wp) == IDC_PINP_CHK_REMEMBER) {
            if (g_activePinSession) {
                bool chk = SendDlgItemMessageW(hwnd, IDC_PINP_CHK_REMEMBER, BM_GETCHECK, 0, 0) == BST_CHECKED;
                g_activePinSession->remember.store(chk);
            }
            return 0;
        }
        if (LOWORD(wp) == IDC_PINP_BTN_REJECT) {
            if (g_activePinSession) {
                g_activePinSession->rejected.store(true);
                g_activePinSession.reset();
            }
            DestroyWindow(hwnd);
            return 0;
        }
        break;
    case WM_CLOSE:
        if (g_activePinSession) {
            g_activePinSession->rejected.store(true);
            g_activePinSession.reset();
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_pinPopFont) { DeleteObject(g_pinPopFont); g_pinPopFont = nullptr; }
        if (g_pinPopBigFont) { DeleteObject(g_pinPopBigFont); g_pinPopBigFont = nullptr; }
        g_pinTheme.Destroy();
        g_pinPopupWnd = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowOrUpdatePinPopupWindow(const std::shared_ptr<s2p::PinPopupSession>& session) {
    if (!session || g_closing.load()) return;
    g_activePinSession = session;

    if (g_pinPopupWnd && IsWindow(g_pinPopupWnd)) {
        PopulatePinPopupContent();
        SetWindowPos(g_pinPopupWnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
        return;
    }
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = PinPopupWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hIcon = s2p::LoadAppLargeIcon();
        wc.hIconSm = s2p::LoadAppSmallIcon();
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        wc.lpszClassName = L"Screen2PCPinPopupWnd";
        RegisterClassExW(&wc);
        registered = true;
    }
    UINT dpi = GetDpiForSystem();
    if (dpi < 72) dpi = 96;
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    DWORD exStyle = WS_EX_TOPMOST;
    RECT wr{ 0, 0, DpiScale(kPinPopBaseW, dpi), DpiScale(kPinPopBaseH, dpi) };
    AdjustWindowRectExForDpi(&wr, style, FALSE, exStyle, dpi);
    RECT wa{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int w = wr.right - wr.left;
    int h = wr.bottom - wr.top;
    int x = wa.left + ((wa.right - wa.left) - w) / 2;
    int y = wa.top + ((wa.bottom - wa.top) - h) / 2;

    g_pinPopupWnd = CreateWindowExW(
        exStyle, L"Screen2PCPinPopupWnd", Tr(L"Screen2PC Kopplungs-PIN", L"Screen2PC Pairing PIN"),
        style, x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (g_pinPopupWnd) {
        PopulatePinPopupContent();
        ShowWindow(g_pinPopupWnd, SW_SHOWNOACTIVATE);
        UpdateWindow(g_pinPopupWnd);
    }
}

void DismissPinPopupWindow() {
    g_activePinSession.reset();
    if (g_pinPopupWnd && IsWindow(g_pinPopupWnd)) {
        DestroyWindow(g_pinPopupWnd);
        g_pinPopupWnd = nullptr;
    }
}

// ============================================================================
// Direct2D / Mica UI Rendering (5 Tabs)
// ============================================================================

void RenderReceiverUi(HWND hwnd, HDC targetDc) {
    UINT dpi = GetWindowDpiSafe(hwnd);
    if (!g_surface.BeginPaint(hwnd, dpi)) return;
    g_ui.BeginFrame();

    auto* rt = g_surface.RenderTarget();
    const auto& pal = g_surface.Palette();
    const float vpW = g_surface.ViewportWidthDip();
    const float vpH = g_surface.ViewportHeightDip();
    const bool en = s2p::lang::IsEnglish();

    s2p::ReceiverStatus st{};
    if (g_engine) st = g_engine->GetStatus();

    const float sideW = 216.0f;

    // 1. Left Sidebar
    {
        D2D1_RECT_F sideRc{ 0.0f, 0.0f, sideW, vpH };
        rt->FillRectangle(sideRc, g_surface.Brush(pal.bgSidebar));
        rt->DrawLine(D2D1::Point2F(sideW, 0.0f), D2D1::Point2F(sideW, vpH), g_surface.Brush(pal.border), 1.0f);

        g_ui.DrawIcon(g_surface, s2p::d2d::IconKind::AppLogo,
                      D2D1::RectF(16.0f, 18.0f, 42.0f, 44.0f), pal.accent);
        g_ui.DrawTextBox(g_surface, L"Screen2PC", D2D1::RectF(50.0f, 15.0f, sideW - 12.0f, 34.0f),
                         g_surface.FontTitle(), pal.textPrimary);
        std::wstring sub = L"v" + s2p::FormatAppVersion(s2p::CurrentAppVersion()) + L" · Gaming PC";
        g_ui.DrawTextBox(g_surface, sub, D2D1::RectF(50.0f, 33.0f, sideW - 12.0f, 48.0f),
                         g_surface.FontCaption(), pal.textSecondary);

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

        // Bottom Connection Card
        D2D1_RECT_F cardRc{ 12.0f, std::max(minCardTop, vpH - 118.0f), sideW - 12.0f, vpH - 12.0f };
        g_ui.DrawCard(g_surface, cardRc, false, false, st.sessionActive, 10.0f);

        D2D1_COLOR_F dotCol = st.sessionActive ? pal.success : (st.running ? pal.accent : pal.neutralDot);
        std::wstring hdr = st.sessionActive
            ? (st.senderName.empty() ? L"Laptop" : st.senderName)
            : Tr(L"Warte auf Laptop", L"Listening on LAN");
        g_ui.DrawStatusDot(g_surface, cardRc.left + 14.0f, cardRc.top + 18.0f, 4.5f, dotCol);
        g_ui.DrawTextBox(g_surface, hdr,
                         D2D1::RectF(cardRc.left + 26.0f, cardRc.top + 8.0f, cardRc.right - 10.0f, cardRc.top + 28.0f),
                         g_surface.FontBodyBold(), pal.textPrimary);

        std::wstring ipTxt = !st.localIps.empty() ? s2p::Utf8ToWide(st.localIps[0]) : L"LAN";
        std::wstring subLine = st.sessionActive
            ? (s2p::Utf8ToWide(st.senderIp) + L" · " + std::to_wstring(st.streams.size()) + L" Stream")
            : (L"IP: " + ipTxt + Tr(L" · Treiberfrei", L" · Driver-free"));
        g_ui.DrawTextBox(g_surface, subLine,
                         D2D1::RectF(cardRc.left + 12.0f, cardRc.top + 30.0f, cardRc.right - 10.0f, cardRc.top + 48.0f),
                         g_surface.FontCaption(), pal.textSecondary);

        s2p::NetworkQualityLevel nq = s2p::NetworkQualityLevel::Good;
        uint64_t fecRec = 0;
        if (!st.streams.empty()) {
            nq = static_cast<s2p::NetworkQualityLevel>(st.streams[0].networkQuality);
            fecRec = st.streams[0].fecPacketsRecovered;
        }
        std::wstring badgeTxt = st.sessionActive
            ? (std::wstring(s2p::NetworkQualityLabel(nq, en)) + (fecRec > 0 ? (L" · FEC " + std::to_wstring(fecRec)) : L""))
            : Tr(L"100% Treiberfrei", L"100% Driver-free");
        D2D1_COLOR_F bFg = st.sessionActive
            ? (nq == s2p::NetworkQualityLevel::Good ? pal.success : (nq == s2p::NetworkQualityLevel::Warning ? pal.warning : pal.danger))
            : pal.accent;
        g_ui.DrawPillBadge(g_surface,
                           D2D1::RectF(cardRc.left + 12.0f, cardRc.top + 56.0f, cardRc.right - 12.0f, cardRc.top + 80.0f),
                           badgeTxt, bFg, D2D1::ColorF(bFg.r, bFg.g, bFg.b, 0.16f), st.sessionActive);
    }

    // 2. Main Viewport
    const D2D1_RECT_F vpRc{ sideW + 14.0f, 12.0f, vpW - 12.0f, vpH - 12.0f };
    const float cw = vpRc.right - vpRc.left - 12.0f;
    const float left = vpRc.left;
    const float scrollY = g_ui.ScrollY();
    float y = vpRc.top + 4.0f - scrollY;
    const float contentTopOrigin = y;

    rt->PushAxisAlignedClip(vpRc, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

    if (g_activeTab == 0) {
        // ==================== TAB 0: DASHBOARD ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Dashboard & Audio-Komfort", L"Dashboard & Quick Control"),
                         D2D1::RectF(left, y, left + cw - 150.0f, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        if (st.sessionActive && st.encrypted) {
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

        // 1-Click Desktop Profiles
        g_ui.DrawTextBox(g_surface, Tr(L"DESKTOP-PROFILE (LIVE SYNC ZUM LAPTOP)", L"DESKTOP PROFILES (LIVE SYNC)"),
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

        // 4 Live KPI Cards with Sparklines + FEC
        double maxFps = 0.0, sumMbps = 0.0, avgDec = 0.0, jitterMs = 0.0;
        uint64_t fecRecov = 0, fecDrop = 0;
        s2p::NetworkQualityLevel nq = s2p::NetworkQualityLevel::Good;
        if (!st.streams.empty()) {
            for (const auto& s : st.streams) {
                maxFps = std::max(maxFps, s.fps);
                sumMbps += s.mbps;
                avgDec += s.avgDecodeMs;
                fecRecov += s.fecPacketsRecovered;
                fecDrop += s.fecFramesDropped;
            }
            avgDec /= static_cast<double>(st.streams.size());
            jitterMs = st.streams[0].networkJitterMs;
            nq = static_cast<s2p::NetworkQualityLevel>(st.streams[0].networkQuality);
        }
        std::wostringstream sFps, sMbps, sDec, sNet;
        sFps << std::fixed << std::setprecision(1) << maxFps;
        sMbps << std::fixed << std::setprecision(1) << sumMbps << L" Mbit";
        sDec << std::fixed << std::setprecision(1) << avgDec << L" ms";
        sNet << s2p::NetworkQualityLabel(nq, en);
        if (fecRecov > 0 || fecDrop > 0) {
            sNet << L" (" << fecRecov << L"/" << fecDrop << L")";
        }
        D2D1_COLOR_F qualCol = (nq == s2p::NetworkQualityLevel::Good) ? pal.success
                             : ((nq == s2p::NetworkQualityLevel::Warning) ? pal.warning : pal.danger);
        struct KpiSpec { const wchar_t* title; std::wstring val; const std::vector<float>* hist; float minV; float maxV; D2D1_COLOR_F col; };
        const KpiSpec kpis[4] = {
            { L"FPS", sFps.str(), &g_histFps, 0.0f, 125.0f, pal.accent },
            { L"Bitrate", sMbps.str(), &g_histMbps, 0.0f, 160.0f, pal.accent },
            { Tr(L"Decode", L"Decode"), sDec.str(), &g_histDecMs, 0.0f, 16.0f, pal.success },
            { Tr(L"Netzwerk / FEC", L"Network / FEC"), sNet.str(), &g_histJitterMs, 0.0f, 18.0f, qualCol }
        };
        const float kw = (cw - 3.0f * 10.0f) / 4.0f;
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

        // Card: Remote Laptops & Session Controls
        {
            D2D1_RECT_F rcCard{ left, y, left + cw, y + 130.0f };
            g_ui.DrawCard(g_surface, rcCard);
            g_ui.DrawTextBox(g_surface, Tr(L"Bekannte Laptops & Stream-Steuerung", L"Known Laptops & Session Controls"),
                             D2D1::RectF(rcCard.left + 14.0f, rcCard.top + 10.0f, rcCard.right - 14.0f, rcCard.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            std::wstring lapDropLbl = Tr(L"Keine vertrauten Laptops (Erstverbindung am Laptop starten)",
                                         L"No trusted laptops (pair from laptop first)");
            bool selOnline = false;
            bool selHasMac = false;
            if (g_selectedLaptopIdx >= 0 && g_selectedLaptopIdx < static_cast<int>(g_remoteLaptops.size())) {
                const auto& e = g_remoteLaptops[g_selectedLaptopIdx];
                selHasMac = !e.macStr.empty();
                const std::string eLastIp = s2p::WideToUtf8(e.lastIp);
                std::wstring stTag = Tr(L"Offline/Ruhemodus", L"Offline/Sleep");
                for (const auto& pr : g_remoteProbeCache) {
                    bool match = (!e.deviceIdHex.empty() && pr.deviceIdHex == e.deviceIdHex) ||
                                 (!eLastIp.empty() && pr.ip == eLastIp);
                    if (match) {
                        selOnline = true;
                        stTag = pr.allowRemoteConnect ? Tr(L"Bereit", L"Ready") : Tr(L"Deaktiviert", L"Disabled");
                        break;
                    }
                }
                lapDropLbl = (e.name.empty() ? L"Laptop" : e.name) + L" (" + e.lastIp + L" · " + stTag + L")";
            }

            g_rcDropLaptops = D2D1::RectF(rcCard.left + 14.0f, rcCard.top + 38.0f, rcCard.right - 124.0f, rcCard.top + 70.0f);
            g_ui.DrawDropdown(g_surface, ID_DROP_LAPTOPS, g_rcDropLaptops, lapDropLbl, !g_remoteLaptops.empty());
            g_ui.DrawButton(g_surface, ID_BTN_PROBE,
                            D2D1::RectF(rcCard.right - 116.0f, rcCard.top + 38.0f, rcCard.right - 14.0f, rcCard.top + 70.0f),
                            g_remoteProbeBusy.load() ? Tr(L"Suche...", L"Scanning...") : Tr(L"Suchen", L"Scan"),
                            s2p::d2d::ButtonKind::Secondary, !g_remoteProbeBusy.load());

            const float bAvail = cw - 28.0f - 24.0f;
            const float bw = bAvail * 0.25f;
            float bx = rcCard.left + 14.0f;
            g_ui.DrawButton(g_surface, ID_BTN_REMOTE_CONN, D2D1::RectF(bx, rcCard.top + 80.0f, bx + bw, rcCard.top + 114.0f),
                            g_remoteConnectBusy.load() ? Tr(L"Anfrage...", L"Connecting...") : Tr(L"Laptop verbinden", L"Connect Laptop"),
                            s2p::d2d::ButtonKind::Primary,
                            !st.sessionActive && !g_remoteConnectBusy.load() && g_selectedLaptopIdx >= 0 && selOnline);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_WOL, D2D1::RectF(bx, rcCard.top + 80.0f, bx + bw, rcCard.top + 114.0f),
                            L"Wake-on-LAN", s2p::d2d::ButtonKind::AccentSoft, selHasMac, s2p::d2d::IconKind::Bolt);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_SHOW_STREAMS, D2D1::RectF(bx, rcCard.top + 80.0f, bx + bw, rcCard.top + 114.0f),
                            Tr(L"Stream-Fenster", L"Show Streams"), s2p::d2d::ButtonKind::Secondary, st.hasHiddenStreams);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_DISCONN, D2D1::RectF(bx, rcCard.top + 80.0f, rcCard.right - 14.0f, rcCard.top + 114.0f),
                            Tr(L"Trennen", L"Disconnect"), s2p::d2d::ButtonKind::Danger,
                            st.sessionActive && !g_disconnBusy.load());
            y += 142.0f;
        }

        // Card: Audio-Komfort & Schnellsteuerung
        {
            D2D1_RECT_F ac{ left, y, left + cw, y + 216.0f };
            g_ui.DrawCard(g_surface, ac);
            g_ui.DrawTextBox(g_surface, Tr(L"Audio-Komfort & Stream-Optionen", L"Audio Comfort & Stream Options"),
                             D2D1::RectF(ac.left + 14.0f, ac.top + 10.0f, ac.right - 14.0f, ac.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            const float half = (cw - 36.0f) * 0.5f;
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUDIO,
                                  D2D1::RectF(ac.left + 12.0f, ac.top + 38.0f, ac.left + 12.0f + half, ac.top + 74.0f),
                                  Tr(L"Audio aktiv", L"Audio enabled"), Tr(L"48 kHz Stereo WASAPI", L"48 kHz Stereo WASAPI"),
                                  g_audioEnabled);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_AUDIO_MUTE,
                                  D2D1::RectF(ac.left + 22.0f + half, ac.top + 38.0f, ac.right - 12.0f, ac.top + 74.0f),
                                  Tr(L"Ton stumm", L"Mute audio"), Tr(L"Schnell stummschalten", L"Quick mute"),
                                  g_audioMuted);

            g_ui.DrawSlider(g_surface, ID_SLD_AUDIO_VOL,
                            D2D1::RectF(ac.left + 14.0f, ac.top + 82.0f, ac.left + 14.0f + half, ac.top + 118.0f),
                            Tr(L"Lautstärke", L"Volume"), std::to_wstring(g_audioVolumePct) + L" %",
                            static_cast<float>(g_audioVolumePct), 0.0f, 100.0f, g_audioEnabled);

            std::wstring curDevLbl = Tr(L"Ausgabe: Systemstandard", L"Output: System Default");
            for (const auto& d : g_audioDevices) {
                if (!g_audioOutputDeviceId.empty() && d.id == g_audioOutputDeviceId) {
                    curDevLbl = d.name;
                    break;
                }
            }
            g_rcDropAudioDev = D2D1::RectF(ac.left + 22.0f + half, ac.top + 86.0f, ac.right - 14.0f, ac.top + 118.0f);
            g_ui.DrawDropdown(g_surface, ID_DROP_AUDIO_DEV, g_rcDropAudioDev, curDevLbl, g_audioEnabled);

            g_ui.DrawToggleSwitch(g_surface, ID_TOG_SMOOTH,
                                  D2D1::RectF(ac.left + 12.0f, ac.top + 128.0f, ac.left + 12.0f + half, ac.top + 164.0f),
                                  Tr(L"Smooth Mode (VSync / G-Sync)", L"Smooth Mode (VSync / G-Sync)"),
                                  Tr(L"Gleichmäßig für Video", L"Smoother video cadence"), g_smoothVSync);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_FULLSCR,
                                  D2D1::RectF(ac.left + 22.0f + half, ac.top + 128.0f, ac.right - 12.0f, ac.top + 164.0f),
                                  Tr(L"Im Vollbild starten", L"Start in fullscreen"),
                                  Tr(L"F11 wechselt jederzeit", L"F11 toggles anytime"), g_startFullscreen);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_KVM,
                                  D2D1::RectF(ac.left + 12.0f, ac.top + 170.0f, ac.left + 12.0f + half, ac.top + 206.0f),
                                  Tr(L"KVM-Steuerung aktiv", L"KVM control enabled"),
                                  Tr(L"100% Hook-frei (RawInput)", L"100% Hook-free (RawInput)"), g_kvmEnabled);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_HUD_VISIBLE,
                                  D2D1::RectF(ac.left + 22.0f + half, ac.top + 170.0f, ac.right - 12.0f, ac.top + 206.0f),
                                  Tr(L"In-Stream Quick-HUD", L"In-Stream Quick-HUD"),
                                  Tr(L"Live-Toolbar im Stream", L"Live overlay toolbar"), g_hudVisible);
            y += 228.0f;
        }
    } else if (g_activeTab == 1) {
        // ==================== TAB 1: MONITORE & FARBKALIBRIERUNG ====================
        g_ui.DrawTextBox(g_surface, Tr(L"PC-Monitore & Farb-/HDR-Kalibrierung", L"PC Monitors & Color / HDR Calibration"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        const size_t monCount = std::max<size_t>(1, st.localMonitors.size());
        if (g_selectedColorMon >= monCount) g_selectedColorMon = 0;

        // Visual Local Monitor Cards
        {
            D2D1_RECT_F mc{ left, y, left + cw, y + 168.0f };
            g_ui.DrawCard(g_surface, mc);
            g_ui.DrawTextBox(g_surface, Tr(L"Lokale PC-Monitore (Zum Kalibrieren anklicken)", L"Local PC Monitors (Click to calibrate)"),
                             D2D1::RectF(mc.left + 14.0f, mc.top + 10.0f, mc.right - 14.0f, mc.top + 30.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            const float gap = 14.0f;
            const size_t showM = std::min<size_t>(monCount, 4);
            const float singleW = std::min(220.0f, (cw - 28.0f - static_cast<float>(showM - 1) * gap) / static_cast<float>(showM));
            const float totalRowW = singleW * static_cast<float>(showM) + static_cast<float>(showM - 1) * gap;
            float cx = mc.left + (cw - totalRowW) * 0.5f;

            for (size_t i = 0; i < showM; ++i) {
                std::wstring resTxt = L"1920×1080";
                std::wstring tag = L"PC #" + std::to_wstring(i + 1);
                if (i < st.localMonitors.size()) {
                    const auto& m = st.localMonitors[i];
                    resTxt = std::to_wstring(m.right - m.left) + L"×" + std::to_wstring(m.bottom - m.top);
                    if (m.isPrimary) tag += L" ★";
                }
                bool isHdr = (i < st.localMonitorHdr.size()) && st.localMonitorHdr[i].isHdr;
                bool streaming = (i < st.streams.size());
                bool sel = (g_selectedColorMon == static_cast<uint32_t>(i));
                std::wstring stTxt = isHdr ? L"HDR" : L"SDR";
                if (streaming) stTxt += L" · " + st.streams[i].codecName;

                D2D1_RECT_F cardRc{ cx, mc.top + 38.0f, cx + singleW, mc.bottom - 10.0f };
                D2D1_RECT_F prevRc{ cx + 8.0f, mc.top + 42.0f, cx + singleW - 8.0f, mc.top + 108.0f };
                g_ui.DrawMonitorCard(g_surface, ID_MON_CARD_BASE + static_cast<int>(i), static_cast<int>(i),
                                     cardRc, prevRc, tag, resTxt,
                                     Tr(L"Monitor ", L"Monitor ") + std::to_wstring(i + 1), stTxt, streaming, sel);
                cx += singleW + gap;
            }
            y += 180.0f;
        }

        // Spatial Monitor Topology & Interactive Edge-KVM Map
        {
            D2D1_RECT_F tc{ left, y, left + cw, y + 198.0f };
            g_ui.DrawCard(g_surface, tc);
            g_ui.DrawTextBox(g_surface, Tr(L"Monitor-Topologie & Edge-KVM Übergangskante", L"Monitor Topology & Edge-KVM Transition Edge"),
                             D2D1::RectF(tc.left + 14.0f, tc.top + 10.0f, tc.right - 14.0f, tc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            D2D1_RECT_F canvas{ tc.left + 14.0f, tc.top + 38.0f, tc.right - 14.0f, tc.top + 144.0f };
            g_ui.DrawCard(g_surface, canvas, true, false, false, 6.0f);

            std::vector<s2p::MonitorDesc> topo = st.localMonitors;
            if (topo.empty()) {
                s2p::MonitorDesc fallback{};
                fallback.index = 0;
                fallback.right = 1920;
                fallback.bottom = 1080;
                fallback.width = 1920;
                fallback.height = 1080;
                fallback.isPrimary = true;
                topo.push_back(fallback);
            }
            auto boxes = s2p::ComputeMonitorDiagramLayout(
                topo, canvas.left, canvas.top, canvas.right - canvas.left, canvas.bottom - canvas.top,
                12.0f, (g_selectedColorMon < 32u) ? (1u << g_selectedColorMon) : 0xFFFFFFFFu);

            float minX = canvas.right, minY = canvas.bottom, maxX = canvas.left, maxY = canvas.top;
            for (const auto& box : boxes) {
                minX = std::min(minX, box.x);
                minY = std::min(minY, box.y);
                maxX = std::max(maxX, box.x + box.w);
                maxY = std::max(maxY, box.y + box.h);

                D2D1_RECT_F brc{ box.x, box.y, box.x + box.w, box.y + box.h };
                D2D1_ROUNDED_RECT rrc{ brc, 5.0f, 5.0f };
                D2D1_COLOR_F fillCol = box.isSelected
                    ? D2D1::ColorF(pal.accent.r, pal.accent.g, pal.accent.b, 0.24f)
                    : D2D1::ColorF(pal.textSecondary.r, pal.textSecondary.g, pal.textSecondary.b, 0.12f);
                rt->FillRoundedRectangle(rrc, g_surface.Brush(fillCol));
                rt->DrawRoundedRectangle(rrc, g_surface.Brush(box.isSelected ? pal.accent : pal.border), box.isSelected ? 2.0f : 1.0f);

                std::wstring lbl = L"#" + std::to_wstring(box.monitorIndex + 1) + (box.isPrimary ? L" ★" : L"");
                if (box.monitorIndex < topo.size() && box.h >= 34.0f && box.w >= 62.0f) {
                    const auto& m = topo[box.monitorIndex];
                    const int mw = (m.right > m.left) ? (m.right - m.left) : static_cast<int>(m.width);
                    const int mh = (m.bottom > m.top) ? (m.bottom - m.top) : static_cast<int>(m.height);
                    lbl += L"\r\n" + std::to_wstring(mw) + L"×" + std::to_wstring(mh);
                }
                g_ui.DrawTextBox(g_surface, lbl, brc, g_surface.FontCaption(),
                                 box.isSelected ? pal.textPrimary : pal.textSecondary,
                                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                if (box.monitorIndex < 8u) {
                    g_ui.AddHit({ ID_MON_CARD_BASE + static_cast<int>(box.monitorIndex),
                                  static_cast<int>(box.monitorIndex),
                                  s2p::d2d::HitKind::Button, brc, 0, 0, true });
                }
            }

            if (!boxes.empty() && g_edgeKvmMode != s2p::EdgeKvmMode::Off) {
                D2D1_POINT_2F p0{}, p1{};
                if (g_edgeKvmMode == s2p::EdgeKvmMode::Left) {
                    p0 = D2D1::Point2F(minX - 4.0f, minY);
                    p1 = D2D1::Point2F(minX - 4.0f, maxY);
                } else if (g_edgeKvmMode == s2p::EdgeKvmMode::Right) {
                    p0 = D2D1::Point2F(maxX + 4.0f, minY);
                    p1 = D2D1::Point2F(maxX + 4.0f, maxY);
                } else if (g_edgeKvmMode == s2p::EdgeKvmMode::Top) {
                    p0 = D2D1::Point2F(minX, minY - 4.0f);
                    p1 = D2D1::Point2F(maxX, minY - 4.0f);
                } else {
                    p0 = D2D1::Point2F(minX, maxY + 4.0f);
                    p1 = D2D1::Point2F(maxX, maxY + 4.0f);
                }
                rt->DrawLine(p0, p1, g_surface.Brush(pal.accent), 3.5f);
            }

            const wchar_t* edgeBtns[5] = {
                Tr(L"Edge: Aus", L"Edge: Off"),
                Tr(L"Kante: Links", L"Edge: Left"),
                Tr(L"Kante: Rechts", L"Edge: Right"),
                Tr(L"Kante: Oben", L"Edge: Top"),
                Tr(L"Kante: Unten", L"Edge: Bottom")
            };
            const float ebw = (cw - 28.0f - 32.0f) * 0.2f;
            float ebx = tc.left + 14.0f;
            for (int i = 0; i < 5; ++i) {
                const bool activeEdge = (static_cast<int>(g_edgeKvmMode) == i);
                g_ui.DrawButton(g_surface, ID_EDGE_MAP_BASE + i,
                                D2D1::RectF(ebx, tc.top + 154.0f, ebx + ebw, tc.top + 186.0f),
                                edgeBtns[i], activeEdge ? s2p::d2d::ButtonKind::Primary : s2p::d2d::ButtonKind::Secondary);
                ebx += ebw + 8.0f;
            }
            y += 210.0f;
        }

        // Inline Color / HDR Calibration Card
        {
            s2p::MonitorColorConfig cfg = g_engine ? g_engine->GetMonitorColorConfig(g_selectedColorMon) : s2p::MonitorColorConfig{};
            bool monHdr = (g_selectedColorMon < st.localMonitorHdr.size()) && st.localMonitorHdr[g_selectedColorMon].isHdr;
            std::wstring hdrSub = monHdr
                ? Tr(L"OS meldet HDR aktiv (scRGB 16-Bit Pipeline)", L"Windows reports HDR active (scRGB pipeline)")
                : Tr(L"OS meldet SDR (Gilt sobald Monitor in HDR ist)", L"Windows reports SDR (applies when monitor uses HDR)");

            D2D1_RECT_F cc{ left, y, left + cw, y + 292.0f };
            g_ui.DrawCard(g_surface, cc);
            g_ui.DrawTextBox(g_surface, Tr(L"Farbkalibrierung: Monitor ", L"Color Calibration: Monitor ") + std::to_wstring(g_selectedColorMon + 1),
                             D2D1::RectF(cc.left + 14.0f, cc.top + 10.0f, cc.right - 140.0f, cc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            g_ui.DrawButton(g_surface, ID_BTN_CLR_RESET,
                            D2D1::RectF(cc.right - 128.0f, cc.top + 10.0f, cc.right - 14.0f, cc.top + 34.0f),
                            Tr(L"Zurücksetzen", L"Reset"), s2p::d2d::ButtonKind::Secondary);

            g_ui.DrawToggleSwitch(g_surface, ID_TOG_CLR_HDR,
                                  D2D1::RectF(cc.left + 12.0f, cc.top + 40.0f, cc.right - 12.0f, cc.top + 78.0f),
                                  Tr(L"HDR-Ausgabe aktivieren (10-Bit / Gamma 2.2)", L"Enable HDR Output (10-Bit / Gamma 2.2)"),
                                  hdrSub, cfg.hdrOutputEnabled);

            const float half = (cw - 38.0f) * 0.5f;
            const float lx = cc.left + 14.0f;
            const float rx = cc.left + 24.0f + half;

            std::wostringstream gSs;
            gSs << std::fixed << std::setprecision(2) << cfg.gamma;

            g_ui.DrawSlider(g_surface, ID_SLD_CLR_BRIGHT, D2D1::RectF(lx, cc.top + 88.0f, lx + half, cc.top + 126.0f),
                            Tr(L"Helligkeit", L"Brightness"), std::to_wstring(static_cast<int>(std::lround(cfg.brightnessPct))) + L" %",
                            cfg.brightnessPct, 50.0f, 200.0f);
            g_ui.DrawSlider(g_surface, ID_SLD_CLR_CONTRAST, D2D1::RectF(rx, cc.top + 88.0f, cc.right - 14.0f, cc.top + 126.0f),
                            Tr(L"Kontrast", L"Contrast"), std::to_wstring(static_cast<int>(std::lround(cfg.contrastPct))) + L" %",
                            cfg.contrastPct, 60.0f, 140.0f);

            g_ui.DrawSlider(g_surface, ID_SLD_CLR_GAMMA, D2D1::RectF(lx, cc.top + 136.0f, lx + half, cc.top + 174.0f),
                            L"Gamma", gSs.str(), cfg.gamma * 100.0f, 160.0f, 280.0f);
            g_ui.DrawSlider(g_surface, ID_SLD_CLR_SAT, D2D1::RectF(rx, cc.top + 136.0f, cc.right - 14.0f, cc.top + 174.0f),
                            Tr(L"Sättigung", L"Saturation"), std::to_wstring(static_cast<int>(std::lround(cfg.saturationPct))) + L" %",
                            cfg.saturationPct, 50.0f, 160.0f);

            g_ui.DrawSlider(g_surface, ID_SLD_CLR_RED, D2D1::RectF(lx, cc.top + 184.0f, lx + half, cc.top + 222.0f),
                            Tr(L"Rot-Gain", L"Red Gain"), std::to_wstring(static_cast<int>(std::lround(cfg.redGainPct))) + L" %",
                            cfg.redGainPct, 70.0f, 130.0f);
            g_ui.DrawSlider(g_surface, ID_SLD_CLR_GREEN, D2D1::RectF(rx, cc.top + 184.0f, cc.right - 14.0f, cc.top + 222.0f),
                            Tr(L"Grün-Gain", L"Green Gain"), std::to_wstring(static_cast<int>(std::lround(cfg.greenGainPct))) + L" %",
                            cfg.greenGainPct, 70.0f, 130.0f);

            g_ui.DrawSlider(g_surface, ID_SLD_CLR_BLUE, D2D1::RectF(lx, cc.top + 232.0f, lx + half, cc.top + 270.0f),
                            Tr(L"Blau-Gain", L"Blue Gain"), std::to_wstring(static_cast<int>(std::lround(cfg.blueGainPct))) + L" %",
                            cfg.blueGainPct, 70.0f, 130.0f);
            g_ui.DrawTextBox(g_surface, Tr(L"Änderungen wirken sofort live im Stream-Fenster.", L"Changes apply live in the stream window."),
                             D2D1::RectF(rx, cc.top + 236.0f, cc.right - 14.0f, cc.top + 270.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            y += 304.0f;
        }
    } else if (g_activeTab == 2) {
        // ==================== TAB 2: DATEITRANSFER ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Dateitransfer & Verlauf", L"File Transfer & History"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        {
            D2D1_RECT_F dz{ left, y, left + cw, y + 188.0f };
            g_ui.DrawCard(g_surface, dz);

            D2D1_RECT_F dashRc{ dz.left + 14.0f, dz.top + 14.0f, dz.right - 14.0f, dz.top + 96.0f };
            g_ui.DrawCard(g_surface, dashRc, true, g_ui.HotId() == ID_DROP_ZONE, false, 8.0f);
            g_ui.DrawIcon(g_surface, s2p::d2d::IconKind::Upload,
                          D2D1::RectF(dashRc.left + (dashRc.right - dashRc.left) * 0.5f - 12.0f, dashRc.top + 12.0f,
                                      dashRc.left + (dashRc.right - dashRc.left) * 0.5f + 12.0f, dashRc.top + 36.0f),
                          pal.accent);
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Dateien oder Ordner hierher ziehen (oder direkt ins Stream-Fenster!)",
                                L"Drop files or folders here (or directly onto the Stream Window!)"),
                             D2D1::RectF(dashRc.left + 16.0f, dashRc.top + 40.0f, dashRc.right - 16.0f, dashRc.top + 62.0f),
                             g_surface.FontBodyBold(), pal.textPrimary, DWRITE_TEXT_ALIGNMENT_CENTER);
            g_ui.DrawTextBox(g_surface,
                             st.sessionActive ? Tr(L"Direktübertragung zum Surface Laptop über TCP-Port 48214",
                                                   L"Direct transfer to Surface Laptop on TCP port 48214")
                                              : Tr(L"Aktive Session erforderlich", L"Active session required"),
                             D2D1::RectF(dashRc.left + 16.0f, dashRc.top + 62.0f, dashRc.right - 16.0f, dashRc.top + 82.0f),
                             g_surface.FontCaption(), pal.textSecondary, DWRITE_TEXT_ALIGNMENT_CENTER);
            g_ui.AddHit({ ID_DROP_ZONE, 0, s2p::d2d::HitKind::DropZone, dashRc, 0, 0, true });

            const bool showCancel = st.fileStats.transferring;
            const int btnCount = showCancel ? 4 : 3;
            const float bw = (cw - 28.0f - static_cast<float>(btnCount - 1) * 8.0f) / static_cast<float>(btnCount);
            float bx = dz.left + 14.0f;
            g_ui.DrawButton(g_surface, ID_BTN_SENDFILES, D2D1::RectF(bx, dz.top + 106.0f, bx + bw, dz.top + 138.0f),
                            Tr(L"Dateien senden", L"Send files"), s2p::d2d::ButtonKind::Primary,
                            st.fileStats.active, s2p::d2d::IconKind::Upload);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_SENDFOLDERS, D2D1::RectF(bx, dz.top + 106.0f, bx + bw, dz.top + 138.0f),
                            Tr(L"Ordner senden", L"Send folders"), s2p::d2d::ButtonKind::Secondary,
                            st.fileStats.active, s2p::d2d::IconKind::Folder);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_OPENDL, D2D1::RectF(bx, dz.top + 106.0f, showCancel ? (bx + bw) : (dz.right - 14.0f), dz.top + 138.0f),
                            Tr(L"Empfangsordner", L"Download folder"), s2p::d2d::ButtonKind::Secondary);
            if (showCancel) {
                bx += bw + 8.0f;
                g_ui.DrawButton(g_surface, ID_BTN_CANCELFILE, D2D1::RectF(bx, dz.top + 106.0f, dz.right - 14.0f, dz.top + 138.0f),
                                Tr(L"Abbrechen", L"Cancel"), s2p::d2d::ButtonKind::Danger);
            }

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
        g_ui.DrawTextBox(g_surface, Tr(L"KVM, Quick-HUD & Tastenkürzel", L"KVM, Quick-HUD & Hotkeys"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        // Card: KVM & Quick-HUD
        {
            D2D1_RECT_F kc{ left, y, left + cw, y + 230.0f };
            g_ui.DrawCard(g_surface, kc);
            g_ui.DrawTextBox(g_surface, Tr(L"KVM & In-Stream Quick-HUD (100% Hook-Frei)", L"KVM & In-Stream Quick-HUD (100% Hook-Free)"),
                             D2D1::RectF(kc.left + 14.0f, kc.top + 10.0f, kc.right - 14.0f, kc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);

            const float half = (cw - 36.0f) * 0.5f;
            const wchar_t* edgeLbls[5] = {
                Tr(L"Edge-KVM: Aus (Klick / Strg+Alt+K)", L"Edge KVM: Off (Click / Hotkey)"),
                Tr(L"Edge-KVM: Linker Rand", L"Edge KVM: Left edge"),
                Tr(L"Edge-KVM: Rechter Rand", L"Edge KVM: Right edge"),
                Tr(L"Edge-KVM: Oberer Rand", L"Edge KVM: Top edge"),
                Tr(L"Edge-KVM: Unterer Rand", L"Edge KVM: Bottom edge")
            };
            int edgeIdx = std::clamp<int>(static_cast<int>(g_edgeKvmMode), 0, 4);
            g_rcDropEdgeKvm = D2D1::RectF(kc.left + 14.0f, kc.top + 40.0f, kc.left + 14.0f + half, kc.top + 72.0f);
            g_ui.DrawDropdown(g_surface, ID_DROP_EDGE_KVM, g_rcDropEdgeKvm, edgeLbls[edgeIdx]);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_CLIPBOARD,
                                  D2D1::RectF(kc.left + 22.0f + half, kc.top + 38.0f, kc.right - 12.0f, kc.top + 74.0f),
                                  Tr(L"Zwischenablage sync", L"Clipboard sync"), L"", g_clipboardEnabled);

            g_ui.DrawSlider(g_surface, ID_SLD_MOUSE_SPEED,
                            D2D1::RectF(kc.left + 14.0f, kc.top + 84.0f, kc.left + 14.0f + half, kc.top + 122.0f),
                            Tr(L"Maus-Tempo", L"Mouse speed"), std::to_wstring(g_mouseSpeedPct) + L" %",
                            static_cast<float>(g_mouseSpeedPct), 50.0f, 300.0f);
            g_ui.DrawSlider(g_surface, ID_SLD_SCROLL_SPEED,
                            D2D1::RectF(kc.left + 22.0f + half, kc.top + 84.0f, kc.right - 14.0f, kc.top + 122.0f),
                            Tr(L"Scroll-Tempo", L"Scroll speed"), std::to_wstring(g_scrollSpeedPct) + L" %",
                            static_cast<float>(g_scrollSpeedPct), 50.0f, 400.0f);

            g_ui.DrawToggleSwitch(g_surface, ID_TOG_HUD_VISIBLE,
                                  D2D1::RectF(kc.left + 12.0f, kc.top + 134.0f, kc.left + 12.0f + half, kc.top + 172.0f),
                                  Tr(L"Quick-HUD anzeigen", L"Show Quick-HUD"), L"", g_hudVisible);
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_HUD_AUTOHIDE,
                                  D2D1::RectF(kc.left + 22.0f + half, kc.top + 134.0f, kc.right - 12.0f, kc.top + 172.0f),
                                  Tr(L"Quick-HUD Auto-Hide", L"Quick-HUD Auto-Hide"),
                                  Tr(L"Am oberen Rand einklappen", L"Collapse at top edge"), g_hudAutoHide);

            const wchar_t* kbLbls[2] = {
                Tr(L"Tastatur: Scancode (Laptop-Layout)", L"Keyboard: Scancode (Laptop layout)"),
                Tr(L"Tastatur: Unicode (PC-Layout)", L"Keyboard: Unicode (PC layout)")
            };
            const int kbIdx = std::clamp<int>(static_cast<int>(g_kvmKbMode), 0, 1);
            g_rcDropKvmKb = D2D1::RectF(kc.left + 14.0f, kc.top + 182.0f, kc.left + 14.0f + half, kc.top + 214.0f);
            g_ui.DrawDropdown(g_surface, ID_DROP_KVM_KB, g_rcDropKvmKb, kbLbls[kbIdx]);
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Scancode: 1:1 Tastenposition · Unicode: exaktes PC-Layout (z.B. Umlaute).",
                                L"Scancode: physical key pos · Unicode: exact PC-side character mapping."),
                             D2D1::RectF(kc.left + 22.0f + half, kc.top + 180.0f, kc.right - 14.0f, kc.top + 216.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            y += 242.0f;
        }

        // Card: Configurable Hotkeys (Stream Window & Global Panic Release)
        {
            D2D1_RECT_F hkRc{ left, y, left + cw, y + 270.0f };
            g_ui.DrawCard(g_surface, hkRc);
            g_ui.DrawTextBox(g_surface, Tr(L"Tastenkürzel (Stream & Notfall-Freigabe)", L"Hotkeys (Stream & Panic Release)"),
                             D2D1::RectF(hkRc.left + 14.0f, hkRc.top + 10.0f, hkRc.right - 150.0f, hkRc.top + 32.0f),
                             g_surface.FontHeading(), pal.textPrimary);
            g_ui.DrawButton(g_surface, ID_BTN_HK_RESET,
                            D2D1::RectF(hkRc.right - 134.0f, hkRc.top + 10.0f, hkRc.right - 14.0f, hkRc.top + 34.0f),
                            Tr(L"Standard", L"Reset"), s2p::d2d::ButtonKind::Secondary);

            std::vector<s2p::HotkeyBinding> list = {
                g_hotkeys.toggleKvm, g_hotkeys.toggleFullscreen, g_hotkeys.exitFullscreenKvm,
                g_hotkeys.toggleHud, g_hotkeys.panicRelease
            };
            auto conflicts = s2p::FindHotkeyConflicts(list);
            const wchar_t* labels[5] = {
                Tr(L"KVM (Maus/Tastatur) umschalten", L"Toggle KVM capture"),
                Tr(L"Vollbild / Fenster wechseln", L"Toggle Fullscreen"),
                Tr(L"Vollbild & KVM verlassen", L"Exit Fullscreen & KVM"),
                Tr(L"Quick-HUD ein-/ausblenden", L"Toggle Quick-HUD"),
                Tr(L"Notfall-KVM-Freigabe (Global)", L"Emergency KVM Panic Release (Global)")
            };
            float hy = hkRc.top + 42.0f;
            for (int i = 0; i < 5; ++i) {
                bool rec = (g_recordingHotkeyIdx == i);
                std::wstring keyTxt = rec ? Tr(L"Taste drücken...", L"Press key...") : s2p::FormatHotkey(list[i]);
                g_ui.DrawHotkeyRow(g_surface, ID_HOTKEY_ROW_BASE + i,
                                   D2D1::RectF(hkRc.left + 14.0f, hy, hkRc.right - 14.0f, hy + 34.0f),
                                   labels[i], keyTxt, rec, !rec && conflicts[i]);
                hy += 38.0f;
            }
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Klicken und Kombination drücken (ESC bricht Aufnahme ab).",
                                L"Click a pill and press a key combination (ESC cancels)."),
                             D2D1::RectF(hkRc.left + 14.0f, hkRc.bottom - 28.0f, hkRc.right - 14.0f, hkRc.bottom - 8.0f),
                             g_surface.FontCaption(), pal.textSecondary);
            y += 282.0f;
        }

        // Card: Darstellung, System, Firewall & Trusted Laptops
        {
            D2D1_RECT_F sc{ left, y, left + cw, y + 226.0f };
            g_ui.DrawCard(g_surface, sc);
            g_ui.DrawTextBox(g_surface, Tr(L"Darstellung, System & Sicherheit", L"Appearance, System & Security"),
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
            g_ui.DrawToggleSwitch(g_surface, ID_TOG_ENCRYPT,
                                  D2D1::RectF(sc.left + 12.0f, sc.top + 128.0f, sc.right - 12.0f, sc.top + 166.0f),
                                  Tr(L"LAN-Verschlüsselung (ECDH + AES-256-GCM)", L"LAN Encryption (ECDH + AES-256-GCM)"),
                                  Tr(L"Verschlüsselt Video, Audio, KVM & Dateitransfer (ab nächster Session)",
                                     L"Encrypts video, audio, KVM & file transfers (next session)"),
                                  g_encryptionEnabled);

            const float bw3 = (cw - 28.0f - 16.0f) / 3.0f;
            float bx = sc.left + 14.0f;
            const bool updAvail = g_pendingUpdate.valid && g_pendingUpdate.updateAvailable;
            std::wstring updLbl = g_updateBusy.load() ? Tr(L"Prüfe...", L"Checking...")
                : (updAvail ? (L"Update: v" + s2p::FormatAppVersion(g_pendingUpdate.version))
                            : Tr(L"Updates prüfen", L"Check updates"));
            g_ui.DrawButton(g_surface, ID_BTN_UPDATE, D2D1::RectF(bx, sc.top + 176.0f, bx + bw3, sc.top + 210.0f),
                            updLbl, updAvail ? s2p::d2d::ButtonKind::Primary : s2p::d2d::ButtonKind::Secondary, !g_updateBusy.load());
            bx += bw3 + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_FIREWALL, D2D1::RectF(bx, sc.top + 176.0f, bx + bw3, sc.top + 210.0f),
                            Tr(L"Firewall-Ports", L"Firewall Ports"), s2p::d2d::ButtonKind::Secondary);
            bx += bw3 + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_TRUSTED, D2D1::RectF(bx, sc.top + 176.0f, sc.right - 14.0f, sc.top + 210.0f),
                            Tr(L"Vertraute Laptops", L"Trusted Laptops"), s2p::d2d::ButtonKind::Secondary, true, s2p::d2d::IconKind::Shield);
            y += 238.0f;
        }
    } else {
        // ==================== TAB 4: DIAGNOSE ====================
        g_ui.DrawTextBox(g_surface, Tr(L"Diagnose & Protokoll", L"Diagnostics & Log"),
                         D2D1::RectF(left, y, left + cw, y + 26.0f), g_surface.FontTitle(), pal.textPrimary);
        y += 34.0f;

        {
            D2D1_RECT_F dc{ left, y, left + cw, y + 128.0f };
            g_ui.DrawCard(g_surface, dc);
            std::wostringstream sum;
            sum << L"Version: v" << s2p::FormatAppVersion(s2p::CurrentAppVersion()) << L"  |  " << st.stateText
                << L"  |  " << (st.encrypted ? (st.encryptionLabel.empty() ? L"AES-256-GCM" : st.encryptionLabel)
                                             : (g_encryptionEnabled ? Tr(L"AES-GCM bereit", L"AES-GCM ready") : Tr(L"Unverschlüsselt", L"Unencrypted")))
                << L"\r\nPC-IPs: ";
            for (size_t i = 0; i < st.localIps.size(); ++i) {
                if (i > 0) sum << L", ";
                sum << s2p::Utf8ToWide(st.localIps[i]);
            }
            if (!st.streams.empty()) {
                const auto& s0 = st.streams[0];
                sum << L"\r\nStream #0: " << s0.width << L"×" << s0.height << L" · " << s0.codecName
                    << L" · " << std::fixed << std::setprecision(1) << s0.fps << L" FPS · Dec "
                    << s0.avgDecodeMs << L" ms · Jitter " << s0.networkJitterMs << L" ms · FEC L"
                    << static_cast<int>(st.fecLevel) << L" (" << s0.fecPacketsRecovered << L"/" << s0.fecFramesDropped << L")";
                if (st.fileQosLimitBps > 0) {
                    sum << L" · QoS " << (st.fileQosLimitBps / (1024ull * 1024ull)) << L" MB/s";
                }
            }
            g_ui.DrawTextBox(g_surface, sum.str(),
                             D2D1::RectF(dc.left + 14.0f, dc.top + 10.0f, dc.right - 14.0f, dc.top + 76.0f),
                             g_surface.FontBody(), pal.textPrimary, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

            const float bw = (cw - 28.0f - 32.0f) * 0.2f;
            float bx = dc.left + 14.0f;
            g_ui.DrawButton(g_surface, ID_BTN_OPEN_LOGDIR, D2D1::RectF(bx, dc.top + 84.0f, bx + bw, dc.top + 116.0f),
                            Tr(L"Log-Ordner", L"Log Folder"), s2p::d2d::ButtonKind::Secondary, true, s2p::d2d::IconKind::Folder);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_OPEN_LOG, D2D1::RectF(bx, dc.top + 84.0f, bx + bw, dc.top + 116.0f),
                            Tr(L"Log öffnen", L"Open Log"), s2p::d2d::ButtonKind::Secondary);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_COPY_LOG, D2D1::RectF(bx, dc.top + 84.0f, bx + bw, dc.top + 116.0f),
                            Tr(L"Log kopieren", L"Copy Log"), s2p::d2d::ButtonKind::Secondary);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_DIAG_ZIP, D2D1::RectF(bx, dc.top + 84.0f, bx + bw, dc.top + 116.0f),
                            Tr(L"Diagnose-ZIP", L"Export ZIP"), s2p::d2d::ButtonKind::AccentSoft, true, s2p::d2d::IconKind::Download);
            bx += bw + 8.0f;
            g_ui.DrawButton(g_surface, ID_BTN_FIREWALL, D2D1::RectF(bx, dc.top + 84.0f, dc.right - 14.0f, dc.top + 116.0f),
                            Tr(L"Firewall", L"Firewall"), s2p::d2d::ButtonKind::Secondary);
            y += 140.0f;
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

    // 3. Inline Modal: Vertraute Laptops
    if (g_trustedModalOpen) {
        g_ui.AddHit({ ID_MODAL_BACKDROP, 0, s2p::d2d::HitKind::ModalBackdrop,
                      D2D1::RectF(0, 0, vpW, vpH), 0, 0, true });
        rt->FillRectangle(D2D1::RectF(0, 0, vpW, vpH), g_surface.Brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.52f)));

        const float mw = std::min(620.0f, vpW - 60.0f);
        const float mh = std::min(430.0f, vpH - 60.0f);
        D2D1_RECT_F mrc{ (vpW - mw) * 0.5f, (vpH - mh) * 0.5f, (vpW + mw) * 0.5f, (vpH + mh) * 0.5f };
        rt->FillRoundedRectangle(D2D1::RoundedRect(mrc, 12.0f, 12.0f), g_surface.Brush(pal.bgPopup));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(mrc, 12.0f, 12.0f), g_surface.Brush(pal.borderStrong), 1.4f);

        g_ui.DrawTextBox(g_surface, Tr(L"Vertraute Laptops (PIN-Kopplung & MAC)", L"Trusted Laptops (PIN Pairing & MAC)"),
                         D2D1::RectF(mrc.left + 18.0f, mrc.top + 14.0f, mrc.right - 110.0f, mrc.top + 38.0f),
                         g_surface.FontTitle(), pal.textPrimary);
        g_ui.DrawButton(g_surface, ID_MODAL_CLOSE,
                        D2D1::RectF(mrc.right - 98.0f, mrc.top + 14.0f, mrc.right - 16.0f, mrc.top + 42.0f),
                        Tr(L"Schließen", L"Close"), s2p::d2d::ButtonKind::Secondary);

        float ry = mrc.top + 56.0f;
        if (g_trustedCache.empty()) {
            g_ui.DrawTextBox(g_surface,
                             Tr(L"Noch keine vertrauten Laptops gespeichert.", L"No trusted laptops saved yet."),
                             D2D1::RectF(mrc.left + 18.0f, ry, mrc.right - 18.0f, ry + 32.0f),
                             g_surface.FontBody(), pal.textSecondary);
        } else {
            const size_t maxRows = std::min<size_t>(g_trustedCache.size(), 8);
            for (size_t i = 0; i < maxRows; ++i) {
                const auto& e = g_trustedCache[i];
                D2D1_RECT_F rowRc{ mrc.left + 16.0f, ry, mrc.right - 16.0f, ry + 36.0f };
                g_ui.DrawCard(g_surface, rowRc, false, false, false, 6.0f);
                std::wstring macTxt = !e.macStr.empty() ? e.macStr : L"LAN";
                std::wstring line = (e.name.empty() ? L"Laptop" : e.name) + L" · " + e.lastIp + L" · " + macTxt;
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
                        Tr(L"Alle entfernen", L"Clear all"), s2p::d2d::ButtonKind::Danger, !g_trustedCache.empty());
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
            L"Eine neue Version von Screen2PC ist auf GitHub verfügbar. Klicke auf „Jetzt installieren“, um das Update automatisch herunterzuladen, zu installieren und neu zu starten.\n\n(100 % treiberfrei — die App startet automatisch neu.)",
            L"A new version of Screen2PC is available on GitHub. Click \"Install Now\" to automatically download, install, and restart Screen2PC.\n\n(100% driver-free — the app restarts automatically.)");
        g_ui.DrawUpdateModal(g_surface, uids, udata);
    }

    // 4. Floating Popups & Toast
    g_ui.DrawOpenDropdownPopup(g_surface);

    if (!g_toastMsg.empty()) {
        if (GetTickCount64() >= g_toastUntilMs) {
            g_toastMsg.clear();
        } else {
            g_ui.DrawToast(g_surface, g_toastMsg, g_toastError ? pal.danger : pal.success);
        }
    } else if (!g_remoteStatusBanner.empty()) {
        if (GetTickCount64() >= g_remoteStatusUntilMs) {
            g_remoteStatusBanner.clear();
        } else {
            g_ui.DrawToast(g_surface, g_remoteStatusBanner, pal.accent);
        }
    }

    g_ui.EndFrame(totalContentH, vpRc.bottom - vpRc.top);
    g_surface.EndPaint(targetDc);
}

void HandleUiInteraction(HWND hwnd, const s2p::d2d::UiInteractionResult& res) {
    if (res.sliderId != 0 && g_engine) {
        const float v = res.sliderValue;
        switch (res.sliderId) {
        case ID_SLD_AUDIO_VOL:
            g_audioVolumePct = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(v)), 0, 100));
            g_engine->SetAudioVolumePct(g_audioVolumePct);
            g_audioVolIniDirty = true;
            break;
        case ID_SLD_MOUSE_SPEED:
            g_mouseSpeedPct = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(v)), 50, 300));
            g_engine->SetKvmMouseSpeedPct(g_mouseSpeedPct);
            g_kvmSpeedIniDirty = true;
            break;
        case ID_SLD_SCROLL_SPEED:
            g_scrollSpeedPct = static_cast<uint32_t>(std::clamp<int>(static_cast<int>(std::lround(v)), 50, 400));
            g_engine->SetKvmScrollSpeedPct(g_scrollSpeedPct);
            g_kvmSpeedIniDirty = true;
            break;
        case ID_SLD_CLR_BRIGHT:
        case ID_SLD_CLR_CONTRAST:
        case ID_SLD_CLR_GAMMA:
        case ID_SLD_CLR_SAT:
        case ID_SLD_CLR_RED:
        case ID_SLD_CLR_GREEN:
        case ID_SLD_CLR_BLUE: {
            auto cfg = g_engine->GetMonitorColorConfig(g_selectedColorMon);
            if (res.sliderId == ID_SLD_CLR_BRIGHT) cfg.brightnessPct = v;
            else if (res.sliderId == ID_SLD_CLR_CONTRAST) cfg.contrastPct = v;
            else if (res.sliderId == ID_SLD_CLR_GAMMA) cfg.gamma = v / 100.0f;
            else if (res.sliderId == ID_SLD_CLR_SAT) cfg.saturationPct = v;
            else if (res.sliderId == ID_SLD_CLR_RED) cfg.redGainPct = v;
            else if (res.sliderId == ID_SLD_CLR_GREEN) cfg.greenGainPct = v;
            else if (res.sliderId == ID_SLD_CLR_BLUE) cfg.blueGainPct = v;
            s2p::ClampColorConfig(cfg);
            g_engine->SetMonitorColorConfig(g_selectedColorMon, cfg);
            g_colorIniDirty = true;
            break;
        }
        default: break;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (res.dropdownId != 0 && res.dropdownIndex >= 0) {
        const int idx = res.dropdownIndex;
        if (res.dropdownId == ID_DROP_LAPTOPS) {
            if (idx >= 0 && idx < static_cast<int>(g_remoteLaptops.size())) {
                g_selectedLaptopIdx = idx;
            }
        } else if (res.dropdownId == ID_DROP_AUDIO_DEV) {
            if (idx == 0) {
                g_audioOutputDeviceId.clear();
            } else if (idx - 1 < static_cast<int>(g_audioDevices.size())) {
                g_audioOutputDeviceId = g_audioDevices[static_cast<size_t>(idx - 1)].id;
            }
            SaveStrPref(L"AudioOutputDevice", g_audioOutputDeviceId);
            if (g_engine) g_engine->SetAudioOutputDeviceId(g_audioOutputDeviceId);
        } else if (res.dropdownId == ID_DROP_EDGE_KVM) {
            g_edgeKvmMode = static_cast<s2p::EdgeKvmMode>(std::clamp(idx, 0, 4));
            SaveUintPref(L"EdgeKvmMode", static_cast<uint32_t>(g_edgeKvmMode));
            if (g_engine) g_engine->SetEdgeKvmMode(g_edgeKvmMode);
        } else if (res.dropdownId == ID_DROP_KVM_KB) {
            g_kvmKbMode = static_cast<s2p::KvmKeyboardMode>(std::clamp(idx, 0, 1));
            SaveUintPref(L"KvmKeyboardMode", static_cast<uint32_t>(g_kvmKbMode));
            if (g_engine) g_engine->SetKvmKeyboardMode(g_kvmKbMode);
        } else if (res.dropdownId == ID_DROP_THEME) {
            g_themeMode = std::clamp(idx, 0, 2);
            SaveUintPref(L"ThemeMode", static_cast<uint32_t>(g_themeMode));
            g_surface.ApplyTheme(hwnd, ResolveDarkTheme());
        } else if (res.dropdownId == ID_DROP_LANG) {
            g_langMode = std::clamp(idx, 0, 2);
            s2p::lang::SetLangMode(g_langMode);
            SaveUintPref(L"Language", static_cast<uint32_t>(g_langMode));
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    const int id = res.clickedId;
    if (id == 0) return;

    if (id >= ID_NAV_BASE && id <= ID_NAV_BASE + 4) {
        g_activeTab = id - ID_NAV_BASE;
        g_recordingHotkeyIdx = -1;
        g_ui.SetScrollY(0.0f);
        g_ui.CloseDropdown();
        if (g_activeTab == 0) RefreshAudioDeviceList();
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    if (id >= ID_PROFILE_BASE + 1 && id <= ID_PROFILE_BASE + 3) {
        auto profId = static_cast<s2p::DesktopProfileId>(id - ID_PROFILE_BASE);
        if (g_engine) g_engine->ApplyDesktopProfile(profId);
        ShowToast(std::wstring(Tr(L"Profil aktiviert: ", L"Profile active: ")) +
                  s2p::DesktopProfileShortLabel(profId, s2p::lang::IsEnglish()));
        return;
    }

    if (id == ID_DROP_LAPTOPS) {
        std::vector<std::wstring> items;
        for (const auto& e : g_remoteLaptops) {
            items.push_back((e.name.empty() ? L"Laptop" : e.name) + L" (" + e.lastIp + L")");
        }
        g_ui.OpenDropdown(ID_DROP_LAPTOPS, g_rcDropLaptops, items, g_selectedLaptopIdx);
        return;
    }
    if (id == ID_DROP_AUDIO_DEV) {
        RefreshAudioDeviceList();
        std::vector<std::wstring> items = { Tr(L"Systemstandard (Standardgerät)", L"System Default Device") };
        int sel = 0;
        for (size_t i = 0; i < g_audioDevices.size(); ++i) {
            items.push_back(g_audioDevices[i].name);
            if (!g_audioOutputDeviceId.empty() && g_audioDevices[i].id == g_audioOutputDeviceId) {
                sel = static_cast<int>(i + 1);
            }
        }
        g_ui.OpenDropdown(ID_DROP_AUDIO_DEV, g_rcDropAudioDev, items, sel);
        return;
    }
    if (id == ID_DROP_EDGE_KVM) {
        g_ui.OpenDropdown(ID_DROP_EDGE_KVM, g_rcDropEdgeKvm,
                          { Tr(L"Aus", L"Off"), Tr(L"Linker Rand", L"Left edge"), Tr(L"Rechter Rand", L"Right edge"),
                            Tr(L"Oberer Rand", L"Top edge"), Tr(L"Unterer Rand", L"Bottom edge") },
                          static_cast<int>(g_edgeKvmMode));
        return;
    }
    if (id == ID_DROP_KVM_KB) {
        g_ui.OpenDropdown(ID_DROP_KVM_KB, g_rcDropKvmKb,
                          { Tr(L"Scancode (Laptop-Layout)", L"Scancode (Laptop layout)"),
                            Tr(L"Unicode (PC-Layout)", L"Unicode (PC layout)") },
                          static_cast<int>(g_kvmKbMode));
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

    if (id >= ID_MON_CARD_BASE && id < ID_MON_CARD_BASE + 8) {
        g_selectedColorMon = static_cast<uint32_t>(id - ID_MON_CARD_BASE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return;
    }

    switch (id) {
    case ID_BTN_PROBE:        StartAsyncRemoteProbe(); break;
    case ID_BTN_REMOTE_CONN:
        if (g_selectedLaptopIdx >= 0 && g_selectedLaptopIdx < static_cast<int>(g_remoteLaptops.size())) {
            StartAsyncRemoteConnect(g_remoteLaptops[g_selectedLaptopIdx], false);
        }
        break;
    case ID_BTN_WOL:
        if (g_engine && g_selectedLaptopIdx >= 0 && g_selectedLaptopIdx < static_cast<int>(g_remoteLaptops.size())) {
            if (g_engine->SendWakeOnLanToLaptop(g_remoteLaptops[g_selectedLaptopIdx])) {
                ShowToast(Tr(L"Wake-on-LAN Paket gesendet", L"Wake-on-LAN packet sent"));
            } else {
                ShowToast(Tr(L"Wake-on-LAN fehlgeschlagen", L"Wake-on-LAN failed"), true);
            }
        }
        break;
    case ID_BTN_SHOW_STREAMS:
        if (g_engine) g_engine->ShowHiddenStreamWindows();
        break;
    case ID_BTN_DISCONN:
        if (g_engine && !g_disconnBusy.exchange(true)) {
            if (g_disconnThread.joinable()) g_disconnThread.join();
            g_disconnThread = std::thread([]() {
                if (g_engine && !g_closing.load()) g_engine->DisconnectSession();
                g_disconnBusy = false;
                if (!g_closing.load() && g_hwnd) PostMessageW(g_hwnd, WM_DISCONNECT_DONE, 0, 0);
            });
        }
        break;

    case ID_TOG_AUDIO:
        g_audioEnabled = !g_audioEnabled;
        SaveBoolPref(L"AudioEnabled", g_audioEnabled);
        if (g_engine) {
            g_engine->SetActiveProfile(s2p::DesktopProfileId::Custom);
            g_activeProfile = s2p::DesktopProfileId::Custom;
            SaveUintPref(L"ActiveProfile", 0);
            g_engine->SetAudioEnabled(g_audioEnabled);
        }
        break;
    case ID_TOG_AUDIO_MUTE:
        g_audioMuted = !g_audioMuted;
        SaveBoolPref(L"AudioMuted", g_audioMuted);
        if (g_engine) g_engine->SetAudioMuted(g_audioMuted);
        break;
    case ID_TOG_SMOOTH:
        g_smoothVSync = !g_smoothVSync;
        SaveBoolPref(L"SmoothVSync", g_smoothVSync);
        if (g_engine) {
            g_engine->SetActiveProfile(s2p::DesktopProfileId::Custom);
            g_activeProfile = s2p::DesktopProfileId::Custom;
            SaveUintPref(L"ActiveProfile", 0);
            g_engine->SetSmoothVSync(g_smoothVSync);
        }
        break;
    case ID_TOG_KVM:
        g_kvmEnabled = !g_kvmEnabled;
        SaveBoolPref(L"KvmEnabled", g_kvmEnabled);
        if (g_engine) g_engine->SetKvmEnabled(g_kvmEnabled);
        break;
    case ID_TOG_FULLSCR:
        g_startFullscreen = !g_startFullscreen;
        SaveBoolPref(L"StartFullscreen", g_startFullscreen);
        if (g_engine) g_engine->SetStartFullscreen(g_startFullscreen);
        break;
    case ID_TOG_HUD_VISIBLE:
        g_hudVisible = !g_hudVisible;
        SaveBoolPref(L"StreamHudEnabled", g_hudVisible);
        if (g_engine) g_engine->SetStreamHudEnabled(g_hudVisible);
        break;
    case ID_TOG_HUD_AUTOHIDE:
        g_hudAutoHide = !g_hudAutoHide;
        SaveBoolPref(L"HudAutoHide", g_hudAutoHide);
        if (g_engine) g_engine->SetHudAutoHide(g_hudAutoHide);
        break;
    case ID_TOG_CLIPBOARD:
        g_clipboardEnabled = !g_clipboardEnabled;
        SaveBoolPref(L"ClipboardSync", g_clipboardEnabled);
        if (g_engine) g_engine->SetClipboardEnabled(g_clipboardEnabled);
        break;

    case ID_TOG_CLR_HDR:
        if (g_engine) {
            auto cfg = g_engine->GetMonitorColorConfig(g_selectedColorMon);
            cfg.hdrOutputEnabled = !cfg.hdrOutputEnabled;
            g_engine->SetMonitorColorConfig(g_selectedColorMon, cfg);
            s2p::SaveMonitorColorConfigIni(GetReceiverIniPath(), g_selectedColorMon, cfg);
        }
        break;
    case ID_BTN_CLR_RESET:
        if (g_engine) {
            s2p::MonitorColorConfig def{};
            g_engine->SetMonitorColorConfig(g_selectedColorMon, def);
            s2p::SaveMonitorColorConfigIni(GetReceiverIniPath(), g_selectedColorMon, def);
            ShowToast(Tr(L"Farbkalibrierung zurückgesetzt", L"Color calibration reset"));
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

    case ID_BTN_HK_RESET:
        g_hotkeys = s2p::ReceiverHotkeys{};
        g_recordingHotkeyIdx = -1;
        s2p::SaveReceiverHotkeys(GetReceiverIniPath(), g_hotkeys);
        if (g_engine) g_engine->SetReceiverHotkeys(g_hotkeys);
        ApplyReceiverPanicHotkey(hwnd);
        ShowToast(Tr(L"Standard-Tastenkürzel wiederhergestellt", L"Default hotkeys restored"));
        break;

    case ID_TOG_AUTOSTART: {
        bool want = !g_autostart;
        if (s2p::SetAutostartEnabled(want)) g_autostart = want;
        else ShowToast(Tr(L"Autostart konnte nicht geändert werden", L"Could not update autostart"), true);
        break;
    }
    case ID_TOG_AUTOUPDATE:
        g_autoUpdate = !g_autoUpdate;
        SaveBoolPref(L"AutoUpdateCheck", g_autoUpdate);
        if (g_autoUpdate) {
            g_updateRetryCount = 0;
            g_nextPeriodicUpdateMs = GetTickCount64() + s2p::kAutoUpdatePeriodicIntervalMs;
            StartAsyncUpdateCheck(false);
        } else {
            KillTimer(hwnd, TIMER_UPDATE_CHECK);
            g_nextPeriodicUpdateMs = 0;
        }
        break;
    case ID_TOG_ENCRYPT:
        g_encryptionEnabled = !g_encryptionEnabled;
        SaveBoolPref(L"EncryptionEnabled", g_encryptionEnabled);
        if (g_engine) g_engine->SetEncryptionEnabled(g_encryptionEnabled);
        ShowToast(Tr(L"LAN-Verschlüsselung ab nächster Session aktiv",
                     L"LAN encryption takes effect on next session"));
        break;
    case ID_BTN_SIDEBAR_UPDATE:
    case ID_BTN_UPDATE:
        if (g_pendingUpdate.valid && g_pendingUpdate.updateAvailable) OpenUpdateModal(hwnd, g_pendingUpdate, false);
        else StartAsyncUpdateCheck(true);
        break;
    case ID_BTN_FIREWALL:
        OpenFirewallPortsElevated();
        break;
    case ID_BTN_TRUSTED:
        if (g_engine) g_trustedCache = g_engine->GetTrustedDevices();
        g_trustedModalOpen = true;
        g_ui.CloseDropdown();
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
    case ID_BTN_DIAG_ZIP: {
        std::wostringstream rep;
        rep << L"Role: Receiver (PC)\r\nVersion: " << s2p::FormatAppVersion(s2p::CurrentAppVersion()) << L"\r\n";
        rep << L"EncryptionEnabled: " << (g_encryptionEnabled ? 1 : 0)
            << L" | EdgeKvmMode: " << static_cast<int>(g_edgeKvmMode)
            << L" | KvmKeyboardMode: " << static_cast<int>(g_kvmKbMode) << L"\r\n";
        if (g_engine) {
            const auto st = g_engine->GetStatus();
            rep << L"State: " << st.stateText << L" | SessionActive: " << (st.sessionActive ? 1 : 0)
                << L" | Encrypted: " << (st.encrypted ? 1 : 0)
                << L" | FEC Level: " << static_cast<int>(st.fecLevel)
                << L" | QoS Limit: " << st.fileQosLimitBps << L" B/s\r\n";
            for (const auto& s : st.streams) {
                rep << L"Stream #" << s.monitorIndex << L": " << s.width << L"x" << s.height
                    << L" | " << s.codecName << L" | " << s.fps << L" FPS | Dec "
                    << s.avgDecodeMs << L" ms | Jitter " << s.networkJitterMs << L" ms\r\n";
            }
        }
        std::wstring zipPath;
        if (s2p::ExportDiagnosticBundle(L"Receiver", GetReceiverIniPath(), rep.str(), zipPath)) {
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
        if (g_engine && g_engine->ClearAllTrustedDevices()) {
            g_trustedCache.clear();
            RefreshRemoteLaptopList();
            ShowToast(Tr(L"Alle vertrauten Laptops entfernt", L"Cleared all trusted laptops"));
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
            SaveStrPref(L"SkippedUpdateTag", g_skippedUpdateTag);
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
        if (id >= ID_EDGE_MAP_BASE && id <= ID_EDGE_MAP_BASE + 4) {
            g_edgeKvmMode = static_cast<s2p::EdgeKvmMode>(id - ID_EDGE_MAP_BASE);
            SaveUintPref(L"EdgeKvmMode", static_cast<uint32_t>(g_edgeKvmMode));
            if (g_engine) g_engine->SetEdgeKvmMode(g_edgeKvmMode);
        } else if (id >= ID_HOTKEY_ROW_BASE && id <= ID_HOTKEY_ROW_BASE + 4) {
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
            if (g_engine && idx >= 0 && idx < static_cast<int>(g_trustedCache.size())) {
                if (g_engine->SendWakeOnLanToLaptop(g_trustedCache[idx])) {
                    ShowToast(Tr(L"Wake-on-LAN Paket gesendet", L"Wake-on-LAN packet sent"));
                } else {
                    ShowToast(Tr(L"Wake-on-LAN fehlgeschlagen", L"Wake-on-LAN failed"), true);
                }
            }
        } else if (id >= ID_MODAL_DEL_BASE && id < ID_MODAL_DEL_BASE + 30) {
            int idx = id - ID_MODAL_DEL_BASE;
            if (g_engine && idx >= 0 && idx < static_cast<int>(g_trustedCache.size())) {
                if (g_engine->RemoveTrustedDeviceByKey(g_trustedCache[idx].key)) {
                    g_trustedCache = g_engine->GetTrustedDevices();
                    RefreshRemoteLaptopList();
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
        else if (g_recordingHotkeyIdx == 1) g_hotkeys.toggleFullscreen = nb;
        else if (g_recordingHotkeyIdx == 2) g_hotkeys.exitFullscreenKvm = nb;
        else if (g_recordingHotkeyIdx == 3) g_hotkeys.toggleHud = nb;
        else if (g_recordingHotkeyIdx == 4) g_hotkeys.panicRelease = nb;

        g_recordingHotkeyIdx = -1;
        s2p::SaveReceiverHotkeys(GetReceiverIniPath(), g_hotkeys);
        if (g_engine) g_engine->SetReceiverHotkeys(g_hotkeys);
        ApplyReceiverPanicHotkey(hwnd);
        ShowToast(Tr(L"Tastenkürzel gespeichert: ", L"Hotkey saved: ") + s2p::FormatHotkey(nb));
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    switch (msg) {
    case WM_CREATE:
        if (g_wmTaskbarCreated != 0) ChangeWindowMessageFilterEx(hwnd, g_wmTaskbarCreated, MSGFLT_ALLOW, nullptr);
        if (g_wmShowExisting != 0) ChangeWindowMessageFilterEx(hwnd, g_wmShowExisting, MSGFLT_ALLOW, nullptr);

        g_surface.Init(hwnd, ResolveDarkTheme());
        ApplyReceiverPanicHotkey(hwnd);
        RefreshAudioDeviceList();
        RefreshRemoteLaptopList();
        DragAcceptFiles(hwnd, TRUE);
        SetTimer(hwnd, TIMER_TELEMETRY, 300, nullptr);
        if (!AddTrayIcon(hwnd)) {
            g_trayRetryCount = 0;
            SetTimer(hwnd, TIMER_TRAY_RETRY, 1000, nullptr);
        }
        StartAsyncRemoteProbe();
        if (g_autoUpdate) {
            g_updateRetryCount = 0;
            g_nextPeriodicUpdateMs = GetTickCount64() + s2p::kAutoUpdatePeriodicIntervalMs;
            SetTimer(hwnd, TIMER_UPDATE_CHECK, s2p::kAutoUpdateInitialDelayMs, nullptr);
        }
        return 0;

    case WM_HOTKEY:
        if (wp == HOTKEY_ID_PANIC_RELEASE) {
            if (g_engine) g_engine->ForcePanicReleaseAll();
            ShowToast(Tr(L"KVM Notfall-Freigabe ausgelöst", L"Emergency KVM release triggered"));
            return 0;
        }
        break;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC hdc = BeginPaint(hwnd, &ps);
        RenderReceiverUi(hwnd, hdc);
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
        if (msg == WM_LBUTTONUP && g_ui.ActiveId() == 0) {
            if (g_audioVolIniDirty) {
                g_audioVolIniDirty = false;
                SaveUintPref(L"AudioVolumePct", g_audioVolumePct);
            }
            if (g_kvmSpeedIniDirty) {
                g_kvmSpeedIniDirty = false;
                SaveUintPref(L"KvmMouseSpeedPct", g_mouseSpeedPct);
                SaveUintPref(L"KvmScrollSpeedPct", g_scrollSpeedPct);
            }
            if (g_colorIniDirty && g_engine) {
                g_colorIniDirty = false;
                s2p::SaveMonitorColorConfigIni(GetReceiverIniPath(), g_selectedColorMon,
                                               g_engine->GetMonitorColorConfig(g_selectedColorMon));
            }
        }
        if (res.sliderId != 0 || res.clickedId != 0 || (res.dropdownId != 0 && res.dropdownIndex >= 0)) {
            HandleUiInteraction(hwnd, res);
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
            if (!g_engine->GetStatus().sessionActive) {
                ShowToast(Tr(L"Aktive Session erforderlich", L"Active session required"), true);
            } else {
                size_t n = g_engine->SendFiles(files);
                if (n > 0) ShowToast(std::to_wstring(n) + Tr(L" Datei(en) eingereiht", L" file(s) queued"));
            }
        }
        return 0;
    }

    case WM_APP_HUD_SYNC:
        if (g_engine) {
            g_activeProfile = g_engine->GetActiveProfile();
            g_smoothVSync = g_engine->IsSmoothVSync();
            g_audioEnabled = g_engine->IsAudioEnabled();
            g_audioMuted = g_engine->IsAudioMuted();
            g_audioVolumePct = g_engine->GetAudioVolumePct();
            g_hudVisible = g_engine->IsStreamHudEnabled();
            g_hudAutoHide = g_engine->IsHudAutoHide();
            g_kvmEnabled = g_engine->IsKvmEnabled();

            SaveUintPref(L"ActiveProfile", static_cast<uint32_t>(g_activeProfile));
            SaveBoolPref(L"SmoothVSync", g_smoothVSync);
            SaveBoolPref(L"AudioEnabled", g_audioEnabled);
            SaveBoolPref(L"AudioMuted", g_audioMuted);
            SaveUintPref(L"AudioVolumePct", g_audioVolumePct);
            SaveBoolPref(L"StreamHudEnabled", g_hudVisible);
            SaveBoolPref(L"HudAutoHide", g_hudAutoHide);
            SaveBoolPref(L"KvmEnabled", g_kvmEnabled);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_TIMER:
        s2p::Logger::Instance().TouchUiHeartbeat();
        if (wp == TIMER_TRAY_RETRY) {
            ++g_trayRetryCount;
            if (AddTrayIcon(hwnd) || g_trayRetryCount >= 60) KillTimer(hwnd, TIMER_TRAY_RETRY);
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
            if (st.sessionActive != g_lastSessionActiveUi) {
                g_lastSessionActiveUi = st.sessionActive;
                RefreshRemoteLaptopList();
            }
            if (st.fileStats.batchCompleted && st.fileStats.batchId != 0 &&
                st.fileStats.batchId != g_lastNotifiedBatchId) {
                g_lastNotifiedBatchId = st.fileStats.batchId;
                if (!IsWindowVisible(hwnd) && g_trayIconAdded && !st.fileStats.lastEvent.empty()) {
                    g_nid.uFlags = NIF_INFO;
                    g_nid.dwInfoFlags = NIIF_INFO;
                    wcscpy_s(g_nid.szInfoTitle, L"Screen2PC Dateitransfer");
                    wcsncpy_s(g_nid.szInfo, st.fileStats.lastEvent.c_str(), _TRUNCATE);
                    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
                    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
                }
            }

            std::wstring tip = st.sessionActive
                ? (L"Screen2PC: " + (st.senderName.empty() ? L"Laptop" : st.senderName))
                : L"Screen2PC Receiver (Gaming PC)";
            if (g_trayIconAdded && tip != g_lastTrayTip) {
                g_lastTrayTip = tip;
                wcsncpy_s(g_nid.szTip, tip.c_str(), _TRUNCATE);
                Shell_NotifyIconW(NIM_MODIFY, &g_nid);
            }

            const uint64_t nowMs = GetTickCount64();
            if (nowMs - g_lastSparkSampleMs >= 320) {
                g_lastSparkSampleMs = nowMs;
                float fps = 0.0f, mbps = 0.0f, dec = 0.0f, jit = 0.0f;
                if (!st.streams.empty()) {
                    for (const auto& s : st.streams) {
                        fps = std::max(fps, static_cast<float>(s.fps));
                        mbps += static_cast<float>(s.mbps);
                        dec += static_cast<float>(s.avgDecodeMs);
                    }
                    dec /= static_cast<float>(st.streams.size());
                    jit = static_cast<float>(st.streams[0].networkJitterMs);
                }
                PushSample(g_histFps, fps);
                PushSample(g_histMbps, mbps);
                PushSample(g_histDecMs, dec);
                PushSample(g_histJitterMs, jit);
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

    case WM_REMOTE_PROBE_DONE: {
        g_remoteProbeBusy = false;
        auto* found = reinterpret_cast<std::vector<s2p::RemoteLaptopProbeResult>*>(lp);
        if (found) {
            if (!g_closing.load()) {
                g_remoteProbeCache = *found;
                RefreshRemoteLaptopList();
            }
            delete found;
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_REMOTE_CONNECT_DONE: {
        auto* msg = reinterpret_cast<RemoteConnectDoneMsg*>(lp);
        g_remoteConnectBusy = false;
        if (msg && !g_closing.load()) {
            g_remoteStatusBanner = msg->result.message;
            g_remoteStatusUntilMs = GetTickCount64() + 10000;
            if (msg->fromTray && !msg->result.accepted && !IsWindowVisible(hwnd)) {
                g_nid.uFlags = NIF_INFO;
                g_nid.dwInfoFlags = NIIF_WARNING;
                wcscpy_s(g_nid.szInfoTitle, L"Screen2PC Remote Connect");
                wcsncpy_s(g_nid.szInfo, msg->result.message.c_str(), _TRUNCATE);
                Shell_NotifyIconW(NIM_MODIFY, &g_nid);
                g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
            }
            RefreshRemoteLaptopList();
        }
        delete msg;
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }

    case WM_DISCONNECT_DONE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_PIN_SHOW: {
        auto* holder = reinterpret_cast<std::shared_ptr<s2p::PinPopupSession>*>(lp);
        std::shared_ptr<s2p::PinPopupSession> session;
        if (holder) { session = *holder; delete holder; }
        if (session && !g_closing.load()) ShowOrUpdatePinPopupWindow(session);
        return 0;
    }

    case WM_PIN_DISMISS:
        DismissPinPopupWindow();
        return 0;

    case WM_VERSION_MISMATCH: {
        auto* notice = reinterpret_cast<VersionMismatchNotice*>(lp);
        if (notice) {
            uint64_t now = GetTickCount64();
            if (!g_closing.load() && !g_verPromptOpen && (g_lastVerPromptTick == 0 || (now - g_lastVerPromptTick) > 8000)) {
                g_verPromptOpen = true;
                g_lastVerPromptTick = now;
                ShowMainWindow(hwnd);
                std::wostringstream msg;
                msg << notice->message << L"\r\n\r\n"
                    << Tr(L"Möchtest du jetzt auf GitHub nach der aktuellen Version suchen?",
                          L"Check GitHub for the latest version now?");
                int ans = MessageBoxW(hwnd, msg.str().c_str(),
                                      Tr(L"Screen2PC Versionskonflikt", L"Screen2PC Version Mismatch"),
                                      MB_YESNO | MB_ICONWARNING);
                g_verPromptOpen = false;
                if (ans == IDYES) StartAsyncUpdateCheck(true);
            }
            delete notice;
        }
        return 0;
    }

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
        if (cmd >= IDM_REMOTE_CONNECT_BASE && cmd < IDM_REMOTE_CONNECT_BASE + kMaxTrayRemoteLaptops) {
            int idx = cmd - IDM_REMOTE_CONNECT_BASE;
            if (idx >= 0 && idx < static_cast<int>(g_remoteLaptops.size())) {
                StartAsyncRemoteConnect(g_remoteLaptops[idx], true);
            }
        } else if (cmd == IDM_SHOW) ShowMainWindow(hwnd);
        else if (cmd == IDM_SHOW_STREAMS && g_engine) g_engine->ShowHiddenStreamWindows();
        else if (cmd >= IDM_PROFILE_BASE + 1 && cmd <= IDM_PROFILE_BASE + 3) {
            auto profId = static_cast<s2p::DesktopProfileId>(cmd - IDM_PROFILE_BASE);
            if (g_engine) g_engine->ApplyDesktopProfile(profId);
            ShowToast(std::wstring(Tr(L"Profil aktiviert: ", L"Profile active: ")) +
                      s2p::DesktopProfileShortLabel(profId, s2p::lang::IsEnglish()));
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
        KillTimer(hwnd, TIMER_TELEMETRY);
        KillTimer(hwnd, TIMER_TRAY_RETRY);
        KillTimer(hwnd, TIMER_UPDATE_CHECK);
        UnregisterHotKey(hwnd, HOTKEY_ID_PANIC_RELEASE);
        DismissPinPopupWindow();
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_trayIconAdded = false;
        if (g_engine) g_engine->Stop();
        if (g_disconnThread.joinable()) g_disconnThread.join();
        if (g_updateThread.joinable()) g_updateThread.join();
        if (g_remoteProbeThread.joinable()) g_remoteProbeThread.join();
        if (g_remoteConnectThread.joinable()) g_remoteConnectThread.join();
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
        return s2p::SetAutostartEnabled(true) ? 0 : 1;
    }
    if (s2p::HasCliFlag(lpCmdLine, L"--uninstall-autostart")) {
        return s2p::SetAutostartEnabled(false) ? 0 : 1;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    const bool startInTray = s2p::HasTrayLaunchFlag(lpCmdLine);
    g_wmShowExisting = RegisterWindowMessageW(L"Screen2PC_Receiver_ShowWindow");
    g_wmTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    HANDLE hSingleMutex = CreateMutexW(nullptr, FALSE, L"Local\\Screen2PC_Receiver_SingleInstance");
    if (hSingleMutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!startInTray) {
            HWND existing = nullptr;
            for (int i = 0; i < 10; ++i) {
                existing = FindWindowW(L"Screen2PCReceiverWnd", nullptr);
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

    s2p::RefreshAutostartPathIfNeeded();
    INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);

    s2p::Logger::Instance().Init(L"Screen2PC_Receiver.log");
    s2p::Logger::Instance().InstallCrashHandler();
    s2p::Logger::Instance().TouchUiHeartbeat();
    s2p::Logger::Instance().StartUiWatchdog(2000);

    s2p::WinsockGuard wsa;
    if (!wsa.Ok()) {
        if (!startInTray) {
            MessageBoxW(nullptr, L"Winsock2 Initialisierung fehlgeschlagen.", L"Screen2PC Receiver", MB_ICONERROR);
        }
        if (hSingleMutex) CloseHandle(hSingleMutex);
        CoUninitialize();
        timeEndPeriod(1);
        return 1;
    }

    const std::wstring iniPath = GetReceiverIniPath();
    g_themeMode = std::clamp<int>(static_cast<int>(LoadUintPref(L"ThemeMode", 0)), 0, 2);
    g_langMode = std::clamp<int>(static_cast<int>(LoadUintPref(L"Language", 0)), 0, 2);
    s2p::lang::SetLangMode(g_langMode);
    g_activeProfile = static_cast<s2p::DesktopProfileId>(std::clamp<int>(static_cast<int>(LoadUintPref(L"ActiveProfile", 0)), 0, 3));

    g_startFullscreen = LoadBoolPref(L"StartFullscreen", 1);
    g_clipboardEnabled = LoadBoolPref(L"ClipboardSync", 1);
    g_kvmEnabled = LoadBoolPref(L"KvmEnabled", 1);
    g_hudVisible = LoadBoolPref(L"StreamHudEnabled", 1);
    g_hudAutoHide = LoadBoolPref(L"HudAutoHide", 0);
    g_smoothVSync = LoadBoolPref(L"SmoothVSync", 0);
    g_audioEnabled = LoadBoolPref(L"AudioEnabled", 1);
    g_audioMuted = LoadBoolPref(L"AudioMuted", 0);
    g_audioVolumePct = std::clamp<uint32_t>(LoadUintPref(L"AudioVolumePct", 100), 0u, 100u);
    g_audioOutputDeviceId = LoadStrPref(L"AudioOutputDevice", L"");
    g_edgeKvmMode = static_cast<s2p::EdgeKvmMode>(std::clamp<int>(static_cast<int>(LoadUintPref(L"EdgeKvmMode", 0)), 0, 4));
    g_mouseSpeedPct = std::clamp<uint32_t>(LoadUintPref(L"KvmMouseSpeedPct", 150), 50u, 300u);
    g_scrollSpeedPct = std::clamp<uint32_t>(LoadUintPref(L"KvmScrollSpeedPct", 200), 50u, 400u);
    g_encryptionEnabled = LoadBoolPref(L"EncryptionEnabled", 1);
    g_kvmKbMode = static_cast<s2p::KvmKeyboardMode>(std::clamp<int>(static_cast<int>(LoadUintPref(L"KvmKeyboardMode", 0)), 0, 1));
    g_autoUpdate = LoadBoolPref(L"AutoUpdateCheck", 1);
    g_skippedUpdateTag = LoadStrPref(L"SkippedUpdateTag", L"");
    g_autostart = s2p::IsAutostartEnabled();
    g_hotkeys = s2p::LoadReceiverHotkeys(iniPath);

    s2p::ReceiverEngine engine;
    g_engine = &engine;
    engine.SetConfigIniPath(iniPath);
    engine.SetClipboardEnabled(g_clipboardEnabled);
    engine.SetKvmEnabled(g_kvmEnabled);
    engine.SetStreamHudEnabled(g_hudVisible);
    engine.SetHudAutoHide(g_hudAutoHide);
    engine.SetSmoothVSync(g_smoothVSync);
    engine.SetAudioEnabled(g_audioEnabled);
    engine.SetAudioMuted(g_audioMuted);
    engine.SetAudioVolumePct(g_audioVolumePct);
    engine.SetAudioOutputDeviceId(g_audioOutputDeviceId);
    engine.SetEdgeKvmMode(g_edgeKvmMode);
    engine.SetKvmMouseSpeedPct(g_mouseSpeedPct);
    engine.SetKvmScrollSpeedPct(g_scrollSpeedPct);
    engine.SetEncryptionEnabled(g_encryptionEnabled);
    engine.SetKvmKeyboardMode(g_kvmKbMode);
    engine.SetReceiverHotkeys(g_hotkeys);
    engine.SetActiveProfile(g_activeProfile);

    for (uint32_t i = 0; i < s2p::kMaxMonitors; ++i) {
        engine.SetMonitorColorConfig(i, s2p::LoadMonitorColorConfigIni(iniPath, i));
    }

    engine.SetHudSyncCallback([]() {
        if (!g_closing.load() && g_hwnd && IsWindow(g_hwnd)) {
            PostMessageW(g_hwnd, WM_APP_HUD_SYNC, 0, 0);
        }
    });

    engine.SetPinCallbacks(
        [](std::shared_ptr<s2p::PinPopupSession> session) {
            if (g_closing.load() || !g_hwnd || !IsWindow(g_hwnd) || !session) return;
            auto* holder = new std::shared_ptr<s2p::PinPopupSession>(std::move(session));
            if (!PostMessageW(g_hwnd, WM_PIN_SHOW, 0, reinterpret_cast<LPARAM>(holder))) delete holder;
        },
        []() {
            if (!g_closing.load() && g_hwnd && IsWindow(g_hwnd)) {
                PostMessageW(g_hwnd, WM_PIN_DISMISS, 0, 0);
            }
        });

    engine.SetVersionMismatchCallback(
        [](uint16_t remoteProtoVer, const s2p::AppVersionTuple& remoteAppVer, const std::wstring& message) {
            if (g_closing.load() || !g_hwnd || !IsWindow(g_hwnd)) return;
            auto* notice = new VersionMismatchNotice{ remoteProtoVer, remoteAppVer, message };
            if (!PostMessageW(g_hwnd, WM_VERSION_MISMATCH, 0, reinterpret_cast<LPARAM>(notice))) delete notice;
        });

    if (!engine.Start(g_startFullscreen)) {
        if (!startInTray) {
            MessageBoxW(nullptr,
                        L"Konnte Receiver-Port 48211 nicht öffnen (evtl. blockiert ein anderer Prozess diesen Port).",
                        L"Screen2PC Receiver", MB_ICONERROR);
        }
        if (hSingleMutex) CloseHandle(hSingleMutex);
        CoUninitialize();
        timeEndPeriod(1);
        return 1;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hIcon = s2p::LoadAppLargeIcon(hInst);
    wc.hIconSm = s2p::LoadAppSmallIcon(hInst);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = L"Screen2PCReceiverWnd";
    RegisterClassExW(&wc);

    std::wstring title = L"Screen2PC v" + s2p::FormatAppVersion(s2p::CurrentAppVersion()) + L" · Gaming PC";
    DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
    UINT sysDpi = GetDpiForSystem();
    if (sysDpi < 72) sysDpi = 96;
    RECT wr{ 0, 0, DpiScale(static_cast<int>(kDefaultWinW), sysDpi), DpiScale(static_cast<int>(kDefaultWinH), sysDpi) };
    AdjustWindowRectExForDpi(&wr, style, FALSE, 0, sysDpi);

    // IMPORTANT: Never use WS_EX_COMPOSITED on Mica/Direct2D windows.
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
        if (g_pinPopupWnd && IsWindow(g_pinPopupWnd) && IsDialogMessageW(g_pinPopupWnd, &msg)) {
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    engine.Stop();
    if (hSingleMutex) CloseHandle(hSingleMutex);
    CoUninitialize();
    timeEndPeriod(1);
    return 0;
}
