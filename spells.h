typedef struct {
    unsigned id;
    int role, branch, unlock_level, upgrade_level;
    int icon_x, icon_y;
    const wchar_t *name, *effect, *upgrade;
    DWORD cooldown;
    BOOL (*cast)(void *effects, void *drops, DWORD now);
} Spell;

static Position position_of(void *entity) { return FIELD(Position, entity, 0x10); }
static uint64_t id_of(void *entity) { return FIELD(uint64_t, entity, 8); }

/* Read the health limit reported by the game and ignore invalid values. */
/* Read the target health limit, falling back when the engine returns invalid data. */
static float max_hp(void *entity)
{
    float hp = ((float (__thiscall *)(void *))AT(0x444db0))(entity);
    return hp > 0 && hp < 10000000 ? hp : 1;
}

/* Check horizontal radius and vertical tolerance around a point. */
/* Check a horizontal radius and vertical tolerance around a position. */
static BOOL within(Position center, Position point, float radius, float height)
{
    float x, y, z;
    displacement(center, point, &x, &y, &z);
    return x*x + y*y <= radius*radius && z >= -height && z <= height;
}

/* Add a world-space offset using the game's 16.16 fixed-point coordinates. */
/* Apply a world-space offset to 16.16 fixed-point coordinates. */
static Position offset_position(Position p, float x, float y, float z)
{
    p.x += (int64_t)(x * 65536.0f);
    p.y += (int64_t)(y * 65536.0f);
    p.z += (int64_t)(z * 65536.0f);
    return p;
}

/* Look up a voxel and use 31 for missing or unloaded terrain. */
/* Query a voxel and treat missing or unloaded terrain as blocked. */
static unsigned block_type(Position p)
{
    typedef BYTE *(__thiscall *LookupBlock)(void *, int64_t, int64_t, int64_t, void *);
    BYTE *block = ((LookupBlock)AT(0x42f860))(state.world, p.x, p.y, p.z, NULL);
    return !block || block == AT(0x76afc4) ? 31 : block[3] & 0x1f;
}

#include "effects.h"

/* Sample the path between two points to check for blocking voxels. */
/* Sample the segment for solid voxels before allowing movement or targeting. */
static BOOL clear_path(Position from, Position to)
{
    float x, y, z;
    displacement(from, to, &x, &y, &z);
    int steps = (int)(__builtin_sqrtf(x*x + y*y + z*z) * 2.0f) + 1;
    for (int step = 1; step <= steps; ++step) {
        float progress = (float)step / steps;
        unsigned kind = block_type(offset_position(from, x*progress, y*progress, z*progress));
        if (kind != 0 && kind != 2) return FALSE;
    }
    return TRUE;
}

/* Check visibility between entity-height points. */
/* Check line of sight between two entity-height positions. */
static BOOL visible(Position from, Position to)
{
    return clear_path(offset_position(from, 0, 0, 1.5f), offset_position(to, 0, 0, 1.5f));
}

/* Convert the game's yaw angle to a horizontal unit vector. */
/* Convert the player's yaw angle to a horizontal unit vector. */
static void aim_direction(float *x, float *y)
{
    const float radians = FIELD(float, controller(), 0x1b8) * 0.01745329252f;
    const double angle = radians;
    *x = (float)sin(angle);
    *y = -(float)cos(angle);
}

/* An ally is the player or their living companion. */
/* Recognize the local player and their living pet as valid allies. */
static BOOL ally(void *target)
{
    if (!target || FIELD(float, target, 0x16c) <= 0) return FALSE;
    if (target == state.player) return TRUE;
    uint64_t pet = FIELD(uint64_t, state.player, 0x11c8);
    return pet && pet == id_of(target) && FIELD(BYTE, target, 0x60) == 5;
}

typedef struct { uint64_t id; float distance; } Candidate;

