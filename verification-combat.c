#include <assert.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

typedef uint8_t BYTE;
typedef uint32_t DWORD;
typedef int BOOL;
#define TRUE 1
#define FALSE 0
#define __thiscall
#define __fastcall
#define ELEMENTS(array) (sizeof(array) / sizeof((array)[0]))
#define FIELD(type, address, offset) (*(type *)((BYTE *)(address) + (offset)))
#define AT(address) env_function(address)
#include "model.h"

static PlayerState state;
static CombatState combat;
enum { HERO, FIRST, SECOND, THIRD, FOURTH, PET, TOTAL };
static BYTE entities[TOTAL][0x1a00], nodes[TOTAL + 1][0x20], world[0xd0], gc[0x800a78];
static BYTE wall_block[4] = {0, 0, 0, 1}, air[4], unloaded[4];
static BOOL wall;
static DWORD clock_ms;
static unsigned impact_count, particle_count, moving_count, persistent_count;
static Hit last_hit;

static BOOL pending(DWORD now, DWORD until) { return until && (int32_t)(until - now) > 0; }
static BYTE *controller(void) { return gc; }
static DWORD GetTickCount(void) { return clock_ms; }
static DWORD GetCurrentThreadId(void) { return 7; }
static void log_progress(const char *text) { (void)text; }
static void notify(const wchar_t *message, DWORD now) { state.message = message; state.message_until = now + 2400; }

static void displacement(Position from, Position to, float *x, float *y, float *z)
{
    *x = (float)(to.x - from.x) / 65536.0f;
    *y = (float)(to.y - from.y) / 65536.0f;
    *z = (float)(to.z - from.z) / 65536.0f;
}

static void *entity_with_id(void *ignored, uint64_t id)
{
    (void)ignored;
    return id < TOTAL ? entities[id] : NULL;
}

static BOOL hostile(void *target)
{
    return target && FIELD(BYTE, target, 0x60) == 1 && FIELD(float, target, 0x16c) > 0;
}

static void apply_hit(void *ignored, Hit *hit, void *effects, void *drops)
{
    (void)ignored; (void)effects; (void)drops;
    ++impact_count;
    last_hit = *hit;
    BYTE *target = entity_with_id(world, hit->target);
    assert(target && hit->damage >= 0);
    if (hit->result == 0) {
        FIELD(float, target, 0x16c) -= hit->damage;
        FIELD(int, target, 0x12c) = hit->stun;
        FIELD(int, target, 0x130) = hit->slow;
    }
}

static void publish(void *effects, const Hit *hit) { (void)effects; (void)hit; }

static void init_voxel(void *value);
static void publish_voxel(void *list, const void *value);

static float maximum_hp(void *player) { (void)player; return 100; }

static void *next_entity(void **node) { *node = FIELD(void *, *node, 0); return node; }

static BYTE *terrain(void *p, int64_t x, int64_t y, int64_t z, void *chunk)
{
    (void)p; (void)y; (void)chunk;
    return z < 0 || (wall && (x >> 16) == 6) ? wall_block : air;
}

static void *env_function(unsigned address)
{
    switch (address) {
    case 0x444db0: return maximum_hp;
    case 0x486290: return publish;
    case 0x465de0: return init_voxel;
    case 0x4869d0: return publish_voxel;
    case 0x5c3ea0: return next_entity;
    case 0x42f860: return terrain;
    case 0x76afc4: return unloaded;
    default: assert(!"Unmocked game function"); return NULL;
    }
}

#include "spells.h"

static void init_voxel(void *value)
{
    EffectVoxel *voxel = value;
    for (unsigned i = 0; i < 16; i += 5) voxel->matrix[i] = 1;
}

static void publish_voxel(void *list, const void *value)
{
    const EffectVoxel *voxel = value;
    assert(list == gc + 0x800740);
    assert(voxel->matrix[15] == 1 && voxel->age == 0);
    assert(voxel->scale > 0.1f && voxel->scale < 1 && voxel->color[3] == 1);
    assert(voxel->kind == 2 || voxel->kind == 3);
    assert(voxel->lifetime > 0 && voxel->lifetime <= 2500);
    ++particle_count;
    if (voxel->kind == 2) {
        assert(voxel->velocity[2] > 0);
        ++moving_count;
    }
    if (voxel->kind == 3 && voxel->lifetime == shape_ms) ++persistent_count;
}

