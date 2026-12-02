#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <d3d9.h>
#include <stdint.h>
#include <stddef.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

#define AT(address) (image + ((address) - 0x400000))
#define FIELD(type, address, offset) (*(type *)((BYTE *)(address) + (offset)))
#define ELEMENTS(array) (sizeof(array) / sizeof((array)[0]))

int _fltused;

#include "model.h"

typedef void (__thiscall *ApplyHit)(void *world, Hit *hit, void *effects, void *drops);
typedef void *(__thiscall *FindEntity)(void *tree, void **node, const uint64_t *id);
typedef BYTE (__stdcall *Hostility)(void *first, void *second);

static BYTE *image;
static ApplyHit apply_hit;
__attribute__((used, unused)) static void *init_drop_list;
static HWND game_window;
static float skill_panel_scale = 1.0f;
static volatile LONG pending_skill_click;
static volatile LONG panel_input_open;
static volatile LONG panel_input_scale = 1000;

static CombatState combat;
static PlayerState state;

static BOOL pending(DWORD now, DWORD until) { return until && (LONG)(until - now) > 0; }
static BYTE *controller(void) { return FIELD(BYTE *, AT(0x76b1c8), 0); }

/* Write a compact, character-specific diagnostic to the Wine debug log. */
static void log_progress(const char *event)
{
    char message[160];
    wsprintfA(message, "ArbreAlpha: %s slot=%d class=%d level=%d branch=%d coop=%d\n",
              event, state.slot, state.role, state.level, state.branch, state.online);
    OutputDebugStringA(message);
}

/* Build the save path from the slot, class, and character-name fingerprint. */
static void save_path(wchar_t *path, size_t count)
{
    DWORD length = GetModuleFileNameW(NULL, path, (DWORD)count);
    if (!length || length >= count - 65) { path[0] = 0; return; }
    wchar_t *end = wcsrchr(path, L'\\');
    if (!end) { path[0] = 0; return; }
    wsprintfW(end + 1, L"Save\\ArbreAlpha-%d-%d-%08lx.txt", state.slot, state.role,
              (unsigned long)state.name_hash);
}

/* Load the saved branch, accepting only the three defined values. */
static int load_branch(void)
{
    wchar_t path[MAX_PATH];
    save_path(path, ELEMENTS(path));
    if (!*path) return 0;
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return 0;
    char content[2];
    DWORD received;
    BOOL ok = ReadFile(file, content, sizeof(content), &received, NULL);
    CloseHandle(file);
    return ok && received == 1 && content[0] >= '0' && content[0] <= '2' ? content[0] - '0' : 0;
}