/* Collect hostile targets in range, keeping a stable nearest-first order. */
/* Collect hostile entities in range and sort them by distance. */
static unsigned nearby(Position origin, float radius, float height, float aim_x, float aim_y,
                       BOOL use_ray, BOOL use_cone, const uint64_t *excluded, unsigned excluded_count,
                       Candidate *result, unsigned capacity)
{
    void *head = FIELD(void *, state.world, 4);
    if (!head) return 0;
    unsigned size = 0;
    void *node = FIELD(void *, head, 0);
    for (unsigned count = 0; node && node != head && count < 4096; ++count) {
        void *target = FIELD(void *, node, 0x18);
        ((NextEntity)AT(0x5c3ea0))(&node);
        if (!target || target == state.player) continue;
        Position pos = position_of(target);
        float x, y, z;
        displacement(origin, pos, &x, &y, &z);
        float distance2 = x*x + y*y;
        if (distance2 > radius*radius || z < -height || z > height) continue;
        float along = x * aim_x + y * aim_y;
        if (use_ray && (along < 0 || along > radius || fabs(x * aim_y - y * aim_x) > 2.0)) continue;
        if (use_cone && (along < 0 || along*along < distance2 * 0.55f)) continue;
        if (!hostile(target)) continue;
        const uint64_t id = id_of(target);
        BOOL skipped = FALSE;
        for (unsigned i = 0; i < excluded_count; ++i) if (excluded[i] == id) skipped = TRUE;
        if (skipped) continue;
        float distance = use_ray ? along : distance2;
        unsigned at = size;
        while (at && result[at - 1].distance > distance) --at;
        if (at >= capacity || !visible(origin, pos)) continue;
        if (size < capacity) ++size;
        for (unsigned i = size - 1; i > at; --i) result[i] = result[i-1];
        result[at] = (Candidate){id, distance};
    }
    return size;
}

/* Resolve the selected hostile target or find one in the player's facing cone. */
/* Prefer the selected enemy, then search the player's forward cone. */
static void *aim_enemy(float range, float height)
{
    Position origin = position_of(state.player);
    void *selected = entity_with_id(state.world, FIELD(uint64_t, controller(), 0x800a70));
    if (hostile(selected) && within(origin, position_of(selected), range, height) && visible(origin, position_of(selected)))
        return selected;
    float x, y;
    aim_direction(&x, &y);
    Candidate candidate;
    return nearby(origin, range, height, x, y, FALSE, TRUE, NULL, 0, &candidate, 1) ?
        entity_with_id(state.world, candidate.id) : NULL;
}

/* Publish an impact through the engine, apply it, and record observed results. */
/* Submit an impact through the engine and apply it to the target. */
static BOOL strike(void *target, void *effects, void *drops, float damage, int stun, int slow, float push)
{
    if (!hostile(target)) return FALSE;
    Hit hit = {0};
    hit.source = id_of(state.player);
    hit.target = id_of(target);
    hit.position = position_of(target);
    hit.damage = damage;
    hit.stun = stun;
    hit.slow = slow;
    hit.show_damage = damage > 0;
    if (push) {
        float x, y, z;
        displacement(position_of(state.player), hit.position, &x, &y, &z);
        float length = __builtin_sqrtf(x*x + y*y);
        if (length > 0.05f) {
            hit.push_x = x * push / length;
            hit.push_y = y * push / length;
        }
        hit.push_z = push * 0.13f;
    }
    float before = FIELD(float, target, 0x16c);
    ((PublishHit)AT(0x486290))(effects, &hit);
    apply_hit(state.world, &hit, effects, drops);
    target = entity_with_id(state.world, hit.target);
    if (damage > 0) {
        float after = target ? FIELD(float, target, 0x16c) : 0;
        log_progress(after < before ? "native impact reduced HP" : "native impact did not reduce HP");
    }
    if (target && stun > 0 && FIELD(int, target, 0x12c) > 0) log_progress("native stun applied");
    if (target && slow > 0 && FIELD(int, target, 0x130) > 0) log_progress("native slow applied");
    return TRUE;
}

