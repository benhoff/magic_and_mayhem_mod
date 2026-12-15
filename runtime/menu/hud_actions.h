/* Optional process-local HUD actions peer; shared wire contains only values. */
#include "../../protocols/include/mnm/hud_actions_v1.h"
static u32* hud_actions_words;
static int hud_actions_opened;
typedef void (WIN *HudActionsFn)(u32*, u32);
static HudActionsFn hud_actions_peer;

static void hud_actions_close(void) {
    if (hud_actions_words) {
        UnmapViewOfFile(hud_actions_words);
        hud_actions_words = 0;
    }
    hud_actions_peer = 0;
    hud_actions_opened = 0;
}

static void hud_actions_sample(void) {
    if (!hud_actions_opened) {
        hud_actions_opened = 1;
        char path[1040];
        u32 n = GetEnvironmentVariableA("MNM_MENU_CHANNEL", path, 1024);
        if (!n || n + 13 >= sizeof(path)) return;
        copy(path + n, MNM_HUD_ACTIONS_SUFFIX, 13);
        HANDLE file = CreateFileA(path, 0xc0000000u, 3u, 0, 3u, 0x80u, 0);
        if (file == (HANDLE)-1) return;
        u32 high = 0, size = GetFileSize(file, &high);
        HANDLE mapping = (size == MNM_HUD_ACTIONS_BYTES && !high)
            ? CreateFileMappingA(file, 0, 4u, 0, 0, 0) : 0;
        CloseHandle(file);
        if (!mapping) return;
        u32* p = MapViewOfFile(mapping, 2u | 4u, 0, 0, MNM_HUD_ACTIONS_BYTES);
        CloseHandle(mapping);
        if (!p) return;
        if (!mnm_hud_actions_header(p)) {
            UnmapViewOfFile(p);
            return;
        }
        hud_actions_words = p;
    }
    if (!hud_actions_words) return;
    if (!hud_actions_peer) {
        void* module = GetModuleHandleA("MnmRtsControls.dll");
        if (module) hud_actions_peer = (HudActionsFn)GetProcAddress(module, "RtsHudActionsV1");
    }
    if (hud_actions_peer) hud_actions_peer(hud_actions_words, MNM_HUD_ACTIONS_BYTES);
}
