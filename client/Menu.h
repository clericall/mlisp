#pragma once

#include <windows.h>
#include <cstdint>

namespace esp { class Overlay; }

namespace esp {

// Custom-drawn, MLBB-styled control panel (dark navy + gold) with toggle
// switches. Same thread as the overlay so one message pump drives both.
class Menu {
public:
    bool Create(HINSTANCE hInst, Overlay* ov);
    HWND Hwnd() const { return m_hwnd; }

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void Paint(HDC hdc);
    void EnsureBackBuffer(int w, int h);
    void LayoutRects();
    int  HitTest(int x, int y) const;   // 0..3 row, -2 quit, -3 close, -1 none
    bool RowValue(int i) const;
    void FlipRow(int i);

    HWND     m_hwnd = nullptr;
    Overlay* m_ov   = nullptr;

    int      m_hover = -1;
    bool     m_tracking = false;
    bool     m_drag = false;
    POINT    m_dragOff{};

    unsigned long long m_token = 0;
    HDC      m_memDC = nullptr;
    HBITMAP  m_memBmp = nullptr;
    HBITMAP  m_memOld = nullptr;
    int      m_cw = 0, m_ch = 0;

    RECT     m_rcRows[5]{};
    RECT     m_rcQuit{}, m_rcClose{}, m_rcHeader{};
};

}  // namespace esp
