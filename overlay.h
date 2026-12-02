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
static SkillPanelLayout painted_layout;
static D3DVIEWPORT9 painted_viewport;

static IDirect3D9 *(WINAPI *game_create_d3d)(UINT);
static HRESULT (WINAPI *game_create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                           D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT (WINAPI *game_end_scene)(IDirect3DDevice9 *);

static BOOL client_panel_point(HWND window, SkillPanelLayout layout, D3DVIEWPORT9 view,
                              int x, int y, int *panel_x, int *panel_y)
{
    RECT client;
    if (!GetClientRect(window, &client) || client.right <= 0 || client.bottom <= 0) return FALSE;
    const float view_x = view.X + (float)x * view.Width / client.right;
    const float view_y = view.Y + (float)y * view.Height / client.bottom;
    return skill_panel_point(layout, view_x, view_y, panel_x, panel_y);
}

/* Consume a full click only when it began in the mod pane. Cube handles the rest of the menu. */
static LRESULT CALLBACK skill_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    WNDPROC previous = previous_window_proc;
    if (message >= WM_LBUTTONDOWN && message <= WM_MBUTTONDBLCLK) {
        const unsigned offset = message - WM_LBUTTONDOWN;
        const unsigned button = 1u << (offset / 3);
        if (offset % 3 == 1) {
            if (swallowed_mouse_buttons & button) {
                swallowed_mouse_buttons &= ~button;
                if (!swallowed_mouse_buttons && GetCapture() == window) ReleaseCapture();
                return 0;
            }
        } else if (painted_layout.scale > 0 && native_skill_menu_open(controller())) {
            int x, y;
            if (client_panel_point(window, painted_layout, painted_viewport,
                                   (short)LOWORD(lparam), (short)HIWORD(lparam), &x, &y)) {
                if (message == WM_LBUTTONDOWN) {
                    const int branch = skill_branch_at(x, y);
                    if (branch) InterlockedExchange(&pending_skill_click, branch);
                }
                swallowed_mouse_buttons |= button;
                SetCapture(window);
                return 0;
            }
        }
    }
    if (message == WM_CAPTURECHANGED) swallowed_mouse_buttons = 0;
    if (message == WM_SIZE) painted_layout.scale = 0;
    if (message == WM_NCDESTROY) {
        previous_window_proc = NULL;
        swallowed_mouse_buttons = 0;
    }
    return previous ? CallWindowProcW(previous, window, message, wparam, lparam)
                    : DefWindowProcW(window, message, wparam, lparam);
}

