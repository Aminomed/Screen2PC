#include "KvmInput.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <mutex>
#include <vector>

namespace s2p {

namespace {

std::mutex g_cursorStateMutex;
bool g_hasVirtualPos = false;
int32_t g_virtualPosX = 0;
int32_t g_virtualPosY = 0;
std::chrono::steady_clock::time_point g_lastInjectTick{};
std::chrono::steady_clock::time_point g_lastMonitorEnumTick{};
std::vector<RECT> g_cachedMonitorRects;
int32_t g_cachedVLeft = 0;
int32_t g_cachedVTop = 0;
int32_t g_cachedVWidth = 0;
int32_t g_cachedVHeight = 0;

BOOL CALLBACK CollectMonitorRectsProc(HMONITOR, HDC, LPRECT lprc, LPARAM dwData) {
    if (lprc && dwData) {
        auto* vec = reinterpret_cast<std::vector<RECT>*>(dwData);
        vec->push_back(*lprc);
    }
    return TRUE;
}

const std::vector<RECT>& GetCachedMonitorRectsLocked(std::chrono::steady_clock::time_point now, bool forceRefresh) {
    if (forceRefresh ||
        g_cachedMonitorRects.empty() ||
        g_cachedVWidth <= 0 || g_cachedVHeight <= 0 ||
        (now - g_lastMonitorEnumTick) > std::chrono::milliseconds(500)) {
        g_cachedMonitorRects.clear();
        EnumDisplayMonitors(nullptr, nullptr, CollectMonitorRectsProc,
                            reinterpret_cast<LPARAM>(&g_cachedMonitorRects));
        g_cachedVLeft = GetSystemMetrics(SM_XVIRTUALSCREEN);
        g_cachedVTop = GetSystemMetrics(SM_YVIRTUALSCREEN);
        g_cachedVWidth = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        g_cachedVHeight = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        if (g_cachedVWidth <= 0 || g_cachedVHeight <= 0) {
            g_cachedVLeft = 0;
            g_cachedVTop = 0;
            g_cachedVWidth = std::max<int32_t>(1, GetSystemMetrics(SM_CXSCREEN));
            g_cachedVHeight = std::max<int32_t>(1, GetSystemMetrics(SM_CYSCREEN));
        }
        g_lastMonitorEnumTick = now;
    }
    return g_cachedMonitorRects;
}

int64_t DistSqToRect(int32_t x, int32_t y, const RECT& r) {
    int32_t cx = std::clamp<int32_t>(x, r.left, std::max<int32_t>(r.left, r.right - 1));
    int32_t cy = std::clamp<int32_t>(y, r.top, std::max<int32_t>(r.top, r.bottom - 1));
    int64_t dx = static_cast<int64_t>(x) - cx;
    int64_t dy = static_cast<int64_t>(y) - cy;
    return dx * dx + dy * dy;
}

} // namespace

bool KvmInput::MapWindowClientToDisplayNorm(int32_t clientX,
                                            int32_t clientY,
                                            uint32_t winW,
                                            uint32_t winH,
                                            uint32_t srcW,
                                            uint32_t srcH,
                                            float& outNormX,
                                            float& outNormY) {
    if (winW == 0 || winH == 0 || srcW == 0 || srcH == 0) {
        outNormX = 0.0f;
        outNormY = 0.0f;
        return false;
    }

    float fWinW = static_cast<float>(winW);
    float fWinH = static_cast<float>(winH);
    float winAspect = fWinW / fWinH;
    float srcAspect = static_cast<float>(srcW) / static_cast<float>(srcH);

    float drawW = fWinW;
    float drawH = fWinH;
    float offX = 0.0f;
    float offY = 0.0f;

    if (winAspect > srcAspect) {
        drawW = fWinH * srcAspect;
        offX = (fWinW - drawW) * 0.5f;
    } else if (srcAspect > winAspect) {
        drawH = fWinW / srcAspect;
        offY = (fWinH - drawH) * 0.5f;
    }

    float rawX = (static_cast<float>(clientX) - offX) / std::max(drawW, 1.0f);
    float rawY = (static_cast<float>(clientY) - offY) / std::max(drawH, 1.0f);

    bool inside = (rawX >= 0.0f && rawX <= 1.0f && rawY >= 0.0f && rawY <= 1.0f);
    outNormX = std::clamp(rawX, 0.0f, 1.0f);
    outNormY = std::clamp(rawY, 0.0f, 1.0f);
    return inside;
}

void KvmInput::ComputeVirtualDesktopAbs(const RECT& targetRect,
                                        float normX,
                                        float normY,
                                        int32_t vLeft,
                                        int32_t vTop,
                                        int32_t vWidth,
                                        int32_t vHeight,
                                        int32_t& outDx,
                                        int32_t& outDy) {
    float nx = std::isfinite(normX) ? std::clamp(normX, 0.0f, 1.0f) : 0.0f;
    float ny = std::isfinite(normY) ? std::clamp(normY, 0.0f, 1.0f) : 0.0f;

    int32_t monW = std::max<int32_t>(1, targetRect.right - targetRect.left);
    int32_t monH = std::max<int32_t>(1, targetRect.bottom - targetRect.top);

    double px = static_cast<double>(targetRect.left) + static_cast<double>(nx) * static_cast<double>(std::max<int32_t>(1, monW - 1));
    double py = static_cast<double>(targetRect.top) + static_cast<double>(ny) * static_cast<double>(std::max<int32_t>(1, monH - 1));

    double denomX = static_cast<double>(std::max<int32_t>(1, vWidth - 1));
    double denomY = static_cast<double>(std::max<int32_t>(1, vHeight - 1));

    double dx = ((px - static_cast<double>(vLeft)) * 65535.0) / denomX;
    double dy = ((py - static_cast<double>(vTop)) * 65535.0) / denomY;

    outDx = static_cast<int32_t>(std::clamp(std::llround(dx), 0LL, 65535LL));
    outDy = static_cast<int32_t>(std::clamp(std::llround(dy), 0LL, 65535LL));
}

void KvmInput::StepVirtualDesktopPoint(int32_t curX,
                                       int32_t curY,
                                       int32_t deltaX,
                                       int32_t deltaY,
                                       const RECT* monitorRects,
                                       size_t monitorCount,
                                       int32_t vLeft,
                                       int32_t vTop,
                                       int32_t vWidth,
                                       int32_t vHeight,
                                       int32_t& outNewX,
                                       int32_t& outNewY,
                                       int32_t& outDx,
                                       int32_t& outDy) {
    int64_t maxX = static_cast<int64_t>(vLeft) + std::max<int32_t>(1, vWidth) - 1;
    int64_t maxY = static_cast<int64_t>(vTop) + std::max<int32_t>(1, vHeight) - 1;
    int32_t rawX = static_cast<int32_t>(std::clamp<int64_t>(static_cast<int64_t>(curX) + deltaX, vLeft, maxX));
    int32_t rawY = static_cast<int32_t>(std::clamp<int64_t>(static_cast<int64_t>(curY) + deltaY, vTop, maxY));

    if (monitorRects && monitorCount > 0) {
        auto isInside = [](int32_t x, int32_t y, const RECT& r) -> bool {
            return r.right > r.left && r.bottom > r.top &&
                   x >= r.left && x < r.right && y >= r.top && y < r.bottom;
        };

        bool insideAny = false;
        const RECT* curMon = nullptr;
        for (size_t i = 0; i < monitorCount; ++i) {
            const RECT& r = monitorRects[i];
            if (isInside(rawX, rawY, r)) {
                insideAny = true;
                break;
            }
            if (!curMon && isInside(curX, curY, r)) {
                curMon = &r;
            }
        }

        if (!insideAny) {
            // When crossing out of curMon across an uneven-height seam (e.g. 1504p <-> 1440p <-> 1080p),
            // snap smoothly onto the adjacent monitor along the crossed axis rather than stalling on a
            // corner dead zone or slipping off an outer edge onto a neighbor.
            const RECT* chosen = nullptr;

            if (curMon) {
                const bool crossedLeft = (rawX < curMon->left);
                const bool crossedRight = (rawX >= curMon->right);
                const bool crossedTop = (rawY < curMon->top);
                const bool crossedBottom = (rawY >= curMon->bottom);

                int64_t bestCandDist = std::numeric_limits<int64_t>::max();
                for (size_t i = 0; i < monitorCount; ++i) {
                    const RECT& r = monitorRects[i];
                    if (&r == curMon || r.right <= r.left || r.bottom <= r.top) continue;

                    const bool yOverlap = std::min(curMon->bottom, r.bottom) > std::max(curMon->top, r.top);
                    const bool xOverlap = std::min(curMon->right, r.right) > std::max(curMon->left, r.left);
                    const bool xMatch = (rawX >= r.left && rawX < r.right);
                    const bool yMatch = (rawY >= r.top && rawY < r.bottom);

                    const bool horizTransition = yOverlap && xMatch &&
                        ((crossedRight && r.right > curMon->right) ||
                         (crossedLeft && r.left < curMon->left));
                    const bool vertTransition = xOverlap && yMatch &&
                        ((crossedBottom && r.bottom > curMon->bottom) ||
                         (crossedTop && r.top < curMon->top));

                    if (horizTransition || vertTransition) {
                        int64_t d2 = DistSqToRect(rawX, rawY, r);
                        if (d2 < bestCandDist) {
                            bestCandDist = d2;
                            chosen = &r;
                        }
                    }
                }

                if (!chosen) {
                    chosen = curMon;
                }
            } else {
                size_t bestIdx = 0;
                int64_t bestScore = std::numeric_limits<int64_t>::max();
                for (size_t i = 0; i < monitorCount; ++i) {
                    const RECT& r = monitorRects[i];
                    if (r.right <= r.left || r.bottom <= r.top) continue;
                    int64_t d2 = DistSqToRect(rawX, rawY, r);
                    if (d2 < bestScore) {
                        bestScore = d2;
                        bestIdx = i;
                    }
                }
                chosen = &monitorRects[bestIdx];
            }

            if (chosen && chosen->right > chosen->left && chosen->bottom > chosen->top) {
                rawX = std::clamp<int32_t>(rawX, chosen->left, chosen->right - 1);
                rawY = std::clamp<int32_t>(rawY, chosen->top, chosen->bottom - 1);
            }
        }
    }

    outNewX = rawX;
    outNewY = rawY;

    double denomX = static_cast<double>(std::max<int32_t>(1, vWidth - 1));
    double denomY = static_cast<double>(std::max<int32_t>(1, vHeight - 1));
    double dx = ((static_cast<double>(outNewX) - static_cast<double>(vLeft)) * 65535.0) / denomX;
    double dy = ((static_cast<double>(outNewY) - static_cast<double>(vTop)) * 65535.0) / denomY;

    outDx = static_cast<int32_t>(std::clamp(std::llround(dx), 0LL, 65535LL));
    outDy = static_cast<int32_t>(std::clamp(std::llround(dy), 0LL, 65535LL));
}

uint32_t KvmInput::ClampSpeedPct(uint32_t pct) {
    return std::clamp(pct, kMinSpeedPct, kMaxSpeedPct);
}

void KvmInput::ScaleRelativeDelta(int32_t rawDx,
                                  int32_t rawDy,
                                  uint32_t speedPct,
                                  double& accumX,
                                  double& accumY,
                                  int32_t& outDx,
                                  int32_t& outDy) {
    if (!std::isfinite(accumX)) accumX = 0.0;
    if (!std::isfinite(accumY)) accumY = 0.0;

    const double scale = static_cast<double>(ClampSpeedPct(speedPct)) / 100.0;
    accumX += static_cast<double>(rawDx) * scale;
    accumY += static_cast<double>(rawDy) * scale;

    double tx = std::trunc(accumX);
    double ty = std::trunc(accumY);
    tx = std::clamp(tx, -100000.0, 100000.0);
    ty = std::clamp(ty, -100000.0, 100000.0);

    outDx = static_cast<int32_t>(tx);
    outDy = static_cast<int32_t>(ty);
    accumX -= static_cast<double>(outDx);
    accumY -= static_cast<double>(outDy);
}

int32_t KvmInput::ScaleScrollDelta(int32_t rawDelta,
                                   uint32_t speedPct,
                                   double& accum) {
    if (!std::isfinite(accum)) accum = 0.0;
    if (rawDelta == 0) return 0;

    const double scale = static_cast<double>(ClampSpeedPct(speedPct)) / 100.0;
    accum += static_cast<double>(rawDelta) * scale;

    double td = std::trunc(accum);
    td = std::clamp(td, -32768.0, 32768.0);
    int32_t outDelta = static_cast<int32_t>(td);
    accum -= static_cast<double>(outDelta);
    return outDelta;
}

bool KvmInput::InjectMouse(const KvmMouseEvent& ev, const RECT& targetDesktopRect) {
    if (!std::isfinite(ev.normX) || !std::isfinite(ev.normY)) {
        return false;
    }

    int32_t dx = 0, dy = 0;
    {
        std::lock_guard<std::mutex> lock(g_cursorStateMutex);
        auto now = std::chrono::steady_clock::now();
        bool outOfCachedBounds = (targetDesktopRect.right > targetDesktopRect.left &&
                                  targetDesktopRect.bottom > targetDesktopRect.top &&
                                  g_cachedVWidth > 0 && g_cachedVHeight > 0) &&
                                 (targetDesktopRect.left < g_cachedVLeft ||
                                  targetDesktopRect.top < g_cachedVTop ||
                                  targetDesktopRect.right > g_cachedVLeft + g_cachedVWidth ||
                                  targetDesktopRect.bottom > g_cachedVTop + g_cachedVHeight);
        const auto& mons = GetCachedMonitorRectsLocked(now, outOfCachedBounds);
        const int32_t vLeft = g_cachedVLeft;
        const int32_t vTop = g_cachedVTop;
        const int32_t vWidth = g_cachedVWidth;
        const int32_t vHeight = g_cachedVHeight;

        if (ev.isRelative != 0) {
            if (!g_hasVirtualPos ||
                (now - g_lastInjectTick) > std::chrono::milliseconds(250)) {
                POINT osPt{};
                if (GetCursorPos(&osPt) != FALSE) {
                    g_virtualPosX = osPt.x;
                    g_virtualPosY = osPt.y;
                    g_hasVirtualPos = true;
                } else if (!g_hasVirtualPos) {
                    g_virtualPosX = targetDesktopRect.left + std::max<int32_t>(1, (targetDesktopRect.right - targetDesktopRect.left) / 2);
                    g_virtualPosY = targetDesktopRect.top + std::max<int32_t>(1, (targetDesktopRect.bottom - targetDesktopRect.top) / 2);
                    g_hasVirtualPos = true;
                }
            }

            double rdx = std::clamp(static_cast<double>(ev.normX), -100000.0, 100000.0);
            double rdy = std::clamp(static_cast<double>(ev.normY), -100000.0, 100000.0);
            int32_t dpx = static_cast<int32_t>(std::llround(rdx));
            int32_t dpy = static_cast<int32_t>(std::llround(rdy));
            StepVirtualDesktopPoint(g_virtualPosX, g_virtualPosY, dpx, dpy,
                                    mons.data(), mons.size(),
                                    vLeft, vTop, vWidth, vHeight,
                                    g_virtualPosX, g_virtualPosY, dx, dy);
            g_lastInjectTick = now;
        } else {
            ComputeVirtualDesktopAbs(targetDesktopRect, ev.normX, ev.normY, vLeft, vTop, vWidth, vHeight, dx, dy);
            float nx = std::clamp(ev.normX, 0.0f, 1.0f);
            float ny = std::clamp(ev.normY, 0.0f, 1.0f);
            int32_t monW = std::max<int32_t>(1, targetDesktopRect.right - targetDesktopRect.left);
            int32_t monH = std::max<int32_t>(1, targetDesktopRect.bottom - targetDesktopRect.top);
            g_virtualPosX = targetDesktopRect.left + static_cast<int32_t>(std::llround(nx * static_cast<float>(std::max<int32_t>(1, monW - 1))));
            g_virtualPosY = targetDesktopRect.top + static_cast<int32_t>(std::llround(ny * static_cast<float>(std::max<int32_t>(1, monH - 1))));
            g_hasVirtualPos = true;
            g_lastInjectTick = now;
        }
    }

    INPUT in{};
    in.type = INPUT_MOUSE;
    in.mi.dx = dx;
    in.mi.dy = dy;
    in.mi.dwFlags = MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK | MOUSEEVENTF_MOVE;

    switch (static_cast<KvmMouseAction>(ev.action)) {
    case kMouseMove:      break;
    case kMouseLeftDown:  in.mi.dwFlags |= MOUSEEVENTF_LEFTDOWN; break;
    case kMouseLeftUp:    in.mi.dwFlags |= MOUSEEVENTF_LEFTUP; break;
    case kMouseRightDown: in.mi.dwFlags |= MOUSEEVENTF_RIGHTDOWN; break;
    case kMouseRightUp:   in.mi.dwFlags |= MOUSEEVENTF_RIGHTUP; break;
    case kMouseMidDown:   in.mi.dwFlags |= MOUSEEVENTF_MIDDLEDOWN; break;
    case kMouseMidUp:     in.mi.dwFlags |= MOUSEEVENTF_MIDDLEUP; break;
    case kMouseWheel:
        in.mi.dwFlags |= MOUSEEVENTF_WHEEL;
        in.mi.mouseData = static_cast<DWORD>(ev.wheelDelta);
        break;
    case kMouseHWheel:
        in.mi.dwFlags |= MOUSEEVENTF_HWHEEL;
        in.mi.mouseData = static_cast<DWORD>(ev.wheelDelta);
        break;
    case kMouseX1Down:
        in.mi.dwFlags |= MOUSEEVENTF_XDOWN;
        in.mi.mouseData = XBUTTON1;
        break;
    case kMouseX1Up:
        in.mi.dwFlags |= MOUSEEVENTF_XUP;
        in.mi.mouseData = XBUTTON1;
        break;
    case kMouseX2Down:
        in.mi.dwFlags |= MOUSEEVENTF_XDOWN;
        in.mi.mouseData = XBUTTON2;
        break;
    case kMouseX2Up:
        in.mi.dwFlags |= MOUSEEVENTF_XUP;
        in.mi.mouseData = XBUTTON2;
        break;
    default:
        return false;
    }

    return SendInput(1, &in, sizeof(INPUT)) == 1;
}

INPUT KvmInput::BuildKeyInput(const KvmKeyEvent& ev) {
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    if ((ev.flags & kKeyFlagUnicodeChar) != 0 && ev.scanCode != 0) {
        in.ki.wVk = 0;
        in.ki.wScan = ev.scanCode;
        in.ki.dwFlags = KEYEVENTF_UNICODE | (ev.isDown ? 0u : KEYEVENTF_KEYUP);
    } else if ((ev.flags & kKeyFlagUseScancode) != 0 && ev.scanCode != 0) {
        in.ki.wVk = 0;
        in.ki.wScan = ev.scanCode;
        in.ki.dwFlags = KEYEVENTF_SCANCODE |
                        (ev.isExtended ? KEYEVENTF_EXTENDEDKEY : 0u) |
                        (ev.isDown ? 0u : KEYEVENTF_KEYUP);
    } else {
        in.ki.wVk = ev.vk;
        in.ki.wScan = ev.scanCode;
        in.ki.dwFlags = (ev.isExtended ? KEYEVENTF_EXTENDEDKEY : 0u) |
                        (ev.isDown ? 0u : KEYEVENTF_KEYUP);
    }
    return in;
}

bool KvmInput::InjectKey(const KvmKeyEvent& ev) {
    if (ev.vk == 0 && ev.scanCode == 0) return false;
    INPUT in = BuildKeyInput(ev);
    return SendInput(1, &in, sizeof(INPUT)) == 1;
}

} // namespace s2p
