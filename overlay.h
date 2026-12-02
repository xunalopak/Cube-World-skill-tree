typedef struct { int x, y; } SkillIcon;
static const SkillIcon subclass_icons[4][2] = {
    {{0, 0}, {1, 0}}, {{2, 0}, {3, 0}}, {{0, 1}, {1, 1}}, {{2, 1}, {3, 1}}
};
static const SkillIcon spell_icons[4][2] = {
    {{0, 2}, {1, 2}}, {{2, 2}, {3, 2}}, {{0, 3}, {1, 3}}, {{2, 3}, {3, 3}}
};
static HBITMAP skill_atlas;
static WNDPROC previous_window_proc;
static unsigned swallowed_mouse_buttons;

static IDirect3D9 *(WINAPI *game_create_d3d)(UINT);
static HRESULT (WINAPI *game_create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                           D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT (WINAPI *game_end_scene)(IDirect3DDevice9 *);

/* Keep panel clicks out of combat input and hide the native skills menu key. */
static LRESULT CALLBACK skill_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    WNDPROC previous = previous_window_proc;
    if ((message == WM_KEYDOWN || message == WM_KEYUP || message == WM_SYSKEYDOWN ||
         message == WM_SYSKEYUP || message == WM_CHAR || message == WM_SYSCHAR) &&
        (wparam == 'X' || wparam == 'x')) return 0;
    const BOOL panel_open = InterlockedCompareExchange(&panel_input_open, 0, 0);
    const BOOL down = message >= WM_LBUTTONDOWN && message <= WM_MBUTTONDBLCLK ?
                      message == WM_LBUTTONDOWN || message == WM_RBUTTONDOWN || message == WM_MBUTTONDOWN ||
                      message == WM_LBUTTONDBLCLK || message == WM_RBUTTONDBLCLK || message == WM_MBUTTONDBLCLK :
                      message == WM_XBUTTONDOWN || message == WM_XBUTTONDBLCLK;
    const BOOL up = message == WM_LBUTTONUP || message == WM_RBUTTONUP || message == WM_MBUTTONUP ||
                    message == WM_XBUTTONUP;
    unsigned button = message >= WM_LBUTTONDOWN && message <= WM_LBUTTONDBLCLK ? 1u :
                      message >= WM_RBUTTONDOWN && message <= WM_RBUTTONDBLCLK ? 2u :
                      message >= WM_MBUTTONDOWN && message <= WM_MBUTTONDBLCLK ? 4u :
                      message >= WM_XBUTTONDOWN && message <= WM_XBUTTONDBLCLK ?
                          (HIWORD(wparam) == XBUTTON1 ? 8u : 16u) : 0u;
    if (panel_open && message == WM_MOUSEMOVE) return 0;
    if (panel_open && down) {
        if (message == WM_LBUTTONDOWN) {
            RECT client;
            if (GetClientRect(window, &client)) {
                const int scale = InterlockedCompareExchange(&panel_input_scale, 0, 0);
                const int x = (short)LOWORD(lparam), y = (short)HIWORD(lparam);
                const int branch = skill_branch_at(x, y, client.right - client.left, client.bottom - client.top,
                                                   (float)scale / 1000.0f);
                if (branch) InterlockedExchange(&pending_skill_click, branch);
            }
        }
        swallowed_mouse_buttons |= button;
        SetCapture(window);
        return 0;
    } else if (up && (swallowed_mouse_buttons & button)) {
        swallowed_mouse_buttons &= ~button;
        if (!swallowed_mouse_buttons) ReleaseCapture();
        return 0;
    } else if (panel_open && message == WM_MOUSEWHEEL) return 0;
    if (message == WM_CAPTURECHANGED) swallowed_mouse_buttons = 0;
    if (message == WM_NCDESTROY) {
        previous_window_proc = NULL;
        swallowed_mouse_buttons = 0;
    }
    return previous ? CallWindowProcW(previous, window, message, wparam, lparam)
                    : DefWindowProcW(window, message, wparam, lparam);
}

/* Subclass the game window once so modal skill-tree input stays out of gameplay. */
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

