#include "Overlay.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include <gdiplus.h>
#pragma comment(lib, "gdiplus.lib")

namespace esp {

static const wchar_t* kClassName = L"MLESPOverlay";
static const COLORREF KEY = RGB(255, 0, 255);   // transparent key (avoid using)

bool Overlay::Create(HINSTANCE hInst) {
    Gdiplus::GdiplusStartupInput gsi;
    Gdiplus::GdiplusStartup((ULONG_PTR*)&m_gdiplusToken, &gsi, nullptr);

    // load the minimap image up front by decoding pixels directly
    {
        Gdiplus::Bitmap* bmp = Gdiplus::Bitmap::FromFile(m_mapPath.c_str());
        if (bmp && bmp->GetLastStatus() == Gdiplus::Ok) {
            int w = (int)bmp->GetWidth(), h = (int)bmp->GetHeight();
            Gdiplus::Rect rc(0, 0, w, h);
            Gdiplus::BitmapData bd;
            if (bmp->LockBits(&rc, Gdiplus::ImageLockModeRead,
                              PixelFormat32bppARGB, &bd) == Gdiplus::Ok) {
                m_mapPixels.resize((size_t)w * h);
                for (int y = 0; y < h; ++y) {
                    uint32_t* srow = (uint32_t*)((uint8_t*)bd.Scan0 + (size_t)y * bd.Stride);
                    for (int x = 0; x < w; ++x) m_mapPixels[(size_t)y * w + x] = srow[x];
                }
                bmp->UnlockBits(&bd);
                m_mapW = w; m_mapH = h;
                printf("[RADAR] loaded minimap (%dx%d), sample=%08X\n", w, h,
                       m_mapPixels.empty() ? 0u : m_mapPixels[(size_t)h / 2 * w + w / 2]);
            } else {
                printf("[RADAR] LockBits failed\n");
            }
        } else {
            printf("[RADAR] could not load minimap image\n");
        }
        delete bmp;
    }

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof wc;
    wc.style         = 0;
    wc.lpfnWndProc   = DefWindowProcW;   // we never handle paint
    wc.hInstance     = hInst;
    wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                    WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    m_W = GetSystemMetrics(SM_CXSCREEN);
    m_H = GetSystemMetrics(SM_CYSCREEN);

    m_hwnd = CreateWindowExW(exStyle, kClassName, L"MLESP", WS_POPUP,
                             0, 0, m_W, m_H, nullptr, nullptr, hInst, nullptr);
    if (!m_hwnd) return false;

    // 32bpp ARGB DIB for per-pixel-alpha compositing
    HDC screen = GetDC(nullptr);
    m_memDC = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = m_W;
    bi.bmiHeader.biHeight      = -m_H;   // top-down
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    m_bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    m_bits = (uint32_t*)bits;
    ReleaseDC(nullptr, screen);
    if (!m_bmp) return false;
    m_oldBmp = (HBITMAP)SelectObject(m_memDC, m_bmp);

    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    return true;
}

void Overlay::Destroy() {
    if (m_gdiplusToken) {
        Gdiplus::GdiplusShutdown((ULONG_PTR)m_gdiplusToken);
        m_gdiplusToken = 0;
    }
    if (m_memDC) {
        SelectObject(m_memDC, m_oldBmp);
        DeleteDC(m_memDC);
        m_memDC = nullptr;
    }
    if (m_bmp) { DeleteObject(m_bmp); m_bmp = nullptr; }
    if (m_hwnd) { DestroyWindow(m_hwnd); m_hwnd = nullptr; }
}

void Overlay::Update(const std::vector<Entity>& ents) {
    m_ents = ents;
    Render();
}

static void DrawText(HDC dc, int x, int y, COLORREF c, const char* s) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    TextOutA(dc, x, y, s, (int)strlen(s));
}