static void check_visuals(unsigned minimum, BOOL sustained)
{
    assert(particle_count >= minimum && particle_count <= 700);
    assert(moving_count > 0 && moving_count < particle_count);
    assert((persistent_count > 0) == sustained);
}

static void locate(unsigned id, int x, int y)
{
    FIELD(Position, entities[id], 0x10) = (Position){x * 65536LL, y * 65536LL, 0};
}

static void init(unsigned role, int level, int branch)
{
    memset(entities, 0, sizeof(entities));
    memset(&combat, 0, sizeof(combat));
    state = (PlayerState){.player = entities[HERO], .world = world, .role = role,
                          .branch = branch, .level = level, .thread = 7};
    FIELD(void *, world, 4) = nodes[TOTAL];
    FIELD(void *, nodes[TOTAL], 0) = nodes[HERO];
    for (unsigned id = 0; id < TOTAL; ++id) {
        FIELD(void *, nodes[id], 0) = nodes[id + 1];
        FIELD(void *, nodes[id], 0x18) = entities[id];
        FIELD(uint64_t, entities[id], 8) = id;
        FIELD(BYTE, entities[id], 0x60) = id == HERO ? 0 : id == PET ? 5 : 1;
        FIELD(float, entities[id], 0x16c) = 100;
    }
    FIELD(uint64_t, entities[HERO], 0x11c8) = PET;
    FIELD(uint64_t, gc, 0x800a70) = FIRST;
    FIELD(float, gc, 0x1b8) = 90;
    FIELD(uint32_t, gc, 0x800740) = 1;
    FIELD(unsigned, gc, 0x800744) = 0;
    FIELD(float, entities[FIRST], 0x118c) = 1.57079633f;
    locate(FIRST, 10, 0);
    locate(SECOND, 14, 0);
    locate(THIRD, 21, 4);
    locate(FOURTH, 28, 4);
    locate(PET, 2, 1);
    clock_ms = 10000;
    impact_count = particle_count = moving_count = persistent_count = 0;
    wall = FALSE;
}

static BOOL cast(DWORD now)
{
    return current_spell()->cast(world, world, now);
}

static void attack(uint64_t source, uint64_t target, float damage, BYTE result)
{
    Hit hit = {.source = source, .target = target, .damage = damage, .result = result};
    assert(!state.online);
    observe_hit(world, NULL, &hit, world, world);
}

static BYTE widget_visible(void *widget) { return (uintptr_t)widget == 1; }