/* Spend a recent block to counterattack the enemy that supplied it. */
/* Counterattack the last enemy whose strike the player blocked. */
static BOOL riposte(void *effects, void *drops, DWORD now)
{
    if (!pending(now, state.block_until)) {
        notify(L"Block an attack before casting Riposte.", now);
        return FALSE;
    }
    void *target = entity_with_id(state.world, state.blocker);
    if (!hostile(target) || !within(position_of(state.player), position_of(target), 12, 5) ||
        !visible(position_of(state.player), position_of(target))) {
        notify(L"The blocked attacker is out of range.", now);
        return FALSE;
    }
    const BOOL improved = state.level >= 10;
    state.block_until = 0;
    Position from = offset_position(position_of(state.player), 0, 0, 1.5f);
    Position contact = offset_position(position_of(target), 0, 0, 1.7f);
    slash(from, contact, 2.45f, 0xffc25a, 440);
    if (improved) slash(from, contact, -1.65f, 0xff8247, 530);
    burst(contact, 6, improved ? 24 : 14, 0xffc35e, 0.37f, 570);
    return strike(target, effects, drops, max_hp(state.player) * 0.12f,
                  improved ? 800 : 250, 0, improved ? 18 : 11);
}

/* Protect nearby allies with a banner and knock back enemies when upgraded. */
/* Place a timed protective banner and repel nearby enemies when upgraded. */
static BOOL banner(void *effects, void *drops, DWORD now)
{
    const BOOL improved = state.level >= 10;
    combat.banner = position_of(state.player);
    combat.banner_until = now + 8000;
    combat.particles_at = 0;
    burst(offset_position(combat.banner, 0, 0, 0.5f), improved ? 18 : 8, 24, 0xffbc53, 0.45f, 650);
    if (improved) {
        Candidate enemies[8];
        unsigned count = nearby(combat.banner, 12, 5, 0, 0, FALSE, FALSE, NULL, 0, enemies, ELEMENTS(enemies));
        for (unsigned i = 0; i < count; ++i)
            strike(entity_with_id(state.world, enemies[i].id), effects, drops, 0, 300, 0, 10);
    }
    return TRUE;
}

/* Move to a clear landing point behind the aimed target. */
/* Find a clear landing point behind the aimed target and teleport there. */
static BOOL shadow_step(void *effects, void *drops, DWORD now)
{
    (void)effects;
    (void)drops;
    void *target = aim_enemy(17, 5);
    if (!target) return FALSE;
    const float yaw = FIELD(float, target, 0x118c);
    const float x = 2.8f * (float)sin((double)yaw);
    const float y = -2.8f * (float)cos((double)yaw);
    Position from = position_of(state.player);
    Position point = offset_position(position_of(target), -x, -y, 0);
    if (!visible(from, point)) return FALSE;
    for (int height = 1; height >= -2; --height) {
        Position landing = offset_position(point, 0, 0, (float)height);
        const unsigned floor = block_type(offset_position(landing, 0, 0, -0.5f));
        if (floor == 0 || floor == 2 || floor == 31 || block_type(landing) ||
            block_type(offset_position(landing, 0, 0, 1.5f))) continue;
        FIELD(Position, state.player, 0x10) = landing;
        FIELD(float, state.player, 0x34) = 0;
        FIELD(float, state.player, 0x38) = 0;
        shadow_shape(from, landing, state.level >= 10);
        if (state.level >= 10) {
            combat.ambush_target = id_of(target);
            combat.ambush_until = now + 5000;
        }
        log_progress("shadow step repositioned player");
        return TRUE;
    }
    return FALSE;
}

/* Interrupt nearby hostile attacks and apply the level-10 slow. */
/* Interrupt nearby hostile attacks and apply the upgrade slow. */
static BOOL powder(void *effects, void *drops, DWORD now)
{
    (void)now;
    const BOOL improved = state.level >= 10;
    Position origin = position_of(state.player);
    Candidate enemies[10];
    unsigned count = nearby(origin, 8, 4, 0, 0, FALSE, FALSE, NULL, 0, enemies, ELEMENTS(enemies));
    if (count) powder_shape(origin, improved);
    for (unsigned i = 0; i < count; ++i) {
        void *target = entity_with_id(state.world, enemies[i].id);
        if (!hostile(target)) continue;
        FIELD(BYTE, target, 0x68) = 0;
        FIELD(int, target, 0x6c) = 0;
        Position contact = position_of(target);
        burst(offset_position(contact, 0, 0, 1.8f), 3, 10, 0xf2cfeb, 0.32f, 460);
        if (improved) ring(contact, 1.4f, 0.28f, 0, 10, 0xb07fff, 0.31f, 710);
        strike(target, effects, drops, 0, 900, improved ? 3500 : 0, 0);
    }
    return count > 0;
}

