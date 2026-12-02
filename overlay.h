typedef struct { int x, y; } SkillIcon;
static const SkillIcon class_icons[] = {{0, 0}, {2, 0}, {0, 1}, {2, 1}};
static const SkillIcon subclass_icons[4][2] = {
    {{0, 0}, {1, 0}}, {{2, 0}, {3, 0}}, {{0, 1}, {1, 1}}, {{2, 1}, {3, 1}}
};
static const SkillIcon spell_icons[4][2] = {
    {{0, 2}, {0, 3}}, {{1, 2}, {1, 3}}, {{2, 2}, {2, 3}}, {{3, 2}, {3, 3}}
};
static HBITMAP skill_atlas;
static WNDPROC previous_window_proc;
static BOOL swallow_left_up;

static IDirect3D9 *(WINAPI *game_create_d3d)(UINT);
static HRESULT (WINAPI *game_create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                           D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT (WINAPI *game_end_scene)(IDirect3DDevice9 *);

/* Consume clicks on skill cards before the game interprets them as attacks. */
static LRESULT CALLBACK skill_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    WNDPROC previous = previous_window_proc;
    if (message == WM_LBUTTONDOWN && InterlockedCompareExchange(&panel_input_open, 0, 0)) {
        RECT client;
        if (GetClientRect(window, &client)) {
            int scale = InterlockedCompareExchange(&panel_input_scale, 0, 0);
            int branch = skill_branch_at((short)LOWORD(lparam), (short)HIWORD(lparam),
                                         client.right - client.left, client.bottom - client.top,
                                         (float)scale / 1000.0f);
            if (branch) {
                InterlockedExchange(&pending_skill_click, branch);
                swallow_left_up = TRUE;
                return 0;
            }
        }
    } else if (message == WM_LBUTTONUP && swallow_left_up) {
        swallow_left_up = FALSE;
        return 0;
    }
    if (message == WM_NCDESTROY) {
        previous_window_proc = NULL;
        swallow_left_up = FALSE;
    }
    return previous ? CallWindowProcW(previous, window, message, wparam, lparam)
                    : DefWindowProcW(window, message, wparam, lparam);
}

/* Subclass the game window once so skill-card clicks do not reach combat input. */
static void attach_skill_window(HWND window)
{
    if (!window || (window == game_window && previous_window_proc)) return;
    if (game_window && previous_window_proc && IsWindow(game_window) &&
        (WNDPROC)GetWindowLongPtrW(game_window, GWLP_WNDPROC) == skill_window_proc)
        SetWindowLongPtrW(game_window, GWLP_WNDPROC, (LONG_PTR)previous_window_proc);
    game_window = window;
    previous_window_proc = NULL;
    SetLastError(0);
    WNDPROC original = (WNDPROC)SetWindowLongPtrW(window, GWLP_WNDPROC, (LONG_PTR)skill_window_proc);
    if (original || !GetLastError()) previous_window_proc = original;
}

/* Replace a Direct3D vtable entry while preserving its original pointer. */
static BOOL replace_pointer(void **address, void *replacement, void **original)
{
    DWORD previous;
    if (*address == replacement || !*address ||
        !VirtualProtect(address, sizeof(*address), PAGE_READWRITE, &previous)) return FALSE;
    *original = *address;
    InterlockedExchangePointer((void *volatile *)address, replacement);
    VirtualProtect(address, sizeof(*address), previous, &previous);
    return TRUE;
}

/* Draw one line of Unicode interface text into the panel bitmap. */
static void line(HDC dc, int left, int top, COLORREF color, const wchar_t *text)
{
    SetTextColor(dc, color);
    TextOutW(dc, left, top, text, (int)wcslen(text));
}

/* Wrap descriptions inside their card column so long upgrades stay readable. */
static void paragraph(HDC dc, RECT bounds, COLORREF color, const wchar_t *text)
{
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &bounds, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
}

/* Load the generated atlas beside the test executable and draw one icon cell. */
static void draw_skill_icon(HDC dc, SkillIcon icon, int x, int y, int size)
{
    if (!skill_atlas) {
        wchar_t path[MAX_PATH];
        DWORD length = GetModuleFileNameW(NULL, path, ELEMENTS(path));
        if (length && length < ELEMENTS(path) - 24) {
            wchar_t *end = wcsrchr(path, L'\\');
            if (end) {
                wcscpy(end + 1, L"assets\\skill-icons-v2.bmp");
                skill_atlas = (HBITMAP)LoadImageW(NULL, path, IMAGE_BITMAP, 0, 0,
                                                  LR_LOADFROMFILE | LR_CREATEDIBSECTION);
            }
        }
    }
    if (!skill_atlas) return;
    HDC source = CreateCompatibleDC(dc);
    if (!source) return;
    HGDIOBJ previous = SelectObject(source, skill_atlas);
    StretchBlt(dc, x, y, size, size, source, icon.x * 256, icon.y * 256, 256, 256, SRCCOPY);
    SelectObject(source, previous);
    DeleteDC(source);
}

