#include <winsock2.h>
#include <windows.h>
#include <windowsx.h>

#include "Menu.h"
#include "Overlay.h"

#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")

using namespace Gdiplus;

namespace esp {

static const wchar_t* kMenuClass = L"MLESPMenu";

static const int kWinW = 286;
static const int kWinH = 402;

// rows
static const wchar_t* kLabels[5] = { L"Boxes", L"Lines", L"HP bars", L"Radar", L"Creeps" };

// palette (MLBB-ish navy + gold)
static const Color C_BgTop    (255, 20, 42, 68);
static const Color C_BgBottom (255,  7, 15, 26);
static const Color C_Border   (255, 198, 160, 74);
static const Color C_Gold     (255, 240, 205, 120);
static const Color C_Text     (255, 222, 231, 240);
static const Color C_SubText  (255, 140, 160, 185);
static const Color C_RowBg    (150,  26, 50, 80);
static const Color C_RowHover (210,  38, 72, 110);
static const Color C_On       (255, 214, 175,  80);
static const Color C_OnKnob   (255, 255, 250, 235);
static const Color C_Off      (255,  62, 78,  96);
static const Color C_OffKnob  (255, 190, 205, 220);
static const Color C_Quit     (255, 150, 44,  44);
static const Color C_QuitHover(255, 188, 60,  60);

static void RoundRectPath(GraphicsPath& p, const Rect& r, int rad) {
    int d = rad * 2;
    p.AddArc(r.X, r.Y, d, d, 180, 90);
    p.AddArc(r.X + r.Width - d, r.Y, d, d, 270, 90);
    p.AddArc(r.X + r.Width - d, r.Y + r.Height - d, d, d, 0, 90);
    p.AddArc(r.X, r.Y + r.Height - d, d, d, 90, 90);
    p.CloseFigure();
}

LRESULT CALLBACK Menu::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    Menu* self = nullptr;
    if (msg == WM_NCCREATE) {
        auto cs = (CREATESTRUCTW*)lp;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)cs->lpCreateParams);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    self = (Menu*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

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

    case WM_MOUSEMOVE: {
        if (!self) break;
        int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        if (self->m_drag) {
            POINT p{mx, my};
            ClientToScreen(hwnd, &p);
            SetWindowPos(hwnd, HWND_TOPMOST, p.x - self->m_dragOff.x,
                         p.y - self->m_dragOff.y, 0, 0,
                         SWP_NOSIZE | SWP_NOACTIVATE);
            break;
        }
        if (!self->m_tracking) {
            TRACKMOUSEEVENT tme{sizeof tme, TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&tme);
            self->m_tracking = true;
        }
        int h = self->HitTest(mx, my);
        if (h != self->m_hover) {
            self->m_hover = h;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (self) {
            self->m_tracking = false;
            self->m_hover = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_LBUTTONDOWN: {
        if (!self) break;
        int mx = GET_X_LPARAM(lp), my = GET_Y_LPARAM(lp);
        POINT p{mx, my};
        int h = self->HitTest(mx, my);
        if (h >= 0) {
            self->FlipRow(h);
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (h == -2 || h == -3) {
            PostQuitMessage(0);
        } else if (PtInRect(&self->m_rcHeader, p)) {
            ClientToScreen(hwnd, &p);
            RECT wr;
            GetWindowRect(hwnd, &wr);
            self->m_drag = true;
            self->m_dragOff.x = p.x - wr.left;
            self->m_dragOff.y = p.y - wr.top;
            SetCapture(hwnd);
        }
        return 0;
    }
    case WM_LBUTTONUP:
        if (self && self->m_drag) {
            self->m_drag = false;
            ReleaseCapture();
        }
        return 0;

    case WM_CLOSE:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool Menu::RowValue(int i) const {
    if (!m_ov) return false;
    switch (i) {
    case 0: return m_ov->showBoxes;
    case 1: return m_ov->showLines;
    case 2: return m_ov->showHp;
    case 3: return m_ov->showRadar;
    }
    return false;
}

void Menu::FlipRow(int i) {
    if (!m_ov) return;
    switch (i) {
    case 0: m_ov->showBoxes = !m_ov->showBoxes; break;
    case 1: m_ov->showLines = !m_ov->showLines; break;
    case 2: m_ov->showHp    = !m_ov->showHp;    break;
    case 3: m_ov->showRadar = !m_ov->showRadar; break;
    }
}

void Menu::LayoutRects() {
    const int mx = 16;
    m_rcHeader = {0, 0, kWinW, 66};
    m_rcClose  = {kWinW - 40, 14, kWinW - 14, 40};

    int y = 78;
    const int rh = 42, gap = 8;
    for (int i = 0; i < 5; ++i) {
        m_rcRows[i] = {mx, y, kWinW - mx, y + rh};
        y += rh + gap;
    }
    m_rcQuit = {mx, y + 6, kWinW - mx, y + 6 + 42};
}

int Menu::HitTest(int x, int y) const {
    POINT p{x, y};
    if (PtInRect(&m_rcClose, p)) return -3;
    if (PtInRect(&m_rcQuit, p))  return -2;
    for (int i = 0; i < 5; ++i)
        if (PtInRect(&m_rcRows[i], p)) return i;
    return -1;
}

void Menu::EnsureBackBuffer(int w, int h) {
    if (!m_memDC) {
        HDC screen = GetDC(m_hwnd);
        m_memDC = CreateCompatibleDC(screen);
        ReleaseDC(m_hwnd, screen);
    }
    if (!m_memBmp || w != m_cw || h != m_ch) {
        if (m_memBmp) {
            SelectObject(m_memDC, m_memOld);
            DeleteObject(m_memBmp);
            m_memBmp = nullptr;
        }
        HDC screen = GetDC(m_hwnd);
        m_memBmp = CreateCompatibleBitmap(screen, w, h);
        ReleaseDC(m_hwnd, screen);
        m_memOld = (HBITMAP)SelectObject(m_memDC, m_memBmp);
        m_cw = w; m_ch = h;
    }
}

void Menu::Paint(HDC hdc) {
    RECT rc{};
    GetClientRect(m_hwnd, &rc);
    int W = rc.right - rc.left, H = rc.bottom - rc.top;
    if (W <= 0 || H <= 0) return;
    EnsureBackBuffer(W, H);

    Graphics g(m_memDC);
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);

    // panel
    {
        GraphicsPath path;
        RoundRectPath(path, Rect(0, 0, W - 1, H - 1), 18);
        LinearGradientBrush br(Point(0, 0), Point(0, H), C_BgTop, C_BgBottom);
        g.FillPath(&br, &path);
        Pen pen(C_Border, 2.0f);
        g.DrawPath(&pen, &path);
    }

    // header + divider
    {
        Font title(L"Segoe UI", 21, FontStyleBold, UnitPixel);
        SolidBrush gold(C_Gold);
        g.DrawString(L"ML ESP", -1, &title, PointF(18, 8), &gold);

        Font sub(L"Segoe UI", 11, FontStyleRegular, UnitPixel);
        SolidBrush dim(C_SubText);
        g.DrawString(L"Mobile Legends overlay", -1, &sub, PointF(19, 34), &dim);

        Pen dp(Color(70, 198, 160, 74), 1.0f);
        g.DrawLine(&dp, 16.0f, 64.0f, (REAL)(W - 16), 64.0f);
    }

    // close button (X)
    {
        bool hot = (m_hover == -3);
        SolidBrush cb(hot ? Color(255, 200, 70, 70) : Color(160, 60, 80, 105));
        g.FillEllipse(&cb, Rect(m_rcClose.left, m_rcClose.top,
                                m_rcClose.right - m_rcClose.left,
                                m_rcClose.bottom - m_rcClose.top));
        Pen xp(Color(255, 235, 240, 245), 2.0f);
        int cx = (m_rcClose.left + m_rcClose.right) / 2;
        int cy = (m_rcClose.top + m_rcClose.bottom) / 2;
        g.DrawLine(&xp, cx - 6, cy - 6, cx + 6, cy + 6);
        g.DrawLine(&xp, cx + 6, cy - 6, cx - 6, cy + 6);
    }

    // rows
    Font label(L"Segoe UI", 14, FontStyleRegular, UnitPixel);
    StringFormat sf;
    sf.SetLineAlignment(StringAlignmentCenter);
    sf.SetAlignment(StringAlignmentNear);

    for (int i = 0; i < 5; ++i) {
        const RECT& rr = m_rcRows[i];
        int x = rr.left, y = rr.top;
        int w = rr.right - rr.left, h = rr.bottom - rr.top;
        bool on = RowValue(i);
        bool hot = (m_hover == i);

        GraphicsPath rp;
        RoundRectPath(rp, Rect(x, y, w, h), 10);
        SolidBrush rb(hot ? C_RowHover : C_RowBg);
        g.FillPath(&rb, &rp);
        Pen edge(on ? Color(120, 214, 175, 80) : Color(70, 90, 120, 150), 1.0f);
        g.DrawPath(&edge, &rp);

        SolidBrush tb(C_Text);
        RectF tr((REAL)(x + 14), (REAL)y, (REAL)(w - 80), (REAL)h);
        g.DrawString(kLabels[i], -1, &label, tr, &sf, &tb);

        // pill switch
        int pw = 46, ph = 24;
        int px = x + w - pw - 12;
        int py = y + (h - ph) / 2;
        GraphicsPath pp;
        RoundRectPath(pp, Rect(px, py, pw, ph), ph / 2);
        SolidBrush pb(on ? C_On : C_Off);
        g.FillPath(&pb, &pp);

        int kr = ph - 6;
        int kx = on ? (px + pw - ph + 3) : (px + 3);
        SolidBrush kb(on ? C_OnKnob : C_OffKnob);
        g.FillEllipse(&kb, Rect(kx, py + 3, kr, kr));
    }

    // quit button
    {
        const RECT& qr = m_rcQuit;
        int x = qr.left, y = qr.top;
        int w = qr.right - qr.left, h = qr.bottom - qr.top;
        bool hot = (m_hover == -2);

        GraphicsPath qp;
        RoundRectPath(qp, Rect(x, y, w, h), 12);
        LinearGradientBrush qb(Point(x, y), Point(x, y + h),
                               hot ? Color(255, 205, 72, 72) : C_Quit,
                               hot ? Color(255, 150, 36, 36) : Color(255, 108, 28, 28));
        g.FillPath(&qb, &qp);
        Pen qpen(Color(160, 255, 190, 190), 1.0f);
        g.DrawPath(&qpen, &qp);

        Font qf(L"Segoe UI", 14, FontStyleBold, UnitPixel);
        SolidBrush qtext(Color(255, 255, 245, 245));
        StringFormat cf;
        cf.SetAlignment(StringAlignmentCenter);
        cf.SetLineAlignment(StringAlignmentCenter);
        g.DrawString(L"QUIT", -1, &qf, RectF((REAL)x, (REAL)y, (REAL)w, (REAL)h), &cf, &qtext);
    }

    BitBlt(hdc, 0, 0, W, H, m_memDC, 0, 0, SRCCOPY);
}

bool Menu::Create(HINSTANCE hInst, Overlay* ov) {
    m_ov = ov;

    GdiplusStartupInput gsi;
    GdiplusStartup((ULONG_PTR*)&m_token, &gsi, nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof wc;
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kMenuClass;
    RegisterClassExW(&wc);

    LayoutRects();

    int x = 20, y = 90;
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kMenuClass,
                             L"MLESP", WS_POPUP | WS_VISIBLE,
                             x, y, kWinW, kWinH, nullptr, nullptr, hInst, this);
    if (!m_hwnd) return false;

    HRGN rgn = CreateRoundRectRgn(0, 0, kWinW + 1, kWinH + 1, 18, 18);
    SetWindowRgn(m_hwnd, rgn, TRUE);

    ShowWindow(m_hwnd, SW_SHOW);
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, kWinW, kWinH,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}

}  // namespace esp