/* Use Cube's window messages for the mod pane while leaving the native menu in control. */
static void attach_skill_window(HWND window)
{
    if (!window || (window == game_window && previous_window_proc)) return;
    if (game_window && previous_window_proc && IsWindow(game_window) &&
        (WNDPROC)GetWindowLongPtrW(game_window, GWLP_WNDPROC) == skill_window_proc)
        SetWindowLongPtrW(game_window, GWLP_WNDPROC, (LONG_PTR)previous_window_proc);
    painted_layout.scale = 0;
    swallowed_mouse_buttons = 0;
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

/* Present both paths beside the playable native skill pane. */
static int paint_skill_tree(HDC dc, DWORD now)
{
    static const wchar_t *roles[] = {L"", L"WARRIOR", L"RANGER", L"MAGE", L"ROGUE"};
    static const wchar_t *paths[4][2] = {
        {L"VANGUARD", L"BANNER KNIGHT"}, {L"MARKSMAN", L"TRAPPER"},
        {L"STORMCALLER", L"SPELLGUARD"}, {L"SHADOWBLADE", L"SABOTEUR"}
    };
    const COLORREF white = RGB(245, 245, 242), cyan = RGB(100, 219, 255);
    const COLORREF muted = RGB(196, 203, 210), gold = RGB(255, 215, 72);
    fill_color(dc, (RECT){PANEL_LEFT, PANEL_TOP, PANEL_RIGHT, PANEL_BOTTOM}, RGB(0, 0, 0));
    fill_color(dc, (RECT){9, 13, 316, 478}, RGB(112, 145, 169));
    fill_color(dc, (RECT){12, 16, 313, 475}, RGB(22, 34, 49));
    pixel_line(dc, 24, 25, white, L"CLASS PATHS");
    pixel_line(dc, 248, 25, muted, L"X CLOSE");
    wchar_t level[48];
    wsprintfW(level, L"%s  LV %d", roles[state.role], state.level);
    pixel_line(dc, 24, 48, cyan, level);
    const UINT centered = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
    for (int branch = 0; branch < 2; ++branch) {
        const Spell *spell = &spells[state.role - 1][branch];
        const BOOL selected = state.branch == branch + 1;
        const BOOL can_choose = state.level >= 5 && !state.branch;
        const BOOL active = selected && state.level >= 5;
        const BOOL upgraded = active && state.level >= 10;
        const int x = PATH_LEFT + PATH_STEP * branch, right = x + PATH_WIDTH;
        const int middle = x + PATH_WIDTH / 2;
        fill_color(dc, (RECT){x, PATH_TOP, right, PATH_BOTTOM},
                   selected ? RGB(64, 77, 89) : RGB(46, 61, 76));
        draw_node(dc, subclass_icons[state.role - 1][branch], middle - 22, 85, 44, selected, !active && !can_choose);
        pixel_centered(dc, (RECT){x + 4, 137, right - 4, 156}, selected ? gold : white,
                       paths[state.role - 1][branch], centered);
        pixel_centered(dc, (RECT){x + 4, 156, right - 4, 175}, active ? gold : can_choose ? cyan : muted,
                       active ? L"SELECTED" : can_choose ? L"CHOOSE PATH" :
                       state.level < 5 ? L"LOCKED UNTIL LV 5" : L"RESET TO SWITCH", centered);

        fill_color(dc, (RECT){middle - 1, 174, middle + 1, 180}, active ? gold : muted);
        pixel_centered(dc, (RECT){x + 4, 183, right - 4, 200}, active ? cyan : muted,
                       L"LEVEL 5 SPELL", centered);
        draw_node(dc, spell_icons[state.role - 1][branch], middle - 22, 202, 44, active, !active);
        pixel_centered(dc, (RECT){x + 4, 253, right - 4, 278}, active ? cyan : white, spell->name, centered);
        pixel_paragraph(dc, (RECT){x + 8, 278, right - 8, 328}, white, spell->effect);

        fill_color(dc, (RECT){x + 8, 327, right - 8, 328}, RGB(104, 120, 139));
        pixel_centered(dc, (RECT){x + 4, 336, right - 4, 352}, upgraded ? gold : muted,
                       upgraded ? L"UPGRADE ACTIVE" : L"LEVEL 10 UPGRADE", centered);
        pixel_paragraph(dc, (RECT){x + 8, 354, right - 8, PATH_BOTTOM}, upgraded ? white : muted, spell->upgrade);
    }
    if (pending(now, state.message_until)) pixel_line(dc, 24, 407, gold, state.message);
    else if (state.online) pixel_line(dc, 24, 407, gold, L"MOD SPELLS ARE AVAILABLE IN SOLO PLAY");
    pixel_line(dc, 24, 430, muted, L"F9 / F10 CHOOSE      F7 CAST IN SOLO");
    pixel_line(dc, 24, 451, muted, L"F11 RESET NEAR A TOWN MERCHANT");
    return PANEL_HEIGHT;
}

/* The composited pane covers Cube's software cursor, so draw a pointer over this pane. */
static void paint_panel_cursor(HDC dc, SkillPanelLayout layout, D3DVIEWPORT9 view)
{
    POINT cursor;
    int x, y;
    if (!game_window || GetAncestor(GetForegroundWindow(), GA_ROOT) != GetAncestor(game_window, GA_ROOT) ||
        !GetCursorPos(&cursor) || !ScreenToClient(game_window, &cursor) ||
        !client_panel_point(game_window, layout, view, cursor.x, cursor.y, &x, &y)) return;

    const int saved = SaveDC(dc);
    if (!saved) return;
    IntersectClipRect(dc, PANEL_LEFT, PANEL_TOP, PANEL_RIGHT, PANEL_BOTTOM);
    SelectObject(dc, GetStockObject(BLACK_PEN));
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    const POINT arrow[] = {{x, y}, {x + 12, y + 11}, {x + 7, y + 11}, {x + 10, y + 17},
                           {x + 7, y + 19}, {x + 4, y + 13}, {x, y + 17}};
    Polygon(dc, arrow, ELEMENTS(arrow));
    RestoreDC(dc, saved);
}

static const wchar_t *spell_status(DWORD now, wchar_t *text)
{
    if (pending(now, state.message_until)) return state.message;
    if (pending(now, combat.banner_until)) return L"Banner active";
    if (pending(now, combat.trap_until)) return L"Root Trap placed";
    if (pending(now, combat.shields[0].until) || pending(now, combat.shields[1].until))
        return L"Protective Prism active";
    if (state.branch && pending(now, state.ready_at)) {
        wsprintfW(text, L"%s: %lu s", current_spell()->name, (state.ready_at - now + 999) / 1000);
        return text;
    }
    return NULL;
}

/* Rasterize the game overlay and draw it while restoring Direct3D state. */
static void render_panel(IDirect3DDevice9 *device)
{
    static BOOL panel_reported;
    BYTE *gc = controller();
    painted_layout.scale = 0;
    if (!state.player || !gc || state.world != gc + 0x2e4 ||
        state.player != FIELD(void *, state.world, 0xb8)) return;
    const BOOL skills_open = native_skill_menu_open(gc);
    if (!skills_open) panel_reported = FALSE;
    const DWORD now = GetTickCount();
    wchar_t status_text[150];
    const wchar_t *status = skills_open ? NULL : spell_status(now, status_text);
    if (!skills_open && !status) return;
    D3DVIEWPORT9 viewport;
    if (FAILED(IDirect3DDevice9_GetViewport(device, &viewport)) || viewport.Width < 360 || viewport.Height < 290)
        return;
    SkillPanelLayout layout = skill_panel_layout((float)viewport.Width, (float)viewport.Height);
    layout.x += viewport.X;
    layout.y += viewport.Y;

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
    const int height = skills_open ? paint_skill_tree(dc, now) : 32;
    if (skills_open) paint_panel_cursor(dc, layout, viewport);
    else line(dc, 12, 8, RGB(255, 202, 114), status);
    GdiFlush();

    IDirect3DTexture9 *texture = NULL;
    if (SUCCEEDED(IDirect3DDevice9_CreateTexture(device, PANEL_WIDTH, PANEL_HEIGHT, 1, D3DUSAGE_DYNAMIC,
                                                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, NULL))) {
        D3DLOCKED_RECT lock;
        if (SUCCEEDED(IDirect3DTexture9_LockRect(texture, 0, &lock, NULL, D3DLOCK_DISCARD))) {
            for (int y = 0; y < height; ++y) {
                uint32_t *row = (uint32_t *)((BYTE *)lock.pBits + y * lock.Pitch);
                for (int x = 0; x < PANEL_WIDTH; ++x) {
                    const BOOL opaque = !skills_open ||
                        (x >= PANEL_LEFT && x < PANEL_RIGHT && y >= PANEL_TOP && y < PANEL_BOTTOM);
                    row[x] = (pixels[y * PANEL_WIDTH + x] & 0x00ffffffu) |
                             (opaque ? (skills_open ? 0xff000000u : 0xe8000000u) : 0);
                }
            }
            IDirect3DTexture9_UnlockRect(texture, 0);
            IDirect3DStateBlock9 *restore = NULL;
            if (SUCCEEDED(IDirect3DDevice9_CreateStateBlock(device, D3DSBT_ALL, &restore))) {
                const float scale = skills_open ? layout.scale : 1.0f;
                float width = PANEL_WIDTH * scale;
                float draw_height = height * scale;
                float x = skills_open ? layout.x : viewport.X + viewport.Width - width - 16;
                float y = skills_open ? layout.y : viewport.Y + viewport.Height - draw_height - 24;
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
                if (skills_open && SUCCEEDED(drawn)) {
                    painted_layout = layout;
                    painted_viewport = viewport;
                    if (!panel_reported) {
                        log_progress("native menu and class paths drawn");
                        panel_reported = TRUE;
                    }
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