int main(void)
{
    SkillChoice choice = read_skill_choice("2", 1);
    assert(choice.branch == 2 && choice.spell == 0);
    choice = read_skill_choice("2:23", 4);
    assert(choice.branch == 2 && choice.spell == 23);
    assert(!read_skill_choice("0:23", 4).spell && !read_skill_choice("2:abc", 5).branch);
    assert(!read_skill_choice("1:123456", 8).branch && !read_skill_choice("1:", 2).branch);
    assert(skill_scroll(0, -1, 12) == 0);
    assert(skill_scroll(0, 1, 1) == 0);
    assert(skill_scroll(6, 1, 12) == 7);
    assert(skill_scroll(7, 1, 12) == 7);
    assert(skill_spell_row_at(89, SPELL_TOP - 1) < 0);
    assert(skill_spell_row_at(89, SPELL_TOP) == 0);
    assert(skill_spell_row_at(89, SPELL_TOP + SPELL_ROW_HEIGHT - 1) < 0);
    assert(skill_spell_row_at(230, SPELL_TOP + 4 * SPELL_ROW_HEIGHT) == 4);
    assert(skill_spell_row_at(230, SPELL_TOP + 5 * SPELL_ROW_HEIGHT) < 0);
    assert(skill_spell_row_at(162, SPELL_TOP) < 0);
    assert(skill_panel_layout(1280, 720, 128, 120, 300, 1, SKILL_TAB_PATHS).height <
           skill_panel_layout(1280, 720, 128, 120, 300, 5, SKILL_TAB_PATHS).height);
    assert(skill_panel_layout(1280, 720, 128, 120, 300, 5, SKILL_TAB_PATHS).height ==
           skill_panel_layout(1280, 720, 128, 120, 300, 12, SKILL_TAB_PATHS).height);
    for (unsigned i = 0; i < ELEMENTS(spells); ++i) {
        const Spell *spell = &spells[i];
        assert(spell->id > 0 && spell->id <= 99999 && spell->role >= 1 && spell->role <= 4);
        assert(spell->branch >= 1 && spell->branch <= 2 && spell->upgrade_level >= spell->unlock_level);
        for (unsigned j = 0; j < i; ++j) assert(spell->id != spells[j].id);
        assert(class_spell_by_id(spell->role, spell->id) == spell);
    }
    for (int role = 1; role <= 4; ++role) {
        assert(class_spell_rows(role) >= 1);
        for (int branch = 1; branch <= 2; ++branch) {
            const Spell *first = class_spell_at(role, branch, 0);
            assert(first && !class_spell_at(role, branch, class_spell_rows(role)));
            state = (PlayerState){.role = role, .branch = branch, .equipped_spell = 99999};
            assert(current_spell() == first);
        }
    }
    const int viewports[][2] = {{3440, 1440}, {1280, 720}, {800, 600}, {640, 480}, {360, 290}};
    for (unsigned i = 0; i < ELEMENTS(viewports); ++i) {
        const int width = viewports[i][0], height = viewports[i][1];
        const float native_x = width * 0.5f - 460, native_y = height * 0.5f - 240;
        const SkillPanelLayout layout = skill_panel_layout((float)width, (float)height,
                                                           native_x, native_y, 300, 12, SKILL_TAB_PATHS);
        const SkillPanelLayout base = skill_panel_layout((float)width, (float)height,
                                                         native_x, native_y, 300, 12, SKILL_TAB_BASE);
        assert(layout.x >= 0 && layout.x + PANEL_WIDTH * layout.scale <= width);
        assert(layout.y >= 0 && layout.y + layout.height * layout.scale <= height);
        assert(base.x == layout.x && base.y == layout.y && base.scale == layout.scale);
        if (native_x >= 16 && native_y >= 50) {
            assert(fabsf(base.x + PANEL_LEFT * base.scale - native_x) < 0.25f);
            assert(fabsf(base.y + (TAB_BOTTOM + 6) * base.scale - native_y) < 0.25f);
        }
        int x, y;
        assert(!skill_panel_point(layout, layout.x, layout.y, &x, &y));
        const float tab_row = base.y + (TAB_TOP + 10) * base.scale;
        assert(skill_panel_point(base, base.x + (TAB_X + 40) * base.scale, tab_row, &x, &y));
        assert(skill_tab_at(x, y) == SKILL_TAB_BASE);
        assert(skill_panel_point(base, base.x + (TAB_X + TAB_STEP + 40) * base.scale, tab_row, &x, &y));
        assert(skill_tab_at(x, y) == SKILL_TAB_PATHS);
        assert(!skill_panel_point(base, base.x + 88 * base.scale, base.y + 100 * base.scale, &x, &y));
        const float row = layout.y + 100 * layout.scale;
        assert(skill_panel_point(layout, layout.x + 88 * layout.scale, row, &x, &y));
        assert(skill_branch_at(x, y) == 1);
        assert(skill_panel_point(layout, layout.x + 232 * layout.scale, row, &x, &y));
        assert(skill_branch_at(x, y) == 2);
        assert(skill_panel_point(layout, layout.x + 163 * layout.scale, row, &x, &y));
        assert(skill_branch_at(x, y) == 0);
        hotbar_icon_position((unsigned)width, (unsigned)height, &x, &y);
        assert(x == width / 2 + 86 && y == height - 42);
        assert(x + HOTBAR_ICON_SIZE < width && y + HOTBAR_ICON_SIZE < height);
    }
    assert(!native_skill_menu_open(NULL) && !native_skill_menu_open(gc));
    gc[0x8008f1] = 1;
    assert(native_skill_menu_open(gc));
    gc[0x8008f1] = 0;
    assert(!native_skill_menu_open(gc));
    FIELD(uint32_t, gc, 0x800874) = 2;
    assert(!frontend_visible(gc, widget_visible));
    FIELD(uint32_t, gc, 0x800888) = 1;
    assert(frontend_visible(gc, widget_visible));
    FIELD(uint32_t, gc, 0x800888) = 0;
    FIELD(uint32_t, gc, 0x800898) = 1;
    assert(frontend_visible(gc, widget_visible));
    FIELD(uint32_t, gc, 0x800898) = 0;
    assert(!frontend_visible(gc, widget_visible));

    for (int level = 5; level <= 10; level += 5) {
        const BOOL advanced = level == 10;

        init(1, level, 1);
        assert(!cast(clock_ms) && particle_count == 0);
        attack(FIRST, HERO, 15, 1);
        assert(cast(clock_ms) && last_hit.target == FIRST && particle_count > 0);
        assert(last_hit.push_x == (advanced ? 18 : 11) && last_hit.stun == (advanced ? 800 : 250));
        check_visuals(advanced ? 110 : 50, FALSE);
        assert(!cast(clock_ms));

        init(1, level, 2);
        FIELD(Position, entities[HERO], 0x10).z = 32768;
        assert(cast(clock_ms) && (impact_count > 0) == advanced);
        advance_spells(world, world, clock_ms + 100);
        check_visuals(140, TRUE);
        unsigned banner_voxels = particle_count;
        attack(FIRST, HERO, 20, 0);
        assert(last_hit.damage == 13);
        attack(FIRST, PET, 20, 0);
        assert(last_hit.damage == 13);
        clock_ms += 8100;
        attack(FIRST, HERO, 20, 0);
        assert(last_hit.damage == 20);
        advance_spells(world, world, clock_ms);
        assert(particle_count == banner_voxels);

        init(4, level, 1);
        wall = TRUE;
        assert(!cast(clock_ms) && particle_count == 0);
        wall = FALSE;
        assert(cast(clock_ms) && FIELD(Position, entities[HERO], 0x10).x < 10 * 65536LL);
        check_visuals(advanced ? 100 : 80, FALSE);
        attack(HERO, FIRST, 10, 0);
        assert(last_hit.damage == (advanced ? 14.5f : 10));
        attack(HERO, FIRST, 10, 0);
        assert(last_hit.damage == 10);

        init(4, level, 2);
        locate(FIRST, 5, 0);
        FIELD(BYTE, entities[FIRST], 0x68) = 39;
        assert(cast(clock_ms) && FIELD(BYTE, entities[FIRST], 0x68) == 0);
        assert(impact_count == 1 && last_hit.stun == 900 && last_hit.slow == (advanced ? 3500 : 0));
        check_visuals(advanced ? 90 : 75, FALSE);

        init(2, level, 1);
        assert(cast(clock_ms) && impact_count == 2 && last_hit.target == SECOND);
        assert(last_hit.stun == (advanced ? 700 : 0) && particle_count > 0);
        check_visuals(100, FALSE);

        init(2, level, 2);
        assert(cast(clock_ms));
        advance_spells(world, world, clock_ms + 100);
        assert(impact_count == 0 && particle_count > 0);
        check_visuals(70, TRUE);
        unsigned armed_voxels = particle_count;
        locate(FIRST, 3, 0);
        locate(SECOND, 8, 0);
        advance_spells(world, world, clock_ms + 400);
        assert(impact_count == (advanced ? 2 : 1) && FIELD(int, entities[FIRST], 0x12c) == 2500);
        assert(particle_count >= armed_voxels + (advanced ? 150 : 100));
        unsigned triggered_voxels = particle_count;
        advance_spells(world, world, clock_ms + 700);
        assert(particle_count == triggered_voxels);

        init(3, level, 1);
        assert(cast(clock_ms) && impact_count == (advanced ? 4 : 3));
        assert(last_hit.target == (advanced ? FOURTH : THIRD) && last_hit.stun == (advanced ? 650 : 0));
        check_visuals(advanced ? 175 : 120, FALSE);

        init(3, level, 2);
        FIELD(uint64_t, gc, 0x800a70) = PET;
        assert(cast(clock_ms));
        advance_spells(world, world, clock_ms + 100);
        check_visuals(advanced ? 250 : 125, TRUE);
        attack(FIRST, PET, 30, 0);
        assert(fabsf(last_hit.damage - 6) < 0.01f);
        attack(FIRST, HERO, 15, 0);
        assert(fabsf(last_hit.damage - (advanced ? 0 : 15)) < 0.01f);
    }
    init(3, 10, 1);
    FIELD(unsigned, gc, 0x800744) = 4300;
    assert(cast(clock_ms) && impact_count == 4 && particle_count == 0);
    puts("Spell combat and pixel-node hit testing passed.");
}