/* Load the generated atlas beside the test executable and draw one icon cell. */
static void draw_skill_icon(HDC dc, SkillIcon icon, int x, int y, int size)
{
    if (!skill_atlas) {
        wchar_t path[MAX_PATH];
        DWORD length = GetModuleFileNameW(NULL, path, ELEMENTS(path));
        if (length && length < ELEMENTS(path) - 24) {
            wchar_t *end = wcsrchr(path, L'\\');
            if (end) {
                wcscpy(end + 1, L"assets\\skill-icons-pixel.bmp");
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

static void fill_color(HDC dc, RECT bounds, COLORREF color)
{
    HBRUSH brush = CreateSolidBrush(color);
    if (brush) { FillRect(dc, &bounds, brush); DeleteObject(brush); }
}

/* Add the black edge used by Cube World's pixel-style menu labels. */
static void pixel_line(HDC dc, int x, int y, COLORREF color, const wchar_t *text)
{
    int length = (int)wcslen(text);
    SetTextColor(dc, RGB(0, 0, 0));
    TextOutW(dc, x + 1, y + 1, text, length);
    SetTextColor(dc, color);
    TextOutW(dc, x, y, text, length);
}

static void pixel_paragraph(HDC dc, RECT bounds, COLORREF color, const wchar_t *text)
{
    RECT shadow = bounds;
    OffsetRect(&shadow, 1, 1);
    SetTextColor(dc, RGB(0, 0, 0));
    DrawTextW(dc, text, -1, &shadow, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &bounds, DT_LEFT | DT_WORDBREAK | DT_NOPREFIX);
}

static void pixel_centered(HDC dc, RECT bounds, COLORREF color, const wchar_t *text, UINT flags)
{
    RECT shadow = bounds;
    OffsetRect(&shadow, 1, 1);
    SetTextColor(dc, RGB(0, 0, 0));
    DrawTextW(dc, text, -1, &shadow, flags);
    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &bounds, flags);
}

static void draw_node(HDC dc, SkillIcon icon, int x, int y, int size, BOOL selected, BOOL locked)
{
    RECT frame = {x - 3, y - 3, x + size + 3, y + size + 3};
    fill_color(dc, frame, RGB(0, 0, 0));
    RECT edge = {x - 2, y - 2, x + size + 2, y + size + 2};
    fill_color(dc, edge, selected ? RGB(40, 67, 255) : locked ? RGB(115, 115, 115) : RGB(220, 224, 220));
    draw_skill_icon(dc, icon, x, y, size);
}

/* Reuse the native X menu proportions, frame colors, and pixel-like labels. */
static int paint_skill_tree(HDC dc, DWORD now)
{
    static const wchar_t *roles[] = {L"", L"WARRIOR", L"RANGER", L"MAGE", L"ROGUE"};
    static const wchar_t *paths[4][2] = {
        {L"VANGUARD", L"BANNER KNIGHT"}, {L"MARKSMAN", L"TRAPPER"},
        {L"STORMCALLER", L"SPELLGUARD"}, {L"SHADOWBLADE", L"SABOTEUR"}
    };
    const COLORREF white = RGB(245, 245, 242), cyan = RGB(64, 226, 255);
    const COLORREF muted = RGB(182, 191, 170), gold = RGB(255, 215, 72);
    RECT outer = {6, 10, 319, 481}, white_edge = {9, 13, 316, 478};
    RECT dark_edge = {12, 16, 313, 475}, body = {15, 19, 310, 472};
    fill_color(dc, outer, RGB(0, 0, 0));
    fill_color(dc, white_edge, RGB(220, 225, 220));
    fill_color(dc, dark_edge, RGB(0, 0, 0));
    fill_color(dc, body, RGB(17, 55, 19));
    pixel_line(dc, 21, 20, white, L"SKILLS");
    pixel_line(dc, 21, 40, cyan, state.branch ? L"ONE PATH SELECTED" : L"CHOOSE A PATH");
    pixel_line(dc, 248, 20, white, L"X CLOSE");
    wchar_t level[48];
    wsprintfW(level, L"%s  LV %d", roles[state.role], state.level);
    pixel_line(dc, 21, 57, muted, level);
    for (int branch = 0; branch < 2; ++branch) {
        const Spell *spell = &spells[state.role - 1][branch];
        const BOOL selected = state.branch == branch + 1;
        const BOOL unlocked = state.level >= 5;
        const int x = branch ? 135 : 63;
        draw_node(dc, subclass_icons[state.role - 1][branch], x, 84, 48, selected, !unlocked);
        RECT path_bounds = {branch ? 122 : 24, 140, branch ? 207 : 115, 164};
        pixel_centered(dc, path_bounds, selected ? gold : white, paths[state.role - 1][branch],
                       DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
        RECT spell_name = {branch ? 122 : 24, 164, branch ? 207 : 115, 184};
        pixel_centered(dc, spell_name, unlocked ? cyan : muted, spell->name,
                       DT_CENTER | DT_WORDBREAK | DT_NOPREFIX);
    }
    fill_color(dc, (RECT){20, 188, 305, 190}, RGB(0, 0, 0));
    pixel_line(dc, 21, 196, white, L"LEVEL 5 SPELL");
    const int selected = state.branch == 2 ? 1 : 0;
    const Spell *spell = &spells[state.role - 1][selected];
    const BOOL unlocked = state.level >= 5;
    draw_node(dc, spell_icons[state.role - 1][selected], 24, 215, 48, state.branch != 0, !unlocked);
    pixel_line(dc, 86, 215, unlocked ? cyan : muted, spell->name);
    RECT effect = {86, 234, 301, 273};
    pixel_paragraph(dc, effect, white, spell->effect);
    pixel_line(dc, 21, 285, white, L"LEVEL 10 UPGRADE");
    draw_node(dc, spell_icons[state.role - 1][selected], 24, 304, 48,
              state.branch != 0 && state.level >= 10, state.level < 10);
    RECT upgrade = {86, 306, 301, 360};
    pixel_paragraph(dc, upgrade, state.level >= 10 ? white : muted, spell->upgrade);
    if (pending(now, state.message_until)) pixel_line(dc, 21, 400, gold, state.message);
    else if (state.online) pixel_line(dc, 21, 400, gold, L"SPELLS WORK IN SOLO PLAY");
    pixel_line(dc, 21, 430, muted, L"CLICK A BRANCH  /  F9 OR F10");
    pixel_line(dc, 21, 450, muted, L"F11 RESET NEAR A TOWN MERCHANT");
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
            wsprintfW(text, L"F7 %s  ·  Cooldown %lu s       X Skill Tree", spell->name,
                      (state.ready_at - now + 999) / 1000);
            line(dc, 12, 8, gray, text);
        } else {
            const wchar_t *prompt = spell->cast == riposte && !pending(now, state.block_until) ?
                                    L"Block an attack" : L"Ready";
            wsprintfW(text, L"F7 %s  ·  %s       X Skill Tree", spell->name, prompt);
            line(dc, 12, 8, white, text);
        }
    } else line(dc, 12, 8, gray, L"X Skill Tree");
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
    HFONT font = bitmap ? CreateFontW(-11, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                      OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                                      DEFAULT_PITCH, L"Arial Black") : NULL;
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
                    row[x] = pixels[y * PANEL_WIDTH + x] |
                             (x >= 6 && x < 319 && y >= 10 && y < 481 ? 0xff000000u : 0);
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