/* Strike hostile targets along the aiming ray, in nearest-first order. */
/* Strike hostiles along the arrow ray from nearest to farthest. */
static BOOL piercing_shot(void *effects, void *drops, DWORD now)
{
    (void)now;
    Position from = position_of(state.player);
    float ax, ay;
    aim_direction(&ax, &ay);
    void *target = aim_enemy(32, 5);
    if (target) {
        float x, y, z;
        displacement(from, position_of(target), &x, &y, &z);
        float length = __builtin_sqrtf(x*x + y*y);
        if (length > 0.1f) { ax = x / length; ay = y / length; }
    }
    Candidate enemies[6];
    unsigned count = nearby(from, 32, 2.75f, ax, ay, TRUE, FALSE, NULL, 0, enemies, ELEMENTS(enemies));
    if (!count) return FALSE;
    const float damage = max_hp(state.player) * 0.15f;
    unsigned landed = 0;
    Position last = offset_position(from, 0, 0, 1.5f);
    const BOOL improved = state.level >= 10;
    for (unsigned i = 0; i < count; ++i) {
        void *victim = entity_with_id(state.world, enemies[i].id);
        if (!victim) continue;
        Position ray = offset_position(from, ax * enemies[i].distance, ay * enemies[i].distance, 1.5f);
        if (!clear_path(offset_position(from, 0, 0, 1.5f), ray)) break;
        Position contact = offset_position(position_of(victim), 0, 0, 1.5f);
        if (strike(victim, effects, drops, damage, improved && landed ? 700 : 0, 0, 2)) {
            burst(contact, 4.5f, 12, improved && landed ? 0x59efcb : 0xffc759, 0.33f, 520);
            last = ray;
            ++landed;
        }
    }
    if (landed) shot_shape(offset_position(from, 0, 0, 1.5f), last, ax, ay, improved);
    return landed > 0;
}

/* Place a timed trap ahead of the player. */
/* Arm a timed root trap at a clear position in front of the player. */
static BOOL root_trap(void *effects, void *drops, DWORD now)
{
    (void)effects;
    (void)drops;
    Position from = position_of(state.player);
    float x, y;
    aim_direction(&x, &y);
    Position place = offset_position(from, x*2.5f, y*2.5f, 0);
    if (!visible(from, place) || block_type(place)) return FALSE;
    combat.trap = place;
    combat.trap_until = now + 18000;
    combat.particles_at = 0;
    combat.scan_at = now + 300;
    burst(offset_position(place, 0, 0, 0.4f), 5, 16, 0x9fda5c, 0.35f, 480);
    return TRUE;
}

/* Chain native impacts through nearby hostiles, avoiding previous targets. */
/* Chain native combat impacts through nearby enemies. */
static BOOL chain_lightning(void *effects, void *drops, DWORD now)
{
    (void)now;
    void *target = aim_enemy(24, 7);
    uint64_t hit[4];
    const BOOL improved = state.level >= 10;
    const unsigned limit = improved ? 4 : 3;
    float damage = max_hp(state.player) * 0.13f;
    unsigned count = 0;
    Position last = offset_position(position_of(state.player), 0, 0, 2.0f);
    while (target && count < limit) {
        hit[count++] = id_of(target);
        Position origin = position_of(target);
        Position contact = offset_position(origin, 0, 0, 1.8f);
        lightning_bolt(last, contact, count - 1, improved);
        last = contact;
        Candidate next;
        const BOOL bounce = count < limit && nearby(origin, 12, 6, 0, 0, FALSE, FALSE, hit, count, &next, 1);
        strike(target, effects, drops, damage, improved && !bounce ? 650 : 0, 0, 0);
        target = bounce ? entity_with_id(state.world, next.id) : NULL;
        damage *= 0.8f;
    }
    return count > 0;
}