/* Atomically replace the selected-branch file to preserve character data. */
static BOOL save_branch(int branch)
{
    wchar_t path[MAX_PATH];
    save_path(path, ELEMENTS(path));
    if (!*path) return FALSE;
    wchar_t temporary[MAX_PATH];
    wsprintfW(temporary, L"%s.%lu.tmp", path, GetCurrentProcessId());
    HANDLE file = CreateFileW(temporary, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) return FALSE;
    const char value = (char)('0' + branch);
    DWORD written;
    BOOL ok = WriteFile(file, &value, 1, &written, NULL) && written == 1 && FlushFileBuffers(file);
    CloseHandle(file);
    if (ok && MoveFileExW(temporary, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return TRUE;
    DeleteFileW(temporary);
    return FALSE;
}

static void notify(const wchar_t *message, DWORD now)
{
    state.message = message;
    state.message_until = now + 2400;
}

static uint32_t character_name(void *player)
{
    const BYTE *name = (const BYTE *)player + 0x1168;
    uint32_t value = 2166136261u;
    for (unsigned i = 0; i < 16 && name[i]; ++i) value = (value ^ name[i]) * 16777619u;
    return value;
}

/* Clear cached player and combat state when the active world changes. */
static void clear_character(void)
{
    state.world = state.player = NULL;
    state.ready_at = state.block_until = state.message_until = 0;
    state.open = state.in_town = FALSE;
    InterlockedExchange(&panel_input_open, FALSE);
    memset(&combat, 0, sizeof(combat));
}

/* Validate the local player and refresh per-character progression state. */
static BOOL select_character(void *world)
{
    BYTE *gc = controller();
    if (!gc || world != gc + 0x2e4) return FALSE;
    if (frontend_visible(gc, (WidgetVisible)AT(0x47fa10))) {
        if (state.player) clear_character();
        return FALSE;
    }
    void *player = FIELD(void *, world, 0xb8);
    const int slot = FIELD(int, gc, 0x800a0c);
    if (!player || player != FIELD(void *, gc, 0x8006d0) || FIELD(void *, player, 0) != AT(0x6fd8cc) ||
        FIELD(BYTE, player, 0x60) != 0 || slot < 0 || slot >= 10000) {
        clear_character();
        return FALSE;
    }
    const int level = FIELD(int, player, 0x190);
    const int role = FIELD(BYTE, player, 0x140);
    if (level < 1 || level > 32767 || role < 1 || role > 4) {
        clear_character();
        return FALSE;
    }
    const uint32_t name = character_name(player);
    const BOOL changed = world != state.world || player != state.player || role != state.role ||
                         slot != state.slot || name != state.name_hash;
    if (changed) {
        clear_character();
        state.world = world;
        state.player = player;
        state.role = role;
        state.slot = slot;
        state.name_hash = name;
        state.branch = load_branch();
    }
    state.level = level;
    state.online = FIELD(BYTE, world, 0xb4) != 0 || FIELD(BYTE, gc, 0x8009b0) != 0;
    state.thread = GetCurrentThreadId();
    if (changed) log_progress("character ready");
    return TRUE;
}

/* Resolve an entity identifier through the game's entity tree. */
static void *entity_with_id(void *world, uint64_t id)
{
    BYTE *tree = (BYTE *)world + 4;
    void *node;
    ((FindEntity)AT(0x477d90))(tree, &node, &id);
    return node && node != FIELD(void *, tree, 0) ? FIELD(void *, node, 0x18) : NULL;
}

/* Return whether this live entity is an enemy. */
static BOOL hostile(void *entity)
{
    return entity && entity != state.player && FIELD(BYTE, entity, 0x60) != 0 &&
           FIELD(float, entity, 0x16c) > 0 &&
           ((Hostility)AT(0x596ca0))(state.player, entity) &&
           ((Hostility)AT(0x596ca0))(entity, state.player);
}

static void displacement(Position from, Position to, float *x, float *y, float *z)
{
    *x = (float)(to.x - from.x) / 65536.0f;
    *y = (float)(to.y - from.y) / 65536.0f;
    *z = (float)(to.z - from.z) / 65536.0f;
}

/* Detect a nearby town merchant for the branch-reset requirement. */
static BOOL near_shop(void *world, Position player)
{
    void *head = FIELD(void *, world, 4);
    if (!head) return FALSE;
    void *node = FIELD(void *, head, 0);
    for (unsigned count = 0; node && node != head && count < 4096; ++count) {
        void *resident = FIELD(void *, node, 0x18);
        if (resident && FIELD(BYTE, resident, 0x60) == 3) {
            BYTE role = FIELD(BYTE, resident, 0x140);
            if (role >= 128 && role <= 135) {
                float x, y, z;
                displacement(player, FIELD(Position, resident, 0x1c0), &x, &y, &z);
                if (x*x + y*y < 48*48 && z > -12 && z < 12) return TRUE;
            }
        }
        ((NextEntity)AT(0x5c3ea0))(&node);
    }
    return FALSE;
}

#include "sorts.h"

/* Detect a foreground key press edge so holding a key triggers once. */
static BOOL pressed(unsigned index, int key, BOOL foreground)
{
    const BOOL down = (GetAsyncKeyState(key) & 0x8000) != 0;
    const BOOL edge = foreground && down && !state.down[index];
    state.down[index] = down;
    return edge;
}

/* Handle branch selection and cast input on each solo world tick. */
__attribute__((used)) static void process_tick(void *world, void *effects, void *drops)
{
    if (!select_character(world)) {
        state.open = FALSE;
        InterlockedExchange(&panel_input_open, FALSE);
        return;
    }
    const BOOL foreground = game_window && GetAncestor(GetForegroundWindow(), GA_ROOT) ==
                                             GetAncestor(game_window, GA_ROOT);
    /* shortcut: follow native X toggles because SkillWidget cannot safely use WidgetVisible. */
    if (pressed(5, 'X', foreground)) state.open = !state.open;
    InterlockedExchange(&panel_input_open, state.open);
    const BOOL cast = pressed(1, VK_F7, foreground);
    const BOOL first = pressed(2, VK_F9, foreground);
    const BOOL second = pressed(3, VK_F10, foreground);
    const BOOL reset = pressed(4, VK_F11, foreground);
    const int click_branch = (int)InterlockedExchange(&pending_skill_click, 0);
    const DWORD now = GetTickCount();
    if (state.open && (first || second || reset || click_branch)) {
        state.in_town = near_shop(world, FIELD(Position, state.player, 0x10));
        if (reset) {
            if (!state.in_town) notify(L"Reset your path near a town merchant.", now);
            else if (save_branch(0)) {
                state.branch = 0;
                memset(&combat, 0, sizeof(combat));
                notify(L"Path reset.", now);
                log_progress("branch reset");
            } else {
                notify(L"Could not save your path.", now);
                log_progress("reset write failed");
            }
        } else if (state.branch) notify(L"Reset your choice near a town merchant.", now);
        else if (state.level < 5) notify(L"Choose a path at level 5.", now);
        else if (save_branch(first || click_branch == 1 ? 1 : 2)) {
            state.branch = first || click_branch == 1 ? 1 : 2;
            notify(L"Skill unlocked. Close the tree and press F7.", now);
            log_progress("branch saved");
        } else {
            notify(L"Could not save your path.", now);
            log_progress("branch write failed");
        }
    }

    if (!state.online) advance_spells(effects, drops, now);
    if (!cast || state.open) return;
    if (state.online) { notify(L"Active spells are available in solo play.", now); log_progress("coop cast ignored"); return; }
    if (state.level < 5 || !state.branch) return;
    if (state.branch > 2 || pending(now, state.ready_at) || FIELD(float, state.player, 0x16c) <= 0 ||
        FIELD(int, state.player, 0x12c) > 0) return;
    const Spell *spell = current_spell();
    if (spell->cast(effects, drops, now)) {
        state.ready_at = now + spell->cooldown;
        notify(spell->name, now);
        log_progress("cast completed");
    } else if (spell->cast != riposte) notify(L"No valid target or position.", now);
}

// Replaces only the list constructor call inside the solo world tick. Both game lists remain owned by Cube.exe.
__attribute__((naked)) static void tick_entry(void)
{
    __asm__ volatile(
        "pushl %ecx\n"
        "calll *_init_drop_list\n"
        "pushfl\n"
        "pushal\n"
        "pushl 36(%esp)\n"
        "pushl -0x2b28(%ebp)\n"
        "pushl %edi\n"
        "calll _process_tick\n"
        "addl $12, %esp\n"
        "popal\n"
        "popfl\n"
        "leal 4(%esp), %esp\n"
        "retl\n");
}

#include "overlay.h"

static BOOL same_call(const BYTE *site, const void *destination)
{
    int32_t rel;
    memcpy(&rel, site + 1, sizeof(rel));
    return *site == 0xe8 && (uintptr_t)site + 5 + rel == (uintptr_t)destination;
}

static BYTE *original_hit(BYTE *site)
{
    const BYTE prologue[] = {0x55, 0x8b, 0xec, 0x6a, 0xff, 0x68};
    uint32_t handler;
    memcpy(&handler, site + 6, 4);
    if (memcmp(site, prologue, sizeof(prologue)) || handler != (uintptr_t)AT(0x6f1c4b)) return NULL;
    BYTE *trampoline = VirtualAlloc(NULL, 16, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!trampoline) return NULL;
    memcpy(trampoline, site, 10);
    trampoline[10] = 0xe9;
    const uint32_t back = (uintptr_t)(site + 10) - (uintptr_t)(trampoline + 15);
    memcpy(trampoline + 11, &back, 4);
    DWORD previous;
    if (!VirtualProtect(trampoline, 16, PAGE_EXECUTE_READ, &previous)) {
        VirtualFree(trampoline, 0, MEM_RELEASE);
        return NULL;
    }
    FlushInstructionCache(GetCurrentProcess(), trampoline, 16);
    return trampoline;
}

/* Verify the executable build and install guarded engine hooks. */
static BOOL install(void)
{
    image = (BYTE *)GetModuleHandleW(NULL);
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)image;
    if (!image || dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0x40 || dos->e_lfanew > 0x1000)
        return FALSE;
    const IMAGE_NT_HEADERS32 *nt = (const IMAGE_NT_HEADERS32 *)(image + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386 ||
        nt->FileHeader.TimeDateStamp != 0x51ea955e || nt->OptionalHeader.SizeOfImage != 0x3bc000 ||
        nt->OptionalHeader.AddressOfEntryPoint != 0x28e1e0) return FALSE;
    if (!same_call(AT(0x60cd0b), AT(0x608f40)) || !same_call(AT(0x597229), AT(0x595a60)) ||
        !same_call(AT(0x4c874a), AT(0x627216))) return FALSE;
    const BYTE particle_list[] = {0x8d, 0xb7, 0x40, 0x07, 0x80, 0x00};
    if (!same_call(AT(0x495327), AT(0x465de0)) || !same_call(AT(0x49555f), AT(0x4869d0)) ||
        memcmp(AT(0x495f25), particle_list, sizeof(particle_list))) return FALSE;
    const struct { uintptr_t site; const void *hook; unsigned size; BYTE opcode; } hooks[] = {
        {0x595a60, observe_hit, 10, 0xe9},
        {0x60cd0b, tick_entry, 5, 0xe8},
        {0x4c874a, create_d3d, 5, 0xe8},
    };
    typedef struct { BYTE *site; unsigned size; BYTE code[10]; DWORD previous; } GamePatch;
    GamePatch patches[ELEMENTS(hooks)] = {0};
    for (unsigned i = 0; i < ELEMENTS(hooks); ++i) {
        GamePatch *p = &patches[i];
        p->site = AT(hooks[i].site);
        p->size = hooks[i].size;
        p->code[0] = hooks[i].opcode;
        const uint32_t relative = (uintptr_t)hooks[i].hook - (uintptr_t)(p->site + 5);
        memcpy(p->code + 1, &relative, sizeof(relative));
        if (p->size > 5) memset(p->code + 5, 0x90, p->size - 5);
    }
    BYTE *trampoline = original_hit(AT(0x595a60));
    if (!trampoline) return FALSE;
    unsigned writable = 0;
    for (; writable < ELEMENTS(patches); ++writable) {
        GamePatch *p = &patches[writable];
        if (!VirtualProtect(p->site, p->size, PAGE_EXECUTE_READWRITE, &p->previous)) break;
    }
    const BOOL ready = writable == ELEMENTS(patches);
    if (ready) {
        apply_hit = (ApplyHit)trampoline;
        init_drop_list = AT(0x608f40);
        game_create_d3d = (void *)AT(0x627216);
        for (unsigned i = 0; i < writable; ++i) {
            const GamePatch *p = &patches[i];
            memcpy(p->site, p->code, p->size);
            FlushInstructionCache(GetCurrentProcess(), p->site, p->size);
        }
    } else VirtualFree(trampoline, 0, MEM_RELEASE);
    while (writable) {
        GamePatch *p = &patches[--writable];
        VirtualProtect(p->site, p->size, p->previous, &p->previous);
    }
    return ready;
}

typedef HRESULT (WINAPI *InputCreateDevice)(void *, REFGUID, void **, IUnknown *);
typedef HRESULT (WINAPI *InputGetDeviceState)(void *, DWORD, void *);
typedef HRESULT (WINAPI *InputGetDeviceData)(void *, DWORD, void *, DWORD *, DWORD);
typedef struct { DWORD offset, data, timestamp, sequence, app_data; } InputEvent;
static void *input_vtable[11], *keyboard_vtable[31], *mouse_vtable[31];
static InputCreateDevice game_create_input_device;
static InputGetDeviceState game_get_keyboard_state, game_get_mouse_state;
static InputGetDeviceData game_get_keyboard_data, game_get_mouse_data;
static const GUID system_keyboard = {0x6f1d2b61, 0xd5a0, 0x11cf,
                                    {0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};
static const GUID system_mouse = {0x6f1d2b60, 0xd5a0, 0x11cf,
                                 {0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00}};

/* shortcut: filter standard system device formats; revisit if Cube changes its DirectInput data format. */
/* Hide DIK_X from Cube while leaving GetAsyncKeyState available to the mod. */
static HRESULT WINAPI filtered_device_state(void *device, DWORD size, void *data)
{
    HRESULT result = game_get_keyboard_state(device, size, data);
    if (SUCCEEDED(result) && data && size == 256) ((BYTE *)data)[0x2d] = 0;
    return result;
}

static HRESULT WINAPI filtered_device_data(void *device, DWORD size, void *data, DWORD *count, DWORD flags)
{
    HRESULT result = game_get_keyboard_data(device, size, data, count, flags);
    if (SUCCEEDED(result) && data && count && size == sizeof(InputEvent)) {
        InputEvent *events = data;
        DWORD kept = 0;
        for (DWORD i = 0; i < *count; ++i)
            if (events[i].offset != 0x2d) events[kept++] = events[i];
        *count = kept;
    }
    return result;
}

/* Make the custom panel modal to mouse input so clicks cannot attack behind it. */
static HRESULT WINAPI filtered_mouse_state(void *device, DWORD size, void *data)
{
    HRESULT result = game_get_mouse_state(device, size, data);
    if (SUCCEEDED(result) && data && size == 16 && InterlockedCompareExchange(&panel_input_open, 0, 0))
        memset((BYTE *)data + 12, 0, 4);
    return result;
}

static HRESULT WINAPI filtered_mouse_data(void *device, DWORD size, void *data, DWORD *count, DWORD flags)
{
    HRESULT result = game_get_mouse_data(device, size, data, count, flags);
    if (SUCCEEDED(result) && data && count && size == sizeof(InputEvent) &&
        InterlockedCompareExchange(&panel_input_open, 0, 0)) {
        InputEvent *events = data;
        DWORD kept = 0;
        for (DWORD i = 0; i < *count; ++i)
            if (!skill_mouse_button_offset(events[i].offset)) events[kept++] = events[i];
        *count = kept;
    }
    return result;
}

static HRESULT WINAPI filter_input_device(void *input, REFGUID device_id, void **device, IUnknown *outer)
{
    HRESULT result = game_create_input_device(input, device_id, device, outer);
    if (FAILED(result) || !device || !*device || !device_id) return result;
    void **copy;
    if (!memcmp(device_id, &system_keyboard, sizeof(GUID))) {
        copy = keyboard_vtable;
    } else if (!memcmp(device_id, &system_mouse, sizeof(GUID))) {
        copy = mouse_vtable;
    } else return result;
    void ***vtable = (void ***)(*device);
    if (*vtable != copy) {
        memcpy(copy, *vtable, sizeof(keyboard_vtable));
        if (copy == keyboard_vtable) {
            game_get_keyboard_state = (InputGetDeviceState)copy[9];
            game_get_keyboard_data = (InputGetDeviceData)copy[10];
            copy[9] = filtered_device_state;
            copy[10] = filtered_device_data;
        } else {
            game_get_mouse_state = (InputGetDeviceState)copy[9];
            game_get_mouse_data = (InputGetDeviceData)copy[10];
            copy[9] = filtered_mouse_state;
            copy[10] = filtered_mouse_data;
        }
        *vtable = copy;
    }
    return result;
}

HRESULT WINAPI DirectInput8Create(HINSTANCE instance, DWORD version, REFIID iid, void **result, IUnknown *outer)
{
    static HRESULT (WINAPI *forward)(HINSTANCE, DWORD, REFIID, void **, IUnknown *);
    if (!forward) {
        wchar_t path[MAX_PATH];
        UINT size = GetSystemDirectoryW(path, ELEMENTS(path));
        if (!size || size >= ELEMENTS(path) - 13) return E_FAIL;
        memcpy(path + size, L"\\dinput8.dll", sizeof(L"\\dinput8.dll"));
        HMODULE library = LoadLibraryW(path);
        if (!library) return E_FAIL;
        forward = (void *)GetProcAddress(library, "DirectInput8Create");
        if (!forward || forward == DirectInput8Create) {
            forward = NULL;
            FreeLibrary(library);
            return E_FAIL;
        }
    }
    const HRESULT status = forward(instance, version, iid, result, outer);
    if (SUCCEEDED(status) && result && *result) {
        void ***vtable = (void ***)(*result);
        if (*vtable != input_vtable) {
            memcpy(input_vtable, *vtable, sizeof(input_vtable));
            game_create_input_device = (InputCreateDevice)input_vtable[3];
            input_vtable[3] = filter_input_device;
            *vtable = input_vtable;
        }
    }
    return status;
}

BOOL WINAPI DllMain(HINSTANCE dll, DWORD reason, void *reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(dll);
        OutputDebugStringA(install() ? "ArbreAlpha: Alpha hooks installed\n" :
                           "ArbreAlpha: unsupported executable or overlapping hooks\n");
    }
    return TRUE;
}
