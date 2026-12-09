#define _CRT_SECURE_NO_WARNINGS
#include "DaemonMemory.h"
#include "Discovery.h"
#include "EspStream.h"
#include "Overlay.h"
#include "RadarWindow.h"
#include "Menu.h"
#include "Il2Cpp.h"
#include "WorldToScreen.h"
#include "IMemory.h"

#include "StatusOut.h"
#include "LicenseGate.h"
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

// MLBB loads its Unity and game libraries in this child process on LDPlayer.
static const char* DEFAULT_PROCESS = "com.mobile.legends:UnityKillsMe";
static const char* MODULE_NAME     = "liblogic.so";

static bool g_streamMode = false;
static bool g_noRadar     = false;
static bool g_teamRot    = true;   // radar auto-flips 180 on red team

static void printBanner(const char* process, int port) {
    puts("=== MLESP - Mobile Legends ESP Client ===");
    puts("  Backend: daemon-tcp (adb forward)");
    printf("  Target:  %s\n", process);
    printf("  Daemon:  127.0.0.1:%d\n", port);
    puts("==========================================\n");
}

static void usage(const char* exe) {
    printf("Usage: %s [--process <name>] [--port <n>] [--regions]\n", exe);
    printf("  --process <name>  Target Android process (default: %s)\n", DEFAULT_PROCESS);
    printf("  --port <n>        Daemon TCP port on 127.0.0.1 (default: %d)\n", MLRD_HOST_PORT);
    printf("  --regions         Print every readable region at startup (very verbose)\n");
    printf("  --discover        Run BattleManager discovery after boot test\n");
    printf("  --overlay         Live radar overlay (requires an active match)\n");
    printf("  --swap            Radar: swap x/z axes\n");
    printf("  --mirrorx         Radar: mirror horizontal axis\n");
    printf("  --mirrorz         Radar: mirror vertical axis\n");
    printf("  --rot <deg>       Rotate on-screen enemy lines (default -45)\n");
    printf("  --linescale <px>  Enemy-line length in px per world unit (default 34)\n");
    printf("  --boxscale <n>    ESP box size; boxH = n / depth (default 3000)\n");
    printf("  --ox <px>         Shift line origin horizontally from screen center\n");
    printf("  --oy <px>         Shift line origin vertically (hero sits below center)\n");
    printf("  --radar <px>      Radar panel size (default 210)\n");
    printf("  --radarx <px>     Radar panel X position (default: top-right)\n");
    printf("  --radary <px>     Radar panel Y position\n");
    printf("  --mapimg <file>   Minimap image for radar background (default minimap.jpg)\n");
    printf("  --mapmin <n>      World coord at map edge (default -56)\n");
    printf("  --mapmax <n>      World coord at opposite map edge (default 56)\n");
    printf("  --maprot <deg>    Radar rotation vs minimap image (default 45)\n");
    printf("  --stream          Radar as a normal titled window (for Discord/OBS capture)\n");
    printf("  --notteamrot      Disable radar auto-flip when on the red team\n");
    printf("  A bare number is accepted as the port for backwards compatibility.\n");
}

