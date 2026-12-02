#pragma pack(push, 4)
typedef struct {
    /* Layout consumed by Cube Alpha's client-side voxel particle renderer. */
    int kind, age;
    Position position, start;
    float rotation[3], color[4], velocity[3], spin[3], matrix[16], scale;
    BYTE flags[4];
    int lifetime;
} EffectVoxel;
#pragma pack(pop)

_Static_assert(offsetof(EffectVoxel, color) == 0x44 && offsetof(EffectVoxel, matrix) == 0x6c &&
               offsetof(EffectVoxel, lifetime) == 0xb4 && sizeof(EffectVoxel) == 0xb8,
               "Alpha client particle layout");

/* Append one bounded-lifetime voxel to the game's local particle list. */
static void emit_voxel(Position position, int color, float scale, int lifetime,
                       float vx, float vy, float vz)
{
    // The local particle list lets each effect expire without modifying the server packet format.
    BYTE *list = controller() + 0x800740;
    if (!FIELD(uint32_t, list, 0) || FIELD(unsigned, list, 4) >= 4300) return;
    typedef void (__thiscall *InitVoxel)(EffectVoxel *);
    typedef void (__thiscall *PushVoxel)(void *, const EffectVoxel *);
    EffectVoxel p = {0};
    ((InitVoxel)AT(0x465de0))(&p);
    p.kind = vx || vy || vz ? 2 : 3;
    p.position = p.start = position;
    p.color[0] = (float)((color >> 16) & 255) / 255;
    p.color[1] = (float)((color >> 8) & 255) / 255;
    p.color[2] = (float)(color & 255) / 255;
    p.color[3] = 1;
    p.velocity[0] = vx;
    p.velocity[1] = vy;
    p.velocity[2] = vz;
    p.scale = scale;
    p.lifetime = lifetime;
    ((PushVoxel)AT(0x4869d0))(list, &p);
}

/* Emit an unmoving voxel that expires after the requested lifetime. */
/* Emit one stationary voxel. */
static void voxel(Position position, int color, float scale, int lifetime)
{
    emit_voxel(position, color, scale, lifetime, 0, 0, 0);
}

/* Fill a beam with evenly spaced voxels, capped to keep casts bounded. */
/* Draw a capped line of voxels between two world positions. */
static void beam(Position from, Position to, int color, float scale, int lifetime)
{
    float x, y, z;
    displacement(from, to, &x, &y, &z);
    int steps = (int)(__builtin_sqrtf(x*x + y*y + z*z) / (scale * 1.25f)) + 1;
    if (steps > 96) steps = 96;
    for (int i = 1; i <= steps; ++i) {
        float t = (float)i / steps;
        voxel(offset_position(from, x*t, y*t, z*t), color, scale, lifetime);
    }
}

static const double full_turn = 6.28318530718;
static const int pulse_ms = 180, shape_ms = 205;
static const float banner_radius = 17, trap_radius = 3.5f;

/* Draw a circular outline around a center point. */
/* Draw an even circular outline using stationary voxels. */
static void ring(Position center, float radius, float height, double phase, unsigned points,
                 int color, float scale, int lifetime)
{
    for (unsigned i = 0; i < points; ++i) {
        double angle = phase + full_turn * i / points;
        voxel(offset_position(center, radius * (float)cos(angle), radius * (float)sin(angle), height),
              color, scale, lifetime);
    }
}

/* Launch a ring of animated voxels outward from a burst center. */
/* Launch a ring of animated voxels outward from an impact. */
static void burst(Position center, float speed, unsigned points, int color, float scale, int lifetime)
{
    for (unsigned i = 0; i < points; ++i) {
        double angle = full_turn * i / points;
        float x = (float)cos(angle), y = (float)sin(angle);
        float velocity = speed * (0.65f + 0.18f * (i % 3));
        emit_voxel(offset_position(center, x * 0.75f, y * 0.75f, 0.15f * (i % 4)),
                   color, scale, lifetime, x * velocity, y * velocity, 4.5f + 1.8f * (i % 5));
    }
}

/* Draw a curved, raised melee arc between two positions. */
/* Draw a curved, raised melee arc with a bright edge. */
static void slash(Position from, Position to, float bend, int color, int lifetime)
{
    float x, y, z;
    displacement(from, to, &x, &y, &z);
    float length = __builtin_sqrtf(x*x + y*y);
    float nx = length > 0.01f ? -y / length : 0;
    float ny = length > 0.01f ? x / length : 1;
    for (unsigned i = 0; i <= 30; ++i) {
        float t = i / 30.0f;
        float arc = 4 * t * (1 - t);
        Position p = offset_position(from, x*t + nx*bend*arc, y*t + ny*bend*arc, z*t + bend*arc*0.52f);
        voxel(p, color, 0.22f + 0.26f*arc, lifetime);
        if (i % 2 == 0)
            voxel(offset_position(p, nx * 0.2f, ny * 0.2f, 0.24f), 0xfff0b5, 0.17f, lifetime - 120);
    }
}

