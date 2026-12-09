#pragma once

// Full-screen, per-pixel-alpha click-through overlay. Renders:
//   - radar panel (top-right)
//   - camera-free directional lines from screen center toward enemies
// Uses UpdateLayeredWindow with a 32bpp DIB (transparent everywhere except
// what we draw), so it composites cleanly over the emulator.

#include "EspStream.h"

#include <windows.h>
#include <cstdint>
#include <string>
#include <vector>

namespace esp {

class Overlay {
public:
    bool Create(HINSTANCE hInst);
    void Destroy();
    bool IsValid() const { return m_hwnd != nullptr; }

    void Update(const std::vector<Entity>& ents);
    void SetOrientation(bool swapXZ, bool mirrorX, bool mirrorZ) {
        m_swapXZ = swapXZ; m_mirrorX = mirrorX; m_mirrorZ = mirrorZ;
    }
    void SetRotationDeg(float deg) { m_rot = deg * 3.14159265f / 180.0f; }
    void SetRadarSize(int px)      { m_radarSize = px; }
    void SetRadarPos(int x, int y) { m_radarX = x; m_radarY = y; }
    void SetDiscovering(bool d)    { m_discovering = d; }
    void SetLineScale(float px)    { m_lineScale = px; }
    void SetOrigin(float ox, float oy) { m_ox = ox; m_oy = oy; }
    void SetBoxScale(float s)      { m_boxScale = s; }
    void SetMapBounds(float minX, float maxX, float minZ, float maxZ) {
        m_mapMinX = minX; m_mapMaxX = maxX; m_mapMinZ = minZ; m_mapMaxZ = maxZ;
    }
    void SetMapImage(const wchar_t* path) { if (path) m_mapPath = path; }
    HWND Hwnd() const { return m_hwnd; }

    // runtime toggles (driven by the menu window)
    bool showBoxes = true;
    bool showLines = true;
    bool showRadar = true;
    bool showHp    = true;
    bool showCreeps = false;   // jungle creeps + bosses (m_ShowMonsters)

private:
    void Render();

    HWND    m_hwnd = nullptr;
    HDC     m_memDC = nullptr;
    HBITMAP m_bmp = nullptr;
    HBITMAP m_oldBmp = nullptr;
    uint32_t* m_bits = nullptr;
    int     m_W = 0, m_H = 0;

    std::vector<uint32_t> m_mapPixels;         // decoded minimap (ARGB)
    int                   m_mapW = 0, m_mapH = 0;
    unsigned long long    m_gdiplusToken = 0;
    std::wstring         m_mapPath = L"minimap.jpg";
    bool                 m_mapTried = false;
    // fixed world bounds matching the minimap image
    float m_mapMinX = -56.0f, m_mapMaxX = 56.0f;
    float m_mapMinZ = -56.0f, m_mapMaxZ = 56.0f;

    std::vector<Entity> m_ents;

    // session-observed world extremes (raw, never padded - prevents drift)
    float m_sMinX = 1e9f, m_sMaxX = -1e9f;
    float m_sMinZ = 1e9f, m_sMaxZ = -1e9f;

    bool m_swapXZ = false, m_mirrorX = false, m_mirrorZ = false;
    float m_rot = 0.0f;
    int   m_radarSize = 210;
    int   m_radarX = -1, m_radarY = -1;   // -1 = auto (top-right)
    bool  m_discovering = false;
    float m_lineScale = 34.0f;   // on-screen pixels per world unit
    float m_ox = 0.0f, m_oy = 0.0f;   // async origin offset from screen center
    float m_boxScale = 3000.0f;  // box pixel height = boxScale / depth
};

}  // namespace esp