/* Draw the two connected branch paths, level gates, and unlock states. */
static int paint_skill_tree(HDC dc, DWORD now)
{
    static const wchar_t *roles[] = {L"", L"WARRIOR", L"RANGER", L"MAGE", L"ROGUE"};
    static const wchar_t *paths[4][2] = {
        {L"VANGUARD", L"BANNER KNIGHT"}, {L"MARKSMAN", L"TRAPPER"},
        {L"STORMCALLER", L"SPELLGUARD"}, {L"SHADOWBLADE", L"SABOTEUR"}
    };
    const COLORREF gold = RGB(246, 190, 88), white = RGB(242, 240, 229);
    const COLORREF muted = RGB(160, 169, 180), green = RGB(130, 212, 125);
    wchar_t text[150];
    HBRUSH panel = CreateSolidBrush(RGB(31, 35, 44));
    RECT body = {8, 8, PANEL_WIDTH - 8, PANEL_HEIGHT - 8};
    FillRect(dc, &body, panel);
    DeleteObject(panel);
    HBRUSH header = CreateSolidBrush(RGB(46, 49, 56));
    RECT titlebar = {8, 8, PANEL_WIDTH - 8, 62};
    FillRect(dc, &titlebar, header);
    DeleteObject(header);
    draw_skill_icon(dc, class_icons[state.role - 1], 24, 15, 42);
    wsprintfW(text, L"%s  /  SKILL PATHS", roles[state.role]);
    line(dc, 78, 20, gold, text);
    wsprintfW(text, L"LEVEL %d     %s", state.level,
              state.branch ? L"ONE PATH SELECTED" : L"CHOOSE ONE PATH");
    line(dc, 78, 40, muted, text);
    line(dc, 706, 27, muted, L"F8  CLOSE");
    line(dc, 30, 82, muted, L"REQUIREMENT");
    line(dc, 225, 82, muted, L"ACTIVE SKILL");
    line(dc, 612, 82, muted, L"LEVEL 10 UPGRADE");
    line(dc, 767, 82, muted, L"STATE");
    for (int branch = 0; branch < 2; ++branch) {
        const int row = 105 + branch * 158;
        const Spell *spell = &spells[state.role - 1][branch];
        const BOOL selected = state.branch == branch + 1;
        const BOOL unlocked = state.level >= 5;
        const COLORREF accent = selected ? gold : unlocked ? green : muted;
        HBRUSH card = CreateSolidBrush(selected ? RGB(62, 54, 39) : RGB(39, 43, 52));
        RECT card_rect = {20, row, PANEL_WIDTH - 20, row + 143};
        FillRect(dc, &card_rect, card);
        DeleteObject(card);
        Rectangle(dc, 21, row + 1, PANEL_WIDTH - 21, row + 142);
        line(dc, 34, row + 25, accent, paths[state.role - 1][branch]);
        line(dc, 32, row + 21, unlocked ? green : muted, L"LEVEL 5");
        line(dc, 29, row + 42, selected ? gold : white, paths[state.role - 1][branch]);
        draw_skill_icon(dc, subclass_icons[state.role - 1][branch], 35, row + 67, 60);
        draw_skill_icon(dc, spell_icons[state.role - 1][branch], 137, row + 31, 78);
        line(dc, 225, row + 22, selected ? gold : white, spell->name);
        RECT effect = {225, row + 46, 479, row + 99};
        paragraph(dc, effect, muted, spell->effect);
        line(dc, 225, row + 111, muted, L"ACTIVE  /  F7 TO CAST");
        MoveToEx(dc, 493, row + 72, NULL);
        LineTo(dc, 585, row + 72);
        Ellipse(dc, 579, row + 66, 591, row + 78);
        line(dc, 599, row + 56, state.level >= 10 && selected ? green : muted,
             selected && state.level >= 10 ? L"UNLOCKED" : L"LEVEL 10");
        RECT upgrade = {599, row + 81, 756, row + 133};
        paragraph(dc, upgrade, muted, spell->upgrade);
        line(dc, 771, row + 62, selected ? gold : unlocked ? green : muted,
             selected ? L"SELECTED" : !unlocked ? L"LOCKED" :
             state.branch ? L"RESET IN TOWN" : L"AVAILABLE");
        if (unlocked && !state.branch) line(dc, 771, row + 83, muted, branch ? L"F10" : L"F9");
    }
    if (pending(now, state.message_until)) line(dc, 32, 428, gold, state.message);
    else if (state.online) line(dc, 32, 428, gold, L"Active skills are available in solo play.");
    line(dc, 32, 451, muted, L"Click a path or press F9 / F10     ·     F11 resets near a town merchant");
    return PANEL_HEIGHT;
}

