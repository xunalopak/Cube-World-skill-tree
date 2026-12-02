typedef struct { int64_t x, y, z; } Position;
enum { PANEL_WIDTH = 325, PANEL_HEIGHT = 491 };

/* Check whether a client-space mouse point lies inside the centered skill panel. */
static BOOL skill_panel_contains(int x, int y, int client_width, int client_height, float scale)
{
    if (scale <= 0) return FALSE;
    const int width = (int)(PANEL_WIDTH * scale);
    const int height = (int)(PANEL_HEIGHT * scale);
    const int left = (client_width - width) / 2;
    const int top = (client_height - height) / 2;
    return x >= left && x < left + width && y >= top && y < top + height;
}

/* Map client mouse coordinates to the selected branch card at the rendered scale. */
static int skill_branch_at(int x, int y, int client_width, int client_height, float scale)
{
    if (!skill_panel_contains(x, y, client_width, client_height, scale)) return 0;
    const int left = (client_width - (int)(PANEL_WIDTH * scale)) / 2;
    const int top = (client_height - (int)(PANEL_HEIGHT * scale)) / 2;
    const int panel_x = (int)((x - left) / scale);
    const int panel_y = (int)((y - top) / scale);
    if (panel_y < 72 || panel_y >= 186) return 0;
    if (panel_x >= 24 && panel_x < 115) return 1;
    if (panel_x >= 122 && panel_x < 207) return 2;
    return 0;
}

/* DirectInput mouse button offsets follow the three movement fields. */
static BOOL skill_mouse_button_offset(DWORD offset)
{
    return offset >= 12 && offset < 16;
}

#pragma pack(push, 4)
typedef struct {
    uint64_t source, target;
    float damage;
    BYTE critical, padding[3];
    int stun, slow;
    Position position;
    float push_x, push_y, push_z;
    BYTE flash, result, show_damage, trailing;
} Hit;
#pragma pack(pop)

_Static_assert(offsetof(Hit, position) == 0x20 && offsetof(Hit, result) == 0x45 &&
               sizeof(Hit) == 0x48, "Alpha hit layout");

typedef void (__thiscall *PublishHit)(void *effects, const Hit *hit);
typedef void *(__thiscall *NextEntity)(void **node);

typedef struct {
    Position banner, trap;
    DWORD banner_until, trap_until, scan_at, ambush_until, particles_at;
    uint64_t ambush_target;
    struct { uint64_t target; DWORD until; float capacity; } shields[2];
} CombatState;

typedef struct {
    void *world, *player;
    int level, role, slot, branch;
    uint32_t name_hash;
    DWORD ready_at, block_until;
    uint64_t blocker;
    const wchar_t *message;
    DWORD message_until;
    BOOL open, in_town, online, down[6];
    DWORD thread;
} PlayerState;

typedef BYTE (__thiscall *WidgetVisible)(void *widget);

static BOOL frontend_visible(const BYTE *controller, WidgetVisible visible)
{
    // Title, character selection/creation, world selection/creation, server and loading screens.
    static const unsigned offsets[] = {0x800874, 0x800880, 0x800888, 0x80088c, 0x800890, 0x800894, 0x800898};
    for (unsigned i = 0; i < sizeof(offsets) / sizeof(offsets[0]); ++i) {
        uint32_t widget;
        memcpy(&widget, controller + offsets[i], sizeof(widget));
        if (widget && visible((void *)(uintptr_t)widget)) return TRUE;
    }
    return FALSE;
}
