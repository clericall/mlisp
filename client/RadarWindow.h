#pragma once

#include "EspStream.h"

#include <windows.h>
#include <map>
#include <string>
#include <vector>

namespace esp {

// Standalone opaque, click-through radar window. Draws the minimap image with
// GDI+ onto its own window DC (no layered/DIB alpha) and overlays the dots.
class RadarWindow {
public:
    bool Create(HINSTANCE hInst, const wchar_t* imgPath, int x, int y, int size,
                bool* showFlag);
    void Destroy();
    bool IsValid() const { return m_hwnd != nullptr; }

    void Update(const std::vector<Entity>& ents, bool paused);

    void SetMapBounds(float minX, float maxX, float minZ, float maxZ) {
        m_minX = minX; m_maxX = maxX; m_minZ = minZ; m_maxZ = maxZ;
    }
    void SetOrientation(bool swapXZ, bool mirrorX, bool mirrorZ) {
        m_swap = swapXZ; m_mx = mirrorX; m_mz = mirrorZ;
    }
    void SetRotationDeg(float d) { m_rotDeg = d; }
    void SetPosition(int x, int y);
    void SetIconDir(const std::string& d) { m_iconDir = d; }
    void SetStream(bool s) { m_stream = s; }
    void SetTeamRotate(bool b) { m_teamRot = b; }
    void SetShowCreeps(bool* b) { m_showCreeps = b; }

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void Paint(HDC hdc);
    void* IconFor(uint32_t id);

    HWND    m_hwnd = nullptr;
    void*   m_img  = nullptr;      // Gdiplus::Image*
    int     m_size = 256, m_x = 10, m_y = 10;
    int     m_winW = 0, m_winH = 0;
    bool    m_stream = false;
    bool*   m_show = nullptr;
    std::vector<Entity> m_ents;
    bool    m_paused = false;

    // double buffer (kills per-frame flicker)
    HDC     m_memDC = nullptr;
    HBITMAP m_memBmp = nullptr;
    HBITMAP m_memOld = nullptr;
    int     m_cw = 0, m_ch = 0;

    std::map<uint32_t, void*> m_icons;   // heroId -> Gdiplus::Image* (or (void*)1 = none)
    std::string m_iconDir = "icons";

    float m_minX = -56.0f, m_maxX = 56.0f, m_minZ = -56.0f, m_maxZ = 56.0f;
    bool  m_swap = false, m_mx = false, m_mz = false;
    float m_rotDeg = 0.0f;
    bool  m_teamRot = true;   // flip 180 when on red team (camp 2)
    int   m_selfCamp = 0;     // camp of the local player in the last frame
    bool* m_showCreeps = nullptr;  // shared with the overlay menu toggle
    unsigned long long m_token = 0;
};

}  // namespace esp