static bool bootTest(mem::DaemonMemory& mem, const char* process, int port) {
    printf("[BOOT] Attaching to %s ...\n", process);
    if (!mem.Attach(process)) {
        switch (mem.LastAttachError()) {
        case mem::AttachErr::NoDaemon:
            status::Line("boot: cannot reach the daemon");
            puts("        Check, in this order:");
            puts("          1. LDPlayer running with root, MLBB started");
            puts("          2. Daemon alive:      adb shell \"ps -A | grep mlrd\"");
            puts("             (start it:        adb shell \"su -c '/data/local/tmp/mlrd &'\"");
            puts("                               if it is not running)");
            printf("          3. Forward present:  adb forward tcp:%d tcp:%d\n", port, port);
            printf("             (check with:      adb forward --list)\n");
            break;
        case mem::AttachErr::NoProc:
            printf("[ERROR] Daemon is running, but process '%s' was not found.\n", process);
            puts("        The game is probably not started far enough yet.");
            puts("        Launch Mobile Legends and wait until it reaches the loading");
            puts("        screen or main menu, then run the client again.");
            break;
        default:
            printf("[ERROR] Daemon connection broke mid-request (malformed reply).\n");
            puts("        Restart the daemon in the guest and try again.");
            break;
        }
        return false;
    }
    printf("[BOOT] Attached. PID = %d\n", mem.Pid());
// Second gate check, now that the daemon is actually reachable. Bypassing
    // the check at startup alone is not enough to get a working overlay.
    if (lic::Revalidate() != lic::Result::Allowed) {
        fprintf(stderr, "MLESP: license re-check failed: %s\n  %s\n",
                lic::Describe(lic::Revalidate()), lic::LastMessage().c_str());
        return false;
    }

    printf("[BOOT] Finding %s base ...\n", MODULE_NAME);
    uint64_t size = 0;
    uint64_t base = mem.ModuleBase(MODULE_NAME, &size);
    if (base == 0) {
        if (mem.LastModuleNotFound()) {
            status::Line("boot: %s not mapped yet (game still loading)", MODULE_NAME);
            puts("        The game is likely still loading. Wait for the main menu");
            puts("        and try again.");
        } else {
            printf("[ERROR] Module lookup failed (connection lost?).\n");
        }
        return false;
    }
    printf("[BOOT] %s base = 0x%llx, size = 0x%llx\n", MODULE_NAME, (unsigned long long)base, (unsigned long long)size);

    printf("[BOOT] Reading ELF magic at module base ...\n");
    uint8_t magic[4] = {0};
    if (!mem.ReadRaw(base, magic, 4)) {
        printf("[ERROR] Failed to read ELF magic (connection lost?).\n");
        return false;
    }
    if (magic[0] != 0x7F || magic[1] != 'E' || magic[2] != 'L' || magic[3] != 'F') {
        printf("[ERROR] Not a valid ELF file. (got %02X %02X %02X %02X)\n", magic[0], magic[1], magic[2], magic[3]);
        return false;
    }
    printf("[BOOT] ELF magic verified: %02X %02X %02X %02X\n", magic[0], magic[1], magic[2], magic[3]);
    printf("[BOOT] Transport layer confirmed. Ready for offset discovery.\n\n");
    return true;
}

static void reportModules(mem::IMemory& mem) {
    static const char* kModules[] = {
        "liblogic.so", "libil2cpp.so", "libunity.so", "libmain.so",
    };
    puts("[MODULE] Startup module report:");
    for (const char* m : kModules) {
        uint64_t size = 0;
        uint64_t base = mem.ModuleBase(m, &size);
        if (base)
            printf("  %-14s base=0x%012llx size=0x%llx\n",
                   m, (unsigned long long)base, (unsigned long long)size);
        else
            printf("  %-14s not mapped\n", m);
    }
}

static void printRegions(mem::IMemory& mem) {
    std::vector<mem::Region> regions;
    if (!mem.Regions(regions)) {
        printf("[REGION] Failed to enumerate regions.\n");
        return;
    }
    printf("[REGION] %zu readable regions:\n", regions.size());
    for (size_t i = 0; i < regions.size(); ++i) {
        printf("  0x%016llx - 0x%016llx  %s\n",
               (unsigned long long)regions[i].base,
               (unsigned long long)(regions[i].base + regions[i].size),
               regions[i].name.c_str());
    }
}