void Overlay::Render() {
    int W = m_W, H = m_H;

    // 1. fill whole surface with transparent key
    //    (DIB is BGRA; key magenta with alpha 0 == 0x00FF00FF)
    {
        size_t n = (size_t)W * H;
        for (size_t i = 0; i < n; ++i) m_bits[i] = 0x00FF00FFu;
    }

    // ---------------- radar panel ----------------
    const int S = m_radarSize, pad = 16;
    int px0 = (m_radarX >= 0) ? m_radarX : (W - S - pad);
    int py0 = (m_radarY >= 0) ? m_radarY : pad;
    if (false) {   // radar now drawn by RadarWindow
    RECT panel{px0, py0, px0 + S, py0 + S};
    if (!m_mapPixels.empty()) {
        uint32_t* dst = m_bits;
        for (int y = 0; y < S; ++y) {
            int sy = (int)((int64_t)y * m_mapH / S);
            if (sy >= m_mapH) sy = m_mapH - 1;
            uint32_t* drow = dst + (size_t)(py0 + y) * W + px0;
            const uint32_t* srow = &m_mapPixels[(size_t)sy * m_mapW];
            for (int x = 0; x < S; ++x) {
                int sx = (int)((int64_t)x * m_mapW / S);
                if (sx >= m_mapW) sx = m_mapW - 1;
                drow[x] = srow[sx] & 0x00FFFFFFu;
            }
        }
    } else {
        HBRUSH bg = CreateSolidBrush(RGB(12, 14, 20));
        FillRect(m_memDC, &panel, bg);
        DeleteObject(bg);
    }
    HPEN border = CreatePen(PS_SOLID, 2, RGB(80, 200, 120));
    SelectObject(m_memDC, border);
    Rectangle(m_memDC, px0, py0, px0 + S, py0 + S);
    DeleteObject(border);

    bool any = false;
    for (const auto& e : m_ents) {
        if (e.x == 0.0f && e.z == 0.0f) continue;
        any = true;
    }

    // fixed world bounds (matching the minimap image), not auto-fit
    auto RadarPt = [&](float wx, float wz) -> POINT {
        float ax = wx, az = wz;
        if (m_swapXZ) { float t = ax; ax = az; az = t; }
        float fx = (ax - m_mapMinX) / (m_mapMaxX - m_mapMinX);
        float fz = (az - m_mapMinZ) / (m_mapMaxZ - m_mapMinZ);
        if (m_mirrorX) fx = 1.0f - fx;
        if (m_mirrorZ) fz = 1.0f - fz;
        POINT p;
        p.x = px0 + (LONG)(fx * S);
        p.y = py0 + S - (LONG)(fz * S);
        return p;
    };

    int t1 = 0, t2 = 0;
    for (const auto& e : m_ents) {
        if (e.x == 0.0f && e.z == 0.0f) continue;
        POINT p = RadarPt(e.x, e.z);
        bool local = (e.flags & 1) != 0;
        COLORREF c = e.camp == 1 ? RGB(90, 190, 255)
                   : e.camp == 2 ? RGB(255, 80, 80)
                                 : RGB(255, 210, 60);
        if (e.camp == 1) ++t1; else if (e.camp == 2) ++t2;

        HBRUSH b = CreateSolidBrush(c);
        HPEN pen = CreatePen(PS_SOLID, local ? 3 : 1,
                             local ? RGB(255, 255, 255) : RGB(0, 0, 0));
        SelectObject(m_memDC, pen);
        SelectObject(m_memDC, b);
        int r = local ? 8 : 5;
        Ellipse(m_memDC, p.x - r, p.y - r, p.x + r, p.y + r);
        DeleteObject(b);
        DeleteObject(pen);
    }

    if (!any) {
        const char* msg = m_discovering
            ? "discovering... please wait"
            : "no active match";
        DrawText(m_memDC, px0 + 10, py0 + S / 2 - 8, RGB(150, 160, 170), msg);
    }
    DrawText(m_memDC, px0 + 8, py0 + 4, RGB(90, 220, 130), "MLESP radar");
    {
        char buf[96];
        snprintf(buf, sizeof buf, "T1=%d T2=%d total=%zu", t1, t2, m_ents.size());
        DrawText(m_memDC, px0 + 8, py0 + S - 18, RGB(180, 190, 200), buf);
    }
    }  // showRadar

    // ---------------- on-screen projected ESP ----------------
    const Entity* me = nullptr;
    for (const auto& e : m_ents) if (e.flags & 1) { me = &e; break; }

    auto ToScreen = [&](float nx, float ny, int& sx, int& sy) {
        sx = (int)((nx * 0.5f + 0.5f) * W);
        sy = (int)((1.0f - (ny * 0.5f + 0.5f)) * H);
    };

    int selfSx = W / 2, selfSy = H * 58 / 100;
    if (me && me->onscreen == 1) ToScreen(me->ndc_x, me->ndc_y, selfSx, selfSy);

    for (const auto& e : m_ents) {
        if (e.onscreen != 1) continue;
        if (e.flags & 1) continue;                 // skip self

        int sx, sy;
        ToScreen(e.ndc_x, e.ndc_y, sx, sy);

        bool enemy = (e.camp != 0 && (!me || e.camp != me->camp));
        // Creeps/bosses would arrive on the daemon's other entity list (tag 1).
        // The daemon does not emit them yet, so this stays inert for now and
        // hero rendering below is unaffected either way.
        if (e.tag == 1) {
            if (!showCreeps) continue;
            // A large health pool marks the objective bosses (Lord / Turtle).
            bool boss = (e.hpMax > 20000);
            COLORREF cc = boss ? RGB(255, 140, 40) : RGB(120, 220, 120);
            float ch = (e.depth > 0.01f) ? (m_boxScale * 0.35f / e.depth) : 26.0f;
            if (ch < 6.0f) ch = 6.0f;
            if (ch > 150.0f) ch = 150.0f;
            int chh = (int)ch, cwh = (int)(ch * 0.6f);
            RECT br{sx - cwh / 2, sy - chh, sx + cwh / 2, sy};
            HPEN pen = CreatePen(PS_SOLID, boss ? 2 : 1, cc);
            HGDIOBJ op = SelectObject(m_memDC, pen);
            HGDIOBJ ob = SelectObject(m_memDC, (HBRUSH)GetStockObject(NULL_BRUSH));
            Rectangle(m_memDC, br.left, br.top, br.right, br.bottom);
            SelectObject(m_memDC, ob);
            SelectObject(m_memDC, op);
            DeleteObject(pen);
            if (showHp && e.hpMax > 0) {
                RECT bg{br.left, br.top - 5, br.right, br.top - 1};
                HBRUSH dark = CreateSolidBrush(RGB(20, 20, 20));
                FillRect(m_memDC, &bg, dark);
                DeleteObject(dark);
                float frac = (float)e.hp / (float)e.hpMax;
                if (frac < 0) frac = 0;
                if (frac > 1) frac = 1;
                RECT fg{br.left, br.top - 5, br.left + (int)((br.right - br.left) * frac), br.top - 1};
                HBRUSH hb = CreateSolidBrush(cc);
                FillRect(m_memDC, &fg, hb);
                DeleteObject(hb);
            }
            continue;
        }

        COLORREF c = enemy ? RGB(255, 55, 55) : RGB(80, 180, 255);

        // hero box (feet at projected point), scaled by perspective depth
        float boxH = (e.depth > 0.01f) ? (m_boxScale / e.depth) : 96.0f;
        if (boxH < 14.0f) boxH = 14.0f;
        if (boxH > 420.0f) boxH = 420.0f;
        int bh = (int)boxH;
        int bw = (int)(boxH * 0.55f);
        int x0 = sx - bw / 2, y0 = sy - bh, x1 = sx + bw / 2, y1 = sy;
        if (showBoxes) {
            HPEN pen = CreatePen(PS_SOLID, 2, c);
            SelectObject(m_memDC, pen);
            SelectObject(m_memDC, (HBRUSH)GetStockObject(NULL_BRUSH));
            Rectangle(m_memDC, x0, y0, x1, y1);
            DeleteObject(pen);
        }

        // hp bar above box
        if (showHp && e.hpMax > 0) {
            RECT bg{x0, y0 - 7, x1, y0 - 2};
            HBRUSH dark = CreateSolidBrush(RGB(20, 20, 20));
            FillRect(m_memDC, &bg, dark);
            DeleteObject(dark);
            float frac = (float)e.hp / (float)e.hpMax;
            if (frac < 0) frac = 0; if (frac > 1) frac = 1;
            RECT fg{x0, y0 - 7, x0 + (int)((x1 - x0) * frac), y0 - 2};
            HBRUSH hb = CreateSolidBrush(RGB(70, 220, 70));
            FillRect(m_memDC, &fg, hb);
            DeleteObject(hb);
        }

        // tracer line from self to enemy
        if (showLines && enemy) {
            HPEN lp = CreatePen(PS_SOLID, 1, RGB(255, 55, 55));
            SelectObject(m_memDC, lp);
            MoveToEx(m_memDC, selfSx, selfSy, nullptr);
            LineTo(m_memDC, sx, sy);
            DeleteObject(lp);
        }
    }

    // self marker
    {
        HBRUSH b = CreateSolidBrush(RGB(255, 255, 255));
        SelectObject(m_memDC, (HPEN)GetStockObject(NULL_PEN));
        SelectObject(m_memDC, b);
        Ellipse(m_memDC, selfSx - 5, selfSy - 5, selfSx + 5, selfSy + 5);
        DeleteObject(b);
    }

    // 2. convert RGB->alpha: key pixels fully transparent, rest opaque
    {
        size_t n = (size_t)W * H;
        for (size_t i = 0; i < n; ++i) {
            if ((m_bits[i] & 0x00FFFFFFu) == 0x00FF00FFu) m_bits[i] = 0u;
            else m_bits[i] |= 0xFF000000u;
        }
    }

    // one-time probe of what actually landed in the panel
    {
        static int dbg = 0;
        if (dbg < 1) {
            dbg = 1;
            uint32_t c  = m_bits[(size_t)(py0 + S / 2) * W + (px0 + S / 2)];
            uint32_t c2 = m_bits[(size_t)(py0 + 3) * W + (px0 + 3)];
            printf("[RADAR] panel center RGB=%d,%d,%d corner RGB=%d,%d,%d\n",
                   (c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF,
                   (c2 >> 16) & 0xFF, (c2 >> 8) & 0xFF, c2 & 0xFF);
        }
    }

    // 3. composite the whole screen-sized surface
    HDC screen = GetDC(nullptr);
    POINT src{0, 0}, dst{0, 0};
    SIZE  size{W, H};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hwnd, screen, &dst, &size, m_memDC, &src, 0, &bf, ULW_ALPHA);
    ReleaseDC(nullptr, screen);
}

}  // namespace esp