static int paint_panel(HDC dc, DWORD now)
{
    const COLORREF amber = RGB(255, 202, 114);
    const COLORREF white = RGB(242, 240, 233);
    const COLORREF gray = RGB(174, 180, 191);
    wchar_t text[150];
    if (state.open) {
        return paint_skill_tree(dc, now);
    }

    if (state.branch >= 1 && state.branch <= 2 && state.level >= 5) {
        const Spell *spell = current_spell();
        if (pending(now, state.ready_at)) {
            wsprintfW(text, L"F7 %s  ·  Cooldown %lu s       F8 Skill Tree", spell->name,
                      (state.ready_at - now + 999) / 1000);
            line(dc, 12, 8, gray, text);
        } else {
            const wchar_t *prompt = spell->cast == riposte && !pending(now, state.block_until) ?
                                    L"Block an attack" : L"Ready";
            wsprintfW(text, L"F7 %s  ·  %s       F8 Skill Tree", spell->name, prompt);
            line(dc, 12, 8, white, text);
        }
    } else line(dc, 12, 8, gray, L"F8 Skill Tree");
    if (pending(now, state.message_until)) line(dc, 12, 29, amber, state.message);
    else if (pending(now, combat.banner_until)) line(dc, 12, 29, amber, L"Banner active");
    else if (pending(now, combat.trap_until)) line(dc, 12, 29, amber, L"Root Trap placed");
    else if (pending(now, combat.shields[0].until) || pending(now, combat.shields[1].until))
        line(dc, 12, 29, amber, L"Protective Prism active");
    else return 38;
    return 56;
}