static int overlayLoop(mem::DaemonMemory& mem, bool swapXZ, bool mirrorX, bool mirrorZ,
                       float rotDeg, int radarSize, float lineScale, float ox, float oy,
                       float boxScale, int radarX, int radarY,
                       const std::wstring& mapPath, float mapMin, float mapMax, float mapRot) {
    esp::Overlay ov;
    if (g_noRadar) ov.showRadar = false;
    ov.SetOrientation(swapXZ, mirrorX, mirrorZ);
    ov.SetRotationDeg(rotDeg);
    ov.SetRadarSize(radarSize);
    ov.SetRadarPos(radarX, radarY);
    ov.SetMapImage(mapPath.c_str());
    ov.SetMapBounds(mapMin, mapMax, mapMin, mapMax);
    ov.SetLineScale(lineScale);
    ov.SetOrigin(ox, oy);
    ov.SetBoxScale(boxScale);
    if (!ov.Create(GetModuleHandleW(nullptr))) {
        puts("[OVERLAY] window creation failed");
        return 1;
    }
    esp::Menu menu;
    if (!menu.Create(GetModuleHandleW(nullptr), &ov)) {
        puts("[MENU] window creation failed");
    }

    esp::RadarWindow radar;
    {
        int rx = (radarX >= 0) ? radarX : (GetSystemMetrics(SM_CXSCREEN) - radarSize - 16);
        int ry = (radarY >= 0) ? radarY : 16;
        radar.SetMapBounds(mapMin, mapMax, mapMin, mapMax);
        radar.SetOrientation(swapXZ, mirrorX, mirrorZ);
        radar.SetRotationDeg(mapRot);
        radar.SetStream(g_streamMode);
        radar.SetTeamRotate(g_teamRot);
        radar.SetShowCreeps(&ov.showCreeps);
        radar.Create(GetModuleHandleW(nullptr), mapPath.c_str(), rx, ry, radarSize, &ov.showRadar);
    }
    esp::EspStream stream(mem);
    std::vector<esp::Entity> ents;

    puts("[OVERLAY] running - radar top-right. Focus the game and play.");
    puts("[OVERLAY] close this console or press Ctrl+C to stop.");

    // message pump + ~33ms polling
    for (;;) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return 0;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        if (!stream.Poll(ents)) {
            puts("[OVERLAY] transport lost - daemon died?");
            return 1;
        }
        ov.SetDiscovering(stream.Discovering());
        ov.Update(ents);
        radar.Update(ents, stream.Discovering());

        // announce hero ids once (name icon files icons\<id>.png)
        {
            static std::set<uint32_t> seen;
            for (const auto& e : ents) {
                if (e.heroId && seen.insert(e.heroId).second)
                    printf("[HERO] id=%u camp=%u\n", e.heroId, e.camp);
            }
        }

        // heartbeat so it is obvious the stream is alive
        {
            static unsigned hb = 0;
            if (++hb % 60 == 0) {
                size_t heroes = 0, enemies = 0;
                uint32_t myCamp = 0;
                for (const auto& e : ents) if (e.flags & 1) myCamp = e.camp;
                for (const auto& e : ents) {
                    if (e.heroId) ++heroes;
                    if (e.camp && myCamp && e.camp != myCamp) ++enemies;
                }
                printf("[ESP] entities=%zu heroes=%zu enemies=%zu discovering=%d\n",
                       ents.size(), heroes, enemies, (int)stream.Discovering());
            }
        }

        // live radar calibration hotkeys (edge-triggered)
        {
            static bool  ps = swapXZ, pmx = mirrorX, pmz = mirrorZ;
            static float rdeg = mapRot;
            static bool kx = false, kc = false, kv = false, k1 = false, k2 = false, k3 = false;
            static bool kz = false, kb = false;
            bool nx = (GetAsyncKeyState('X') & 0x8000) != 0;
            bool nc = (GetAsyncKeyState('C') & 0x8000) != 0;
            bool nv = (GetAsyncKeyState('V') & 0x8000) != 0;
            bool n1 = (GetAsyncKeyState(VK_OEM_4) & 0x8000) != 0;   // [
            bool n2 = (GetAsyncKeyState(VK_OEM_6) & 0x8000) != 0;   // ]
            bool n3 = (GetAsyncKeyState('R') & 0x8000) != 0;
            bool nz = (GetAsyncKeyState('Z') & 0x8000) != 0;
            bool nb = (GetAsyncKeyState('B') & 0x8000) != 0;
            bool changed = false;
            if (nx && !kx) { ps = !ps; changed = true; }
            if (nc && !kc) { pmx = !pmx; changed = true; }
            if (nv && !kv) { pmz = !pmz; changed = true; }
            if (nz && !kz) { rdeg += 5.0f; changed = true; }        // rotate +
            if (nb && !kb) { rdeg -= 5.0f; changed = true; }        // rotate -
            if (n1 && !k1) { mapMin += 2.0f; mapMax -= 2.0f; changed = true; }  // zoom in
            if (n2 && !k2) { mapMin -= 2.0f; mapMax += 2.0f; changed = true; }  // zoom out
            if (n3 && !k3) { mapMin = -38.0f; mapMax = 38.0f; ps = false; pmx = false; pmz = false; rdeg = mapRot; changed = true; }
            kx = nx; kc = nc; kv = nv; k1 = n1; k2 = n2; k3 = n3; kz = nz; kb = nb;
            if (changed) {
                radar.SetOrientation(ps, pmx, pmz);
                radar.SetRotationDeg(rdeg);
                radar.SetMapBounds(mapMin, mapMax, mapMin, mapMax);
                printf("[RADAR] swap=%d mirrorx=%d mirrorz=%d rot=%.0f map=%.0f..%.0f\n",
                       (int)ps, (int)pmx, (int)pmz, rdeg, mapMin, mapMax);
                fflush(stdout);
            }
        }

        Sleep(30);
    }
}