/* Draw the animated pennant and a ground-level outline of the banner radius. */
/* Render the waving banner and its ground-level protection boundary. */
static void banner_shape(Position center, DWORD now)
{
    double phase = (now % 2400) * full_turn / 2400;
    for (unsigned i = 0; i < 13; ++i)
        voxel(offset_position(center, 0, 0, 0.46f * i), i == 12 ? 0xffe7a0 : 0xcb913e,
              i == 12 ? 0.70f : 0.46f, shape_ms);
    for (int col = 0; col < 9; ++col) {
        float x = 0.40f * (col + 1);
        float wave = 0.09f * (col + 1) * (float)sin(phase - col * 0.48);
        for (int row = 0; row < 6 - col / 3; ++row) {
            BOOL emblem = (col == 3 && row >= 1 && row <= 3) ||
                          (row == 2 && col >= 2 && col <= 4);
            int color = emblem ? 0xffe192 : row == 0 ? 0xf6b64c : col % 2 ? 0xab183b : 0xc52b50;
            voxel(offset_position(center, x, wave, 5.08f - 0.4f * row), color, 0.41f, shape_ms);
        }
    }
    ring(center, 2.4f, 0.23f, phase, 16, 0xffac49, 0.34f, shape_ms);

    static const int heights[] = {0, 1, -1, 2, -2, 3, -3};
    Position floor = center;
    floor.z -= floor.z & 0xffff;
    for (unsigned i = 0; i < 48; ++i) {
        double angle = full_turn * i / 48;
        Position point = offset_position(floor, banner_radius * (float)cos(angle),
                                         banner_radius * (float)sin(angle), 0.35f);
        for (unsigned j = 0; j < ELEMENTS(heights); ++j) {
            Position mark = offset_position(point, 0, 0, (float)heights[j]);
            if (block_type(mark) != 0) continue;
            unsigned below = block_type(offset_position(mark, 0, 0, -0.78f));
            if (!below || below == 2 || below == 31) continue;
            BOOL bright = (i + now / pulse_ms) % 4 == 0;
            voxel(mark, bright ? 0xffe5a0 : 0xd27529, bright ? 0.65f : 0.40f, shape_ms);
            break;
        }
    }
}

/* Draw the departure and landing portals for Shadow Step. */
/* Render the paired portals and trail of a shadow teleport. */
static void shadow_shape(Position from, Position to, BOOL improved)
{
    float x, y, z;
    displacement(from, to, &x, &y, &z);
    for (unsigned i = 0; i <= 22; ++i) {
        float t = i / 22.0f;
        float arc = 4 * t * (1 - t);
        Position point = offset_position(from, x*t, y*t, z*t + 1.15f + arc);
        voxel(point, 0x6c38bd, 0.42f, 270 + 7 * i);
        if (i % 2 == 0) voxel(offset_position(point, 0, 0, 0.47f), 0xb591ff, 0.23f, 290);
    }
    ring(from, 2.15f, 0.22f, 0, 18, 0x9b59f6, 0.42f, 330);
    ring(to, 2.55f, 0.24f, 0.2, 24, 0xcc9aff, 0.5f, 500);
    if (improved) ring(to, 1.45f, 1.14f, 0.4, 12, 0xffcbf7, 0.25f, 570);
    burst(offset_position(to, 0, 0, 1), 4, 16, 0xae77ff, 0.38f, 610);
}

/* Draw the expanding smoke ring and sparks from Blind Powder. */
/* Render the expanding smoke ring and sparks from Blind Powder. */
static void powder_shape(Position center, BOOL improved)
{
    ring(center, 8, 0.25f, 0, 28, improved ? 0xae8ed8 : 0xb9a7ce, 0.35f, 360);
    burst(offset_position(center, 0, 0, 0.9f), 11, 28, 0x665271, 0.72f, 690);
    burst(offset_position(center, 0, 0, 1.8f), 8, 17, 0xffead0, 0.29f, 440);
}

/* Draw a spiraling tracer and forked arrowhead for Piercing Shot. */
/* Render a spiraling tracer and forked arrowhead for Piercing Shot. */
static void shot_shape(Position from, Position to, float ax, float ay, BOOL improved)
{
    float x, y, z;
    displacement(from, to, &x, &y, &z);
    beam(from, to, 0xffedb5, 0.33f, 270);
    for (unsigned i = 0; i <= 42; ++i) {
        float t = i / 42.0f;
        double twist = full_turn * 3 * t;
        float side = 0.63f * (float)cos(twist);
        voxel(offset_position(from, x*t - ay*side, y*t + ax*side, z*t + 0.63f*(float)sin(twist)),
              improved ? 0x34edc5 : 0xecb54f, 0.29f, 430);
    }
    for (int side = -1; side <= 1; side += 2)
        beam(offset_position(to, -ax * 2.8f - ay * side, -ay * 2.8f + ax * side, 0),
             to, 0xffd379, 0.44f, 420);
}

