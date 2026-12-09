#include "RadarWindow.h"

#include <gdiplus.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#pragma comment(lib, "gdiplus.lib")

namespace esp {

static const wchar_t* kRadarClass = L"MLESPRadar";

LRESULT CALLBACK RadarWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    RadarWindow* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    self = (RadarWindow*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        if (self) self->Paint(hdc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool RadarWindow::Create(HINSTANCE hInst, const wchar_t* imgPath, int x, int y,
                         int size, bool* showFlag) {
    m_x = x; m_y = y; m_size = size; m_show = showFlag;

    if (!m_token) {
        Gdiplus::GdiplusStartupInput gsi;
        Gdiplus::GdiplusStartup((ULONG_PTR*)&m_token, &gsi, nullptr);
    }
    if (imgPath) {
        Gdiplus::Image* img = Gdiplus::Image::FromFile(imgPath);
        if (img && img->GetLastStatus() == Gdiplus::Ok) m_img = img;
        else { delete img; m_img = nullptr; }
        printf("[RADAR] image %ls -> %s\n", imgPath, m_img ? "loaded" : "FAILED");
    }

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof wc;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kRadarClass;
    RegisterClassExW(&wc);

    DWORD ex, style;
    if (m_stream) {
        ex = WS_EX_TOPMOST;
        style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
    } else {
        ex = WS_EX_TOPMOST | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
        style = WS_POPUP | WS_VISIBLE;
    }
    m_winW = m_size; m_winH = m_size;
    if (m_stream) {
        RECT r{0, 0, m_size, m_size};
        AdjustWindowRectEx(&r, style, FALSE, ex);
        m_winW = r.right - r.left;
        m_winH = r.bottom - r.top;
    }

    m_hwnd = CreateWindowExW(ex, kRadarClass, L"MLESP Radar", style,
                             m_x, m_y, m_winW, m_winH, nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;

    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(m_hwnd, HWND_TOPMOST, m_x, m_y, m_winW, m_winH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

void RadarWindow::Destroy() {
    for (auto& kv : m_icons) {
        if (kv.second && kv.second != (void*)1) delete (Gdiplus::Image*)kv.second;
    }
    m_icons.clear();
    if (m_img) { delete (Gdiplus::Image*)m_img; m_img = nullptr; }
    if (m_memDC) {
        if (m_memBmp) SelectObject(m_memDC, m_memOld);
        DeleteDC(m_memDC);
        m_memDC = nullptr;
    }
    if (m_memBmp) { DeleteObject(m_memBmp); m_memBmp = nullptr; }
    if (m_hwnd) { DestroyWindow(m_hwnd); m_hwnd = nullptr; }
    if (m_token) { Gdiplus::GdiplusShutdown((ULONG_PTR)m_token); m_token = 0; }
}

void RadarWindow::SetPosition(int x, int y) {
    m_x = x; m_y = y;
    if (m_hwnd)
        SetWindowPos(m_hwnd, HWND_TOPMOST, m_x, m_y,
                     m_winW, m_winH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void RadarWindow::Update(const std::vector<Entity>& ents, bool paused) {
    m_ents = ents;
    m_paused = paused;
    m_selfCamp = 0;
    for (const auto& e : m_ents) if (e.flags & 1) { m_selfCamp = (int)e.camp; break; }
    if (!m_hwnd) return;
    if (m_show && !*m_show) {
        ShowWindow(m_hwnd, SW_HIDE);
        return;
    }
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(m_hwnd, HWND_TOPMOST, m_x, m_y, m_winW, m_winH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(m_hwnd, nullptr, FALSE);
}

void* RadarWindow::IconFor(uint32_t id) {
    auto it = m_icons.find(id);
    if (it != m_icons.end()) return it->second;

    std::wstring base(m_iconDir.begin(), m_iconDir.end());
    base += L"\\" + std::to_wstring(id);
    const wchar_t* exts[] = { L".png", L".jpg", L".jpeg", L".bmp" };

    Gdiplus::Image* img = nullptr;
    for (const wchar_t* e : exts) {
        std::wstring p = base + e;
        Gdiplus::Image* t = Gdiplus::Image::FromFile(p.c_str());
        if (t && t->GetLastStatus() == Gdiplus::Ok) { img = t; break; }
        delete t;
    }
    void* r = img ? (void*)img : (void*)1;   // 1 = tried, not found
    m_icons[id] = r;
    return r;
}

void RadarWindow::Paint(HDC hdc) {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int CW = rc.right - rc.left, CH = rc.bottom - rc.top;
    if (CW <= 0 || CH <= 0) return;

    if (!m_memDC) {
        HDC screen = GetDC(m_hwnd);
        m_memDC = CreateCompatibleDC(screen);
        ReleaseDC(m_hwnd, screen);
    }
    if (!m_memBmp || CW != m_cw || CH != m_ch) {
        if (m_memBmp) {
            SelectObject(m_memDC, m_memOld);
            DeleteObject(m_memBmp);
            m_memBmp = nullptr;
        }
        HDC screen = GetDC(m_hwnd);
        m_memBmp = CreateCompatibleBitmap(screen, CW, CH);
        ReleaseDC(m_hwnd, screen);
        m_memOld = (HBITMAP)SelectObject(m_memDC, m_memBmp);
        m_cw = CW; m_ch = CH;
    }

    HDC dc = m_memDC;
    const int S = m_size;

    {
        RECT full{0, 0, CW, CH};
        HBRUSH b = CreateSolidBrush(RGB(12, 14, 20));
        FillRect(dc, &full, b);
        DeleteObject(b);
    }
    bool flip = (m_teamRot && m_selfCamp == 2);   // red team: rotate so your base is at the bottom
    if (m_img) {
        Gdiplus::Graphics g(dc);
        g.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        if (flip) {
            g.TranslateTransform(S / 2.0f, S / 2.0f);
            g.RotateTransform(180.0f);
            g.TranslateTransform(-S / 2.0f, -S / 2.0f);
        }
        g.DrawImage((Gdiplus::Image*)m_img, 0, 0, S, S);
    }

    auto ToPanel = [&](float wx, float wz) -> POINT {
        float cxw = (m_minX + m_maxX) * 0.5f, czw = (m_minZ + m_maxZ) * 0.5f;
        float hx = (m_maxX - m_minX) * 0.5f, hz = (m_maxZ - m_minZ) * 0.5f;
        float ax = wx - cxw, az = wz - czw;
        if (m_swap) { float t = ax; ax = az; az = t; }
        float rotDeg = m_rotDeg + (flip ? 180.0f : 0.0f);
        if (rotDeg != 0.0f) {
            float r = rotDeg * 3.14159265f / 180.0f;
            float c = cosf(r), s = sinf(r);
            float rx = ax * c - az * s, rz = ax * s + az * c;
            ax = rx; az = rz;
        }
        float fx = 0.5f + (hx > 0 ? ax / (2 * hx) : 0);
        float fz = 0.5f + (hz > 0 ? az / (2 * hz) : 0);
        if (m_mx) fx = 1.0f - fx;
        if (m_mz) fz = 1.0f - fz;
        POINT p;
        p.x = (LONG)(fx * S);
        p.y = S - (LONG)(fz * S);
        return p;
    };

    // dead heroes are hidden until they respawn (hp known and zero)
    auto isDead = [](const Entity& e) { return e.hpMax > 0 && e.hp == 0; };

    for (const auto& e : m_ents) {
        if (e.x == 0.0f && e.z == 0.0f) continue;
        if (isDead(e)) continue;
        POINT p = ToPanel(e.x, e.z);
        bool local = (e.flags & 1) != 0;
        COLORREF c = e.camp == 1 ? RGB(90, 190, 255)
                   : e.camp == 2 ? RGB(255, 70, 70)
                                 : RGB(255, 210, 60);
        HBRUSH b = CreateSolidBrush(c);
        HPEN pen = CreatePen(PS_SOLID, local ? 3 : 1,
                             local ? RGB(255, 255, 255) : RGB(0, 0, 0));
        HGDIOBJ ob = SelectObject(dc, b);
        HGDIOBJ op = SelectObject(dc, pen);
        int r = local ? 7 : 5;
        Ellipse(dc, p.x - r, p.y - r, p.x + r, p.y + r);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(b);
        DeleteObject(pen);
    }

    // Jungle creeps / bosses: small coloured pips. They have no hero icon,
    // so they would otherwise be invisible on the radar.
    if (m_showCreeps) {
        for (const auto& e : m_ents) {
            if (e.tag != 1) continue;
            if (e.x == 0.0f && e.z == 0.0f) continue;
            if (isDead(e)) continue;
            POINT p = ToPanel(e.x, e.z);
            bool boss = (e.hpMax > 20000);
            int rr = boss ? 5 : 3;
            HBRUSH br = CreateSolidBrush(boss ? RGB(255, 140, 40) : RGB(120, 220, 120));
            HPEN pen = CreatePen(PS_SOLID, 1, RGB(0, 0, 0));
            HGDIOBJ ob = SelectObject(dc, br);
            HGDIOBJ op = SelectObject(dc, pen);
            Ellipse(dc, p.x - rr, p.y - rr, p.x + rr, p.y + rr);
            SelectObject(dc, ob);
            SelectObject(dc, op);
            DeleteObject(br);
            DeleteObject(pen);
        }
    }

    // hero icons on top of the dots (small round avatars)
    {
        Gdiplus::Graphics gi(dc);
        gi.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        gi.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        gi.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
        for (const auto& e : m_ents) {
            if (e.x == 0.0f && e.z == 0.0f) continue;
            if (isDead(e)) continue;
            if (e.heroId == 0) continue;
            void* ic = IconFor(e.heroId);
            if (!ic || ic == (void*)1) continue;
            POINT p = ToPanel(e.x, e.z);
            bool local = (e.flags & 1) != 0;
            int isz = local ? 16 : 14;
            Gdiplus::Rect r(p.x - isz / 2, p.y - isz / 2, isz, isz);
            Gdiplus::GraphicsPath clip;
            clip.AddEllipse(r);
            Gdiplus::GraphicsState st = gi.Save();
            gi.SetClip(&clip);
            gi.DrawImage((Gdiplus::Image*)ic, r);
            gi.Restore(st);
            Gdiplus::Pen ring(local ? Gdiplus::Color(255, 255, 255)
                                    : Gdiplus::Color(255, 15, 15, 15), 1.5f);
            gi.DrawEllipse(&ring, r);
        }
    }

    if (m_paused) {
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 220, 120));
        const char* m = "discovering...";
        TextOutA(dc, 6, 6, m, (int)strlen(m));
    }

    BitBlt(hdc, 0, 0, CW, CH, dc, 0, 0, SRCCOPY);
}

}  // namespace esp