static bool discover(mem::IMemory& mem, uint64_t* bmOut) {
    std::vector<mem::Region> regions;
    if (!mem.Regions(regions)) {
        puts("[DISC] region enumeration failed");
        return false;
    }
    printf("[DISC] %zu regions, scanning...\n", regions.size());

    mem::Discovery disc(mem);
    mem::GameOffsets off;
    uint32_t count = 0;
    uint64_t list = 0;
    uint64_t bm = disc.FindBattleManager(regions, off, nullptr, &count, &list);
    if (!bm) return false;

    printf("[DISC] BattleManager instance = 0x%llx (players=%u)\n",
           (unsigned long long)bm, count);

    std::vector<mem::EntitySnapshot> ents;
    if (disc.ReadEntities(bm, off, ents)) {
        printf("[DISC] %zu entities:\n", ents.size());
        for (auto& e : ents)
            printf("  ShowEntity 0x%llx -> LogicFighter 0x%llx\n",
                   (unsigned long long)e.showEntity,
                   (unsigned long long)e.logicFighter);
    } else {
        puts("[DISC] entity walk failed (list empty or unreadable)");
    }
    if (bmOut) *bmOut = bm;
    return true;
}

static void interactiveLoop(mem::IMemory& mem) {
    printf("=== Interactive Mode ===\n");
    printf("Commands: q <quit>  r <regions>  m <module>  x <addr> <bytes>  d <discover>\n\n");

    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        char cmd = line[0];
        if (cmd == 'q') break;
        if (cmd == 'r') { printRegions(mem); continue; }
        if (cmd == 'd') { discover(mem, nullptr); continue; }
        if (cmd == 'm') {
            char name[128] = {};
            if (sscanf_s(line + 2, "%127s", name, static_cast<unsigned>(_countof(name))) == 1) {
                uint64_t size = 0;
                uint64_t base = mem.ModuleBase(name, &size);
                if (base) printf("[MODULE] %s = 0x%llx (size 0x%llx)\n", name, (unsigned long long)base, (unsigned long long)size);
                else printf("[ERROR] Module not found.\n");
            }
            continue;
        }
        if (cmd == 'x') {
            uint64_t addr;
            int bytes;
            if (sscanf_s(line + 2, "%llx %d", (unsigned long long*)&addr, &bytes) == 2) {
                uint8_t buf[256] = {};
                if (mem.ReadRaw(addr, buf, (size_t)bytes)) {
                    printf("[MEM] 0x%016llx: ", (unsigned long long)addr);
                    for (int i = 0; i < bytes && i < 16; ++i) printf("%02X ", buf[i]);
                    printf("\n");
                } else {
                    printf("[ERROR] Read failed.\n");
                }
            }
        }
    }
}

