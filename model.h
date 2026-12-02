typedef struct { int64_t x, y, z; } Position;
enum { PANEL_WIDTH = 325, PANEL_HEIGHT = 491 };

enum { PANEL_LEFT = 6, PANEL_TOP = 10, PANEL_RIGHT = 319 };
enum { PATH_LEFT = 22, PATH_WIDTH = 135, PATH_STEP = 146, PATH_TOP = 79, PATH_BOTTOM = 140 };
enum { SPELL_TOP = 157, SPELL_ROW_HEIGHT = 53, SPELL_VISIBLE_ROWS = 5 };
typedef struct { float x, y, scale; int height; } SkillPanelLayout;
typedef struct { int branch; unsigned spell; } SkillChoice;

/* Preserve one-byte saves and append a stable spell ID only for explicit selections. */
static SkillChoice read_skill_choice(const char *data, size_t length)
{
    if (!length || data[0] < '0' || data[0] > '2') return (SkillChoice){0};
    const int branch = data[0] - '0';
    if (length == 1) return (SkillChoice){branch, 0};
    if (!branch || length < 3 || length > 7 || data[1] != ':') return (SkillChoice){0};
    unsigned spell = 0;
    for (size_t i = 2; i < length; ++i) {
        if (data[i] < '0' || data[i] > '9') return (SkillChoice){0};
        spell = spell * 10 + (unsigned)(data[i] - '0');
    }
    return (SkillChoice){branch, spell};
}

/* The native skill pane ends left of center. Fit the mod pane in the right half. */
static SkillPanelLayout skill_panel_layout(float width, float height, int spell_rows)
{
    const int visible = spell_rows < SPELL_VISIBLE_ROWS ? spell_rows : SPELL_VISIBLE_ROWS;
    const int content = SPELL_TOP + visible * SPELL_ROW_HEIGHT + 22;
    const int pane_height = content < 300 ? 300 : content;
    const float width_scale = (width * 0.5f - 32) / PANEL_WIDTH;
    const float height_scale = (height - 24) / PANEL_HEIGHT;
    float scale = width_scale < height_scale ? width_scale : height_scale;
    if (scale > 1) scale = 1;
    return (SkillPanelLayout){width * 0.5f + 16, (height - PANEL_HEIGHT * scale) * 0.5f, scale, pane_height};
}

/* Use the same coordinates for the drawn pane, mouse clicks, and cursor. */
static BOOL skill_panel_point(SkillPanelLayout layout, float x, float y, int *panel_x, int *panel_y)
{
    if (layout.scale <= 0) return FALSE;
    const float local_x = (x - layout.x) / layout.scale, local_y = (y - layout.y) / layout.scale;
    if (local_x < PANEL_LEFT || local_x >= PANEL_RIGHT || local_y < PANEL_TOP || local_y >= layout.height - 10)
        return FALSE;
    *panel_x = (int)local_x;
    *panel_y = (int)local_y;
    return TRUE;
}

static int skill_column_at(int x)
{
    if (x >= PATH_LEFT && x < PATH_LEFT + PATH_WIDTH) return 1;
    if (x >= PATH_LEFT + PATH_STEP && x < PATH_LEFT + PATH_STEP + PATH_WIDTH) return 2;
    return 0;
}

static int skill_branch_at(int x, int y)
{
    return y >= PATH_TOP && y < PATH_BOTTOM ? skill_column_at(x) : 0;
}

static int skill_spell_row_at(int x, int y)
{
    if (!skill_column_at(x) || y < SPELL_TOP) return -1;
    const int offset = y - SPELL_TOP;
    const int row = offset / SPELL_ROW_HEIGHT;
    return row < SPELL_VISIBLE_ROWS && offset % SPELL_ROW_HEIGHT < SPELL_ROW_HEIGHT - 5 ? row : -1;
}

static int skill_scroll(int row, int delta, int spell_rows)
{
    const int limit = spell_rows > SPELL_VISIBLE_ROWS ? spell_rows - SPELL_VISIBLE_ROWS : 0;
    row += delta;
    return row < 0 ? 0 : row > limit ? limit : row;
}

/* Alpha's X handler toggles this controller byte. The SkillWidget is not a visibility widget. */
static BOOL native_skill_menu_open(const BYTE *controller)
{
    return controller && controller[0x8008f1] != 0;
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
    unsigned equipped_spell;
    uint32_t name_hash;
    DWORD ready_at, block_until;
    uint64_t blocker;
    const wchar_t *message;
    DWORD message_until;
    BOOL online, down[3];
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
