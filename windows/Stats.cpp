#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "Stats.h"
#include "resource.h"
#include <algorithm>
#include <deque>
#include <mutex>

namespace Stats {
HWND window = nullptr;
namespace {
std::mutex lock;
Sample pending;
ULONGLONG pendingAt = 0;
Sample latest{};
ULONGLONG connectedAt = 0, sampledAt = 0;
const wchar_t *status = L"Disconnected";
struct Point { ULONGLONG time; int fps; };
std::deque<Point> history;
HFONT large = nullptr;

bool fresh() { return connectedAt && sampledAt && GetTickCount64() - sampledAt < 6500; }

std::wstring duration() {
    if (!connectedAt) return {};
    auto seconds = (GetTickCount64() - connectedAt) / 1000;
    wchar_t text[32];
    swprintf_s(text, L"%02llu:%02llu:%02llu", seconds / 3600, seconds / 60 % 60, seconds % 60);
    return text;
}

std::wstring metric(int value, double scale, const wchar_t *unit) {
    if (!fresh() || value < 0) return L"\u2014";
    wchar_t text[48];
    swprintf_s(text, scale == 1 ? L"%.0f%ls" : L"%.1f%ls", value / scale, unit);
    return text;
}

void drawHistory(const DRAWITEMSTRUCT &item) {
    HDC dc = item.hDC;
    RECT r = item.rcItem;
    int height = r.bottom - r.top, width = r.right - r.left;
    int saved = SaveDC(dc);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SetDCBrushColor(dc, RGB(13, 36, 66));
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(184, 213, 236));
    SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0)));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, RGB(38, 70, 102));
    int margin = MulDiv(height, 1, 8);
    int ceiling = 60;
    for (const auto &p : history) if (p.fps > ceiling) ceiling = ((p.fps + 9) / 10) * 10;
    for (int i = 0; i < 3; ++i) {
        int y = margin + (height - 2 * margin) * i / 2;
        if (i != 1 || !history.empty()) {
            MoveToEx(dc, 3 * margin, y, nullptr);
            LineTo(dc, width - margin, y);
        }
        RECT tick{0, y - margin, 3 * margin - 4, y + margin};
        auto label = std::to_wstring(ceiling * (2-i) / 2);
        DrawTextW(dc, label.c_str(), -1, &tick, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    auto now = GetTickCount64();
    ULONGLONG previous = 0;
    HPEN pen = CreatePen(PS_SOLID, std::max(2, height / 36), RGB(67, 232, 210));
    SelectObject(dc, pen);
    for (const auto &p : history) {
        if (now - p.time > 60000 || p.fps < 0) continue;
        int x = width - margin - MulDiv(int(now - p.time), width - 4 * margin, 60000);
        int y = height - margin - MulDiv(p.fps, height - 2 * margin, ceiling);
        if (!previous || p.time - previous > 5000) MoveToEx(dc, x - 2, y, nullptr);
        LineTo(dc, x, y);
        previous = p.time;
    }
    if (!previous) {
        const wchar_t *hint = !connectedAt ? L"Connect the TV to see live stats" :
                              fresh() ? L"Waiting for sender frames..." : L"Waiting for a sample...";
        DrawTextW(dc, hint, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    RestoreDC(dc, saved);
    DeleteObject(pen);
}

INT_PTR CALLBACK dialogProc(HWND dialog, UINT message, WPARAM wp, LPARAM lp) {
    if (message == WM_INITDIALOG) {
        window = dialog;
        LOGFONTW font{};
        auto base = reinterpret_cast<HFONT>(SendMessageW(dialog, WM_GETFONT, 0, 0));
        if (GetObjectW(base, sizeof(font), &font)) {
            font.lfHeight = MulDiv(font.lfHeight, 3, 2);
            font.lfWeight = FW_SEMIBOLD;
            large = CreateFontIndirectW(&font);
            if (large) for (int id : {IDC_FPS, IDC_ENCODE, IDC_RTT})
                SendDlgItemMessageW(dialog, id, WM_SETFONT, reinterpret_cast<WPARAM>(large), TRUE);
        }
        refresh();
        return TRUE;
    }
    if (message == WM_DRAWITEM && wp == IDC_HISTORY) {
        drawHistory(*reinterpret_cast<DRAWITEMSTRUCT *>(lp));
        return TRUE;
    }
    if (message == WM_DESTROY) {
        if (large) DeleteObject(large);
        large = nullptr;
        window = nullptr;
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL))) {
        DestroyWindow(dialog);
        return TRUE;
    }
    return FALSE;
}
}

bool show(HWND owner) {
    if (!window && !CreateDialogW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_STATS), owner, dialogProc))
        return false;
    ShowWindow(window, SW_SHOWNORMAL);
    SetForegroundWindow(window);
    return true;
}

void stateChanged(const wchar_t *label, bool streaming) {
    status = label;
    if (!streaming) {
        history.clear();
        connectedAt = sampledAt = 0;
        std::lock_guard<std::mutex> guard(lock);
        pendingAt = 0;
    } else if (!connectedAt) connectedAt = GetTickCount64();
    refresh();
}

void publish(const Sample &sample) {
    std::lock_guard<std::mutex> guard(lock);
    pending = sample;
    pendingAt = GetTickCount64();
}

void refresh() {
    if (connectedAt) {
        std::lock_guard<std::mutex> guard(lock);
        if (pendingAt > sampledAt) {
            latest = pending;
            sampledAt = pendingAt;
            history.push_back({sampledAt, latest.fps});
            if (history.size() > 62) history.pop_front();
        }
    }
    if (!window) return;
    auto set = [](int id, const std::wstring &text) { SetDlgItemTextW(window, id, text.c_str()); };
    set(IDC_STATUS, status);
    set(IDC_DURATION, duration());
    set(IDC_FPS, metric(latest.fps, 1, L" fps"));
    set(IDC_ENCODE, metric(latest.encodeUs, 1000, L" ms"));
    set(IDC_RTT, metric(latest.rttUs, 1000, L" ms"));
    set(IDC_VIDEO, connectedAt ? L"3840 x 2160 at 60 Hz   /   HEVC NVENC" : L"\u2014");
    set(IDC_AUDIO, !fresh() ? L"\u2014" : latest.audio ? L"Dedicated playback" : L"Video only");
    set(IDC_HOST, fresh() ? metric(latest.cpuTenths, 10, L"% CPU") + L"   /   " +
                          metric(latest.ramMiB, 1, L" MiB") : L"\u2014");
    set(IDC_UPLOAD, metric(latest.uploadKbps, 1000, L" Mb/s"));
    set(IDC_NOTE, !connectedAt ? L"Stats start when the receiver connects." :
                  fresh() ? L"Adapter upload includes other traffic." : L"Waiting for fresh measurements...");
    InvalidateRect(GetDlgItem(window, IDC_HISTORY), nullptr, FALSE);
}

std::wstring summary() {
    std::wstring tip = L"NP Virtual Monitor - Connected  " + duration();
    if (fresh()) {
        tip += L"\nSent " + metric(latest.fps, 1, L" fps") + L"   Encode " + metric(latest.encodeUs, 1000, L" ms");
        tip += L"\nControl RTT " + metric(latest.rttUs, 1000, L" ms") + L"   CPU " + metric(latest.cpuTenths, 10, L"%");
    }
    return tip + L"\nClick for menu";
}
}