/* Assign a timed damage-absorption shield to an ally. */
/* Start or refresh a timed damage-absorption shield on one ally. */
static void shield(unsigned index, void *target, float capacity, DWORD until)
{
    combat.shields[index].target = id_of(target);
    combat.shields[index].capacity = capacity;
    combat.shields[index].until = until;
}

/* Protect the selected ally, the player, or an additional nearby companion. */
/* Shield the selected ally or self, adding a second shield when upgraded. */
static BOOL prism(void *effects, void *drops, DWORD now)
{
    (void)effects;
    (void)drops;
    void *selected = entity_with_id(state.world, FIELD(uint64_t, controller(), 0x800a70));
    void *target = ally(selected) && within(position_of(state.player), position_of(selected), 18, 8) &&
        visible(position_of(state.player), position_of(selected)) ? selected : state.player;
    const float hp = max_hp(state.player);
    shield(0, target, hp * 0.24f, now + 8500);
    combat.shields[1].until = 0;
    combat.particles_at = 0;
    if (state.level >= 10) {
        const uint64_t pet = FIELD(uint64_t, state.player, 0x11c8);
        void *other = target != state.player ? state.player : pet ? entity_with_id(state.world, pet) : NULL;
        if (ally(other) && within(position_of(state.player), position_of(other), 18, 8))
            shield(1, other, hp * 0.15f, now + 8500);
        else combat.shields[0].capacity += hp * 0.10f;
    }
    burst(offset_position(position_of(target), 0, 0, 1.8f), 5, 18, 0x89eaff, 0.36f, 560);
    return TRUE;
}

/* Refresh active spell visuals and detect enemies entering the root trap. */
/* Refresh active spell visuals and update timed traps and shields. */
static void advance_spells(void *effects, void *drops, DWORD now)
{
    if (!pending(now, combat.particles_at)) {
        combat.particles_at = now + pulse_ms;
        if (pending(now, combat.banner_until)) banner_shape(combat.banner, now);
        if (pending(now, combat.trap_until)) trap_shape(combat.trap, now);
        for (unsigned i = 0; i < ELEMENTS(combat.shields); ++i) {
            if (!pending(now, combat.shields[i].until)) continue;
            void *target = entity_with_id(state.world, combat.shields[i].target);
            if (!ally(target)) continue;
            prism_shape(position_of(target), now, state.level >= 10);
        }
    }
    if (!pending(now, combat.trap_until) || pending(now, combat.scan_at)) return;
    combat.scan_at = now + 100;
    Candidate first;
    if (!nearby(combat.trap, trap_radius, 3, 0, 0, FALSE, FALSE, NULL, 0, &first, 1)) return;
    combat.trap_until = 0;
    void *target = entity_with_id(state.world, first.id);
    if (!target) return;
    Position origin = position_of(target);
    root_cage(origin, 4, 2500);
    strike(target, effects, drops, 0, 2500, 0, 0);
    notify(L"Root Trap triggered.", now);
    log_progress("trap triggered by enemy");
    if (state.level >= 10) {
        Candidate others[4];
        const unsigned count = nearby(origin, 7, 4, 0, 0, FALSE, FALSE, &first.id, 1, others, ELEMENTS(others));
        for (unsigned i = 0; i < count; ++i) {
            void *other = entity_with_id(state.world, others[i].id);
            if (!hostile(other)) continue;
            root_cage(position_of(other), 3, 1500);
            strike(other, effects, drops, 0, 1500, 0, 0);
        }
    }
}