/* Rasterize the game overlay and draw it while restoring Direct3D state. */
static void render_panel(IDirect3DDevice9 *device)
{
    static BOOL panel_reported;
    BYTE *gc = controller();
    if (!state.player || !gc || state.world != gc + 0x2e4 ||
        state.player != FIELD(void *, state.world, 0xb8)) return;
    if (!state.open) panel_reported = FALSE;
    D3DVIEWPORT9 viewport;
    if (FAILED(IDirect3DDevice9_GetViewport(device, &viewport)) || viewport.Width < 360 || viewport.Height < 290)
        return;
    const float width_scale = (float)viewport.Width / PANEL_WIDTH;
    const float height_scale = (float)viewport.Height / PANEL_HEIGHT;
    skill_panel_scale = width_scale < height_scale ? width_scale : height_scale;
    if (skill_panel_scale > 1.0f) skill_panel_scale = 1.0f;
    InterlockedExchange(&panel_input_scale, (LONG)(skill_panel_scale * 1000.0f));

    BITMAPINFO bitmap_info = {0};
    bitmap_info.bmiHeader.biSize = sizeof(bitmap_info.bmiHeader);
    bitmap_info.bmiHeader.biWidth = PANEL_WIDTH;
    bitmap_info.bmiHeader.biHeight = -PANEL_HEIGHT;
    bitmap_info.bmiHeader.biPlanes = 1;
    bitmap_info.bmiHeader.biBitCount = 32;
    bitmap_info.bmiHeader.biCompression = BI_RGB;

    HDC dc = CreateCompatibleDC(NULL);
    uint32_t *pixels = NULL;
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &bitmap_info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0) : NULL;
    HFONT font = bitmap ? CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
                                      DEFAULT_PITCH, L"Segoe UI") : NULL;
    if (!font) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return;
    }
    HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    HGDIOBJ old_font = SelectObject(dc, font);
    RECT rect = {0, 0, PANEL_WIDTH, PANEL_HEIGHT};
    HBRUSH background = CreateSolidBrush(RGB(23, 26, 34));
    if (background) { FillRect(dc, &rect, background); DeleteObject(background); }
    SetBkMode(dc, TRANSPARENT);
    int height = paint_panel(dc, GetTickCount());
    GdiFlush();

    IDirect3DTexture9 *texture = NULL;
    if (SUCCEEDED(IDirect3DDevice9_CreateTexture(device, PANEL_WIDTH, PANEL_HEIGHT, 1, D3DUSAGE_DYNAMIC,
                                                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, NULL))) {
        D3DLOCKED_RECT lock;
        if (SUCCEEDED(IDirect3DTexture9_LockRect(texture, 0, &lock, NULL, D3DLOCK_DISCARD))) {
            for (int y = 0; y < height; ++y) {
                uint32_t *row = (uint32_t *)((BYTE *)lock.pBits + y * lock.Pitch);
                for (int x = 0; x < PANEL_WIDTH; ++x)
                    row[x] = pixels[y * PANEL_WIDTH + x] | 0xeb000000u;
            }
            IDirect3DTexture9_UnlockRect(texture, 0);
            IDirect3DStateBlock9 *restore = NULL;
            if (SUCCEEDED(IDirect3DDevice9_CreateStateBlock(device, D3DSBT_ALL, &restore))) {
                float width = PANEL_WIDTH * skill_panel_scale;
                float draw_height = height * skill_panel_scale;
                float x = (float)viewport.X + ((float)viewport.Width - width) * 0.5f;
                float y = (float)viewport.Y + ((float)viewport.Height - draw_height) * 0.5f;
                float v = (float)height / PANEL_HEIGHT;
                struct { float x, y, z, rhw, u, v; } quad[] = {
                    {x, y, 0, 1, 0, 0}, {x + width, y, 0, 1, 1, 0},
                    {x, y + draw_height, 0, 1, 0, v},
                    {x + width, y + draw_height, 0, 1, 1, v},
                };
                IDirect3DDevice9_SetVertexShader(device, NULL);
                IDirect3DDevice9_SetPixelShader(device, NULL);
                IDirect3DDevice9_SetFVF(device, D3DFVF_XYZRHW | D3DFVF_TEX1);
                IDirect3DDevice9_SetRenderState(device, D3DRS_ZENABLE, FALSE);
                IDirect3DDevice9_SetRenderState(device, D3DRS_ZWRITEENABLE, FALSE);
                IDirect3DDevice9_SetRenderState(device, D3DRS_CULLMODE, D3DCULL_NONE);
                IDirect3DDevice9_SetRenderState(device, D3DRS_SCISSORTESTENABLE, FALSE);
                IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHATESTENABLE, FALSE);
                IDirect3DDevice9_SetRenderState(device, D3DRS_ALPHABLENDENABLE, TRUE);
                IDirect3DDevice9_SetRenderState(device, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
                IDirect3DDevice9_SetRenderState(device, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
                IDirect3DDevice9_SetTexture(device, 0, (IDirect3DBaseTexture9 *)texture);
                IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
                IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
                IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
                IDirect3DDevice9_SetTextureStageState(device, 0, D3DTSS_ALPHAARG1, D3DTA_TEXTURE);
                IDirect3DDevice9_SetTextureStageState(device, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
                HRESULT drawn = IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
                if (state.open && !panel_reported && SUCCEEDED(drawn)) {
                    log_progress("menu drawn");
                    panel_reported = TRUE;
                }
                IDirect3DStateBlock9_Apply(restore);
                IDirect3DStateBlock9_Release(restore);
            }
        }
        IDirect3DTexture9_Release(texture);
    }
    SelectObject(dc, old_font);
    SelectObject(dc, old_bitmap);
    DeleteObject(font);
    DeleteObject(bitmap);
    DeleteDC(dc);
}

static HRESULT WINAPI end_scene(IDirect3DDevice9 *device)
{
    render_panel(device);
    return game_end_scene(device);
}

static HRESULT WINAPI create_device(IDirect3D9 *d3d, UINT adapter, D3DDEVTYPE type, HWND window, DWORD flags,
                                     D3DPRESENT_PARAMETERS *parameters, IDirect3DDevice9 **device)
{
    HRESULT result = game_create_device(d3d, adapter, type, window, flags, parameters, device);
    if (SUCCEEDED(result) && device && *device) {
        attach_skill_window(window ? window : parameters->hDeviceWindow);
        void **table = *(void ***)*device;
        replace_pointer(table + 42, end_scene, (void **)&game_end_scene);
    }
    return result;
}

static IDirect3D9 *WINAPI create_d3d(UINT version)
{
    IDirect3D9 *result = game_create_d3d(version);
    if (result) {
        void **table = *(void ***)result;
        replace_pointer(table + 16, create_device, (void **)&game_create_device);
    }
    return result;
}