int main(int argc, char** argv) {
// License gate. Deliberately the first thing that runs, and re-checked
    // later once the daemon is connected.
    {
        lic::Result gateResult = lic::Enforce();
        if (gateResult != lic::Result::Allowed) {
            status::Line("gate: %s - %s", lic::Describe(gateResult),
                         lic::LastMessage().c_str());
            fprintf(stderr, "MLESP: %s\n  %s\n", lic::Describe(gateResult),
                    lic::LastMessage().c_str());

            if (gateResult == lic::Result::NotRequired)
                fprintf(stderr, "MLESP: licensing disabled - set require_auth=1 "
                                "in mlesp_auth.ini to enforce\n");
            return 2;
        }
        fprintf(stderr, "MLESP: license ok\n");
        status::Line("gate: ok");
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);
    std::string process     = DEFAULT_PROCESS;
    int         port        = MLRD_HOST_PORT;
    bool        dumpRegions = false;
    bool        doDiscover  = false;
    bool        doOverlay   = false;
    bool        radarSwap   = false;
    bool        radarMirrorX = false;
    bool        radarMirrorZ = false;
    float       radarRot    = -45.0f;
    int         radarSize   = 210;
    float       lineScale   = 34.0f;
    float       lineOx      = 0.0f;
    float       lineOy      = 0.0f;
    float       boxScale    = 3000.0f;
    int         radarX      = -1;
    int         radarY      = -1;
    std::wstring mapPath    = L"minimap.jpg";
    float       mapMin      = -38.0f;
    float       mapMax      = 38.0f;
    float       mapRot      = 45.0f;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--process" && i + 1 < argc) {
            process = argv[++i];
        } else if (a == "--port" && i + 1 < argc) {
            port = atoi(argv[++i]);
        } else if (a == "--regions") {
            dumpRegions = true;
        } else if (a == "--discover") {
            doDiscover = true;
        } else if (a == "--overlay") {
            doOverlay = true;
        } else if (a == "--swap") {
            radarSwap = true;
        } else if (a == "--mirrorx") {
            radarMirrorX = true;
        } else if (a == "--mirrorz") {
            radarMirrorZ = true;
        } else if (a == "--rot" && i + 1 < argc) {
            radarRot = (float)atof(argv[++i]);
        } else if (a == "--linescale" && i + 1 < argc) {
            lineScale = (float)atof(argv[++i]);
        } else if (a == "--ox" && i + 1 < argc) {
            lineOx = (float)atof(argv[++i]);
        } else if (a == "--oy" && i + 1 < argc) {
            lineOy = (float)atof(argv[++i]);
        } else if (a == "--boxscale" && i + 1 < argc) {
            boxScale = (float)atof(argv[++i]);
        } else if (a == "--radarx" && i + 1 < argc) {
            radarX = atoi(argv[++i]);
        } else if (a == "--radary" && i + 1 < argc) {
            radarY = atoi(argv[++i]);
        } else if (a == "--mapimg" && i + 1 < argc) {
            std::string s = argv[++i];
            mapPath.assign(s.begin(), s.end());
        } else if (a == "--mapmin" && i + 1 < argc) {
            mapMin = (float)atof(argv[++i]);
        } else if (a == "--mapmax" && i + 1 < argc) {
            mapMax = (float)atof(argv[++i]);
        } else if (a == "--maprot" && i + 1 < argc) {
            mapRot = (float)atof(argv[++i]);
        } else if (a == "--stream") {
            g_streamMode = true;
        } else if (a == "--noradar") {
            g_noRadar = true;
        } else if (a == "--notteamrot") {
            g_teamRot = false;
        } else if (a == "--teamrot") {
            g_teamRot = true;
        } else if (a == "--radar" && i + 1 < argc) {
            radarSize = atoi(argv[++i]);
            if (radarSize < 80) radarSize = 80;
            if (radarSize > 600) radarSize = 600;
        } else if (a == "--help" || a == "-h") {
            usage(argv[0]);
            return 0;
        } else if (!a.empty() && isdigit((unsigned char)a[0])) {
            // Legacy form: MLESP.exe <port>
            port = atoi(a.c_str());
        } else {
            printf("[WARN] Ignoring unknown argument: %s\n", a.c_str());
            usage(argv[0]);
            return 0;
        }
    }

    printBanner(process.c_str(), port);

    mem::DaemonMemory mem("127.0.0.1", port);

    if (!bootTest(mem, process.c_str(), port)) return 1;

    reportModules(mem);
    if (dumpRegions) printRegions(mem);
    printf("\n");
    if (doDiscover) {
        if (!discover(mem, nullptr)) {
            puts("[DISC] Tip: discovery needs the game IN A MATCH - BattleManager");
            puts("      only holds a populated m_ShowPlayers during battle.");
            puts("      Start Practice vs AI, then run 'd' or --discover again.");
        }
    }
    if (doOverlay) {
        printf("[OVERLAY] Waiting for first frame (daemon discovers on first poll)...\n");
        return overlayLoop(mem, radarSwap, radarMirrorX, radarMirrorZ, radarRot, radarSize,
                           lineScale, lineOx, lineOy, boxScale, radarX, radarY,
                           mapPath, mapMin, mapMax, mapRot);
    }

    interactiveLoop(mem);

    printf("\n[SHUTDOWN] Client closed.\n");
    return 0;
}