/* Draw the armed root sigil above its ground-level placement. */
/* Render the glowing armed-root sigil at the trap location. */
static void trap_shape(Position center, DWORD now)
{
    double phase = (now % 3600) * full_turn / 3600;
    ring(center, trap_radius, 0.26f, 0, 28, 0x83a749, 0.39f, shape_ms);
    for (unsigned arm = 0; arm < 3; ++arm) {
        for (unsigned i = 0; i < 10; ++i) {
            double angle = full_turn * arm / 3 + 0.27 * i;
            float radius = 0.25f + 0.28f * i;
            BOOL bright = (i + now / pulse_ms) % 5 == 0;
            voxel(offset_position(center, radius * (float)cos(angle), radius * (float)sin(angle), 0.36f),
                  bright ? 0xdbf583 : 0x587c30, bright ? 0.53f : 0.42f, shape_ms);
        }
    }
    voxel(offset_position(center, 0, 0, 1.0f + 0.13f * (float)sin(phase)), 0xc1f565, 0.63f, shape_ms);
}

/* Draw curling roots around a trapped target. */
/* Render curling roots climbing around a trapped target. */
static void root_cage(Position center, unsigned arms, int lifetime)
{
    for (unsigned arm = 0; arm < arms; ++arm) {
        for (unsigned i = 0; i < 12; ++i) {
            float t = i / 11.0f;
            double angle = full_turn * arm / arms + 1.9 * t;
            float radius = 2.15f - 1.35f*t;
            voxel(offset_position(center, radius * (float)cos(angle), radius * (float)sin(angle), 0.18f + 3.7f*t),
                  i % 4 == 3 ? 0xb4f264 : 0x648437, 0.54f - 0.22f*t, lifetime);
        }
    }
    burst(offset_position(center, 0, 0, 0.7f), 6, 13, 0xc4f575, 0.35f, 580);
}

/* Build a jagged bolt, small forks, and an impact burst for one bounce. */
/* Render a jagged lightning hop with forks and an impact burst. */
static void lightning_bolt(Position from, Position to, unsigned hop, BOOL improved)
{
    float x, y, z;
    displacement(from, to, &x, &y, &z);
    float length = __builtin_sqrtf(x*x + y*y);
    float nx = length > 0.01f ? -y / length : 0;
    float ny = length > 0.01f ? x / length : 1;
    Position previous = from;
    for (unsigned i = 1; i <= 7; ++i) {
        float t = i / 7.0f;
        float sign = (i + hop) % 2 ? -1 : 1;
        float spread = i < 7 ? sign * (0.48f + 0.42f * (i % 3)) : 0;
        Position joint = offset_position(from, x*t + nx*spread, y*t + ny*spread, z*t + spread);
        beam(previous, joint, i % 2 ? 0xe7fcff : 0xa2e9ff, 0.44f, 270 + 35 * hop);
        if (i == 2 || i == 5) {
            Position fork = offset_position(joint, x * 0.14f + nx * sign * 2, y * 0.14f + ny * sign * 2, 1.23f);
            beam(joint, fork, improved ? 0xb7a7ff : 0x3e9bff, 0.24f, 350);
        }
        previous = joint;
    }
    burst(to, 5.5f, 11, improved ? 0xb7a7ff : 0x69d2ff, 0.36f, 530);
}

/* Draw the orbiting six-sided crystal around a shielded ally. */
/* Render a rotating six-sided crystal around a shielded ally. */
static void prism_shape(Position center, DWORD now, BOOL improved)
{
    double phase = (now % 2900) * full_turn / 2900;
    const int edge = improved ? 0x9cc3ff : 0x78edff;
    for (unsigned side = 0; side < 6; ++side) {
        double angle = phase + full_turn * side / 6;
        double next = angle + full_turn / 6;
        Position mid = offset_position(center, 2.45f*(float)cos(angle), 2.45f*(float)sin(angle), 1.8f);
        Position neighbor = offset_position(center, 2.45f*(float)cos(next), 2.45f*(float)sin(next), 1.8f);
        beam(mid, neighbor, edge, 0.29f, shape_ms);
        beam(mid, offset_position(center, 0, 0, 4.85f), 0xbaeeff, 0.29f, shape_ms);
        beam(mid, offset_position(center, 0.78f*(float)cos(angle), 0.78f*(float)sin(angle), 0.15f),
             edge, 0.28f, shape_ms);
    }
    voxel(offset_position(center, 0, 0, 4.85f), 0xe6fcff, 0.56f, shape_ms);
}