/* Observe local solo hits to power blocks, ambush bonuses, banners, and shields. */
/* Extend local hit handling with blocks, ambushes, banners, and shields. */
static void __fastcall observe_hit(void *world, void *ignored, Hit *hit, void *effects, void *drops)
{
    (void)ignored;
    if (world == state.world && state.player && !state.online &&
        state.thread == GetCurrentThreadId() && hit->damage > 0) {
        const DWORD now = GetTickCount();
        const uint64_t player = id_of(state.player);
        if (hit->result == 1 && hit->target == player && hit->source != player) {
            state.block_until = now + 2000;
            state.blocker = hit->source;
        } else if (hit->result == 0) {
            Hit adjusted = *hit;
            if (hit->source == player && hit->target == combat.ambush_target && pending(now, combat.ambush_until)) {
                combat.ambush_until = 0;
                adjusted.damage *= 1.45f;
                notify(L"Ambush!", now);
                log_progress("ambush increased damage");
            }
            if (pending(now, combat.banner_until)) {
                void *target = entity_with_id(world, hit->target);
                if (ally(target) && within(combat.banner, position_of(target), banner_radius, 8)) {
                    adjusted.damage *= 0.65f;
                    log_progress("banner reduced incoming damage");
                }
            }
            for (unsigned i = 0; i < ELEMENTS(combat.shields); ++i) {
                if (hit->target != combat.shields[i].target || !pending(now, combat.shields[i].until)) continue;
                float absorb = adjusted.damage < combat.shields[i].capacity ? adjusted.damage : combat.shields[i].capacity;
                combat.shields[i].capacity -= absorb;
                adjusted.damage -= absorb;
                if (absorb > 0) log_progress("prism absorbed incoming damage");
                if (combat.shields[i].capacity <= 0) combat.shields[i].until = 0;
            }
            apply_hit(world, &adjusted, effects, drops);
            return;
        }
    }
    apply_hit(world, hit, effects, drops);
}

/* The first entry in each path is the default for older saves. Keep IDs stable. */
static const Spell spells[] = {
    {1, 1, 1, 5, 10, 0, 2, L"Riposte", L"Counterattack and push back after a block.",
     L"Push farther and stun the attacker.", 6500, riposte},
    {2, 1, 2, 5, 10, 1, 2, L"Banner", L"Protect nearby allies for 8 seconds.",
     L"Knock back enemies when placed.", 22000, banner},
    {3, 2, 1, 5, 10, 2, 2, L"Piercing Shot", L"Pierce enemies along the arrow path.",
     L"Stun targets after the first hit.", 9000, piercing_shot},
    {4, 2, 2, 5, 10, 3, 2, L"Root Trap", L"Root the first enemy that triggers it.",
     L"Roots spread to nearby enemies.", 21000, root_trap},
    {5, 3, 1, 5, 10, 0, 3, L"Chain Lightning", L"Lightning bounces between up to 3 enemies.",
     L"Add one bounce and stun the final target.", 11000, chain_lightning},
    {6, 3, 2, 5, 10, 1, 3, L"Protective Prism", L"Absorb damage for you or the targeted ally.",
     L"Shield another ally or strengthen your shield.", 20000, prism},
    {7, 4, 1, 5, 10, 2, 3, L"Shadow Step", L"Blink behind the target if the path is clear.",
     L"Your next attack against the target is stronger.", 12000, shadow_step},
    {8, 4, 2, 5, 10, 3, 3, L"Blind Powder", L"Interrupt nearby enemies.",
     L"Also slow affected enemies.", 17000, powder},
};

static const Spell *class_spell_at(int role, int branch, int row)
{
    for (unsigned i = 0; i < ELEMENTS(spells); ++i)
        if (spells[i].role == role && spells[i].branch == branch && row-- == 0) return &spells[i];
    return NULL;
}

static const Spell *class_spell_by_id(int role, unsigned id)
{
    for (unsigned i = 0; i < ELEMENTS(spells); ++i)
        if (spells[i].role == role && spells[i].id == id) return &spells[i];
    return NULL;
}

static int class_spell_rows(int role)
{
    int counts[2] = {0};
    for (unsigned i = 0; i < ELEMENTS(spells); ++i)
        if (spells[i].role == role) ++counts[spells[i].branch - 1];
    return counts[0] > counts[1] ? counts[0] : counts[1];
}

static const Spell *current_spell(void)
{
    const Spell *spell = class_spell_by_id(state.role, state.equipped_spell);
    return spell && spell->branch == state.branch ? spell : class_spell_at(state.role, state.branch, 0);
}
