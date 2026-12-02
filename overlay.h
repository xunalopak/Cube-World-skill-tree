typedef struct { int x, y; } SkillIcon;
static const SkillIcon subclass_icons[4][2] = {
    {{0, 0}, {1, 0}}, {{2, 0}, {3, 0}}, {{0, 1}, {1, 1}}, {{2, 1}, {3, 1}}
};
static HBITMAP skill_atlas;
static WNDPROC previous_window_proc;
static unsigned swallowed_mouse_buttons;
static BOOL swallowed_cast_key;
static int spell_scroll;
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

static const Spell *spell_at_point(int x, int y)
{
    const int row = skill_spell_row_at(x, y);
    return row < 0 ? NULL : class_spell_at(state.role, skill_column_at(x), spell_scroll + row);
}

/* Consume a full click only when it began in the mod pane. Cube handles the rest of the menu. */
static LRESULT CALLBACK skill_window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam)
{
    WNDPROC previous = previous_window_proc;
    if (wparam == '4' && message == WM_KEYDOWN) {
        if (!(lparam & (1L << 30)) && !(GetKeyState(VK_CONTROL) & 0x8000) && mod_owns_cast_key()) {
            swallowed_cast_key = TRUE;
            InterlockedExchange(&pending_cast, 1);
        }
        if (swallowed_cast_key) return 0;
    }
    if (wparam == '4' && message == WM_KEYUP && swallowed_cast_key) {
        swallowed_cast_key = FALSE;
        return 0;
    }
    if (message == WM_KILLFOCUS) {
        swallowed_cast_key = FALSE;
        InterlockedExchange(&pending_cast, 0);
    }
    if (message == WM_MOUSEWHEEL && skill_book_tab == SKILL_TAB_PATHS &&
        painted_layout.scale > 0 && native_skill_menu_open(controller())) {
        POINT cursor = {(short)LOWORD(lparam), (short)HIWORD(lparam)};
        int x, y;
        if (ScreenToClient(window, &cursor) &&
            client_panel_point(window, painted_layout, painted_viewport, cursor.x, cursor.y, &x, &y)) {
            const int delta = (short)HIWORD(wparam);
            spell_scroll = skill_scroll(spell_scroll, delta > 0 ? -1 : delta < 0 ? 1 : 0,
                                        class_spell_rows(state.role));
            return 0;
        }
    }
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
                    const SkillTab tab = skill_tab_at(x, y);
                    if (tab != SKILL_TAB_NONE && tab != skill_book_tab) {
                        skill_book_tab = tab;
                        painted_layout.scale = 0;
                        log_progress(tab == SKILL_TAB_BASE ? "base skills tab selected" : "class paths tab selected");
                    } else if (skill_book_tab == SKILL_TAB_PATHS) {
                        const int branch = skill_branch_at(x, y);
                        const Spell *spell = spell_at_point(x, y);
                        if (spell || branch)
                            InterlockedExchange(&pending_skill_click, spell ? (LONG)spell->id : -branch);
                    }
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
        swallowed_cast_key = FALSE;
        skill_book_tab = SKILL_TAB_BASE;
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
    swallowed_cast_key = FALSE;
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

static const wchar_t *path_name(int branch)
{
    static const wchar_t *paths[4][2] = {
        {L"VANGUARD", L"BANNER KNIGHT"}, {L"MARKSMAN", L"TRAPPER"},
        {L"STORMCALLER", L"SPELLGUARD"}, {L"SHADOWBLADE", L"SABOTEUR"}
    };
    return paths[state.role - 1][branch - 1];
}

static void paint_skill_tabs(HDC dc, SkillTab active, POINT hover, int bottom)
{
    fill_color(dc, (RECT){PANEL_LEFT, PANEL_TOP, PANEL_RIGHT, bottom}, RGB(0, 0, 0));
    fill_color(dc, (RECT){9, 13, 316, bottom - 3}, RGB(112, 145, 169));
    fill_color(dc, (RECT){12, 16, 313, bottom - 6}, RGB(22, 34, 49));
    const SkillTab hovered = skill_tab_at(hover.x, hover.y);
    for (SkillTab tab = SKILL_TAB_BASE; tab <= SKILL_TAB_PATHS; ++tab) {
        const int x = TAB_X + TAB_STEP * (tab - SKILL_TAB_BASE);
        const int right = x + TAB_WIDTH;
        fill_color(dc, (RECT){x, TAB_TOP, right, TAB_BOTTOM},
                   tab == active || tab == hovered ? RGB(64, 77, 89) : RGB(46, 61, 76));
        if (tab == active) fill_color(dc, (RECT){x, TAB_BOTTOM - 2, right, TAB_BOTTOM}, RGB(255, 215, 72));
        pixel_centered(dc, (RECT){x, TAB_TOP, right, TAB_BOTTOM - 2},
                       tab == active ? RGB(255, 215, 72) : RGB(245, 245, 242),
                       tab == SKILL_TAB_BASE ? L"BASE SKILLS" : L"CLASS PATHS",
                       DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }
}

/* The matching grid coordinates are also used for mouse selection and tooltips. */
static void paint_skill_tree(HDC dc, DWORD now, POINT hover, int rows)
{
    static const wchar_t *roles[] = {L"", L"WARRIOR", L"RANGER", L"MAGE", L"ROGUE"};
    const COLORREF white = RGB(245, 245, 242), cyan = RGB(100, 219, 255);
    const COLORREF muted = RGB(196, 203, 210), gold = RGB(255, 215, 72);
    const Spell *equipped = current_spell();
    const Spell *hovered = spell_at_point(hover.x, hover.y);
    const int hovered_path = skill_branch_at(hover.x, hover.y);
    wchar_t level[48];
    wsprintfW(level, L"%s  LV %d", roles[state.role], state.level);
    pixel_line(dc, 22, 48, cyan, level);
    if (rows > SPELL_VISIBLE_ROWS) {
        wchar_t page[32];
        wsprintfW(page, L"%d / %d", spell_scroll + 1, rows);
        pixel_line(dc, 248, 48, muted, page);
    }
    if (pending(now, state.message_until))
        pixel_paragraph(dc, (RECT){22, 61, 305, 77}, gold, state.message);
    const UINT centered = DT_CENTER | DT_WORDBREAK | DT_NOPREFIX;
    for (int branch = 1; branch <= 2; ++branch) {
        const BOOL selected = state.branch == branch;
        const int x = PATH_LEFT + PATH_STEP * (branch - 1);
        const int right = x + PATH_WIDTH, middle = x + PATH_WIDTH / 2;
        const Spell *first = class_spell_at(state.role, branch, 0);
        fill_color(dc, (RECT){x, PATH_TOP, right, PATH_BOTTOM},
                   selected || hovered_path == branch ? RGB(64, 77, 89) : RGB(46, 61, 76));
        draw_node(dc, subclass_icons[state.role - 1][branch - 1], middle - 15, 85, 30, selected,
                  !first || (!selected && (state.branch || state.level < first->unlock_level)));
        pixel_centered(dc, (RECT){x + 3, 120, right - 3, 137}, selected ? gold : white,
                       path_name(branch), centered);
        for (int row = 0; row < SPELL_VISIBLE_ROWS; ++row) {
            const Spell *spell = class_spell_at(state.role, branch, spell_scroll + row);
            if (!spell) break;
            const int y = SPELL_TOP + row * SPELL_ROW_HEIGHT;
            const BOOL locked = state.level < spell->unlock_level || (state.branch && !selected);
            const BOOL active = !locked && spell == equipped;
            fill_color(dc, (RECT){middle - 1, y - (row ? 5 : 17), middle + 1, y}, selected ? gold : muted);
            fill_color(dc, (RECT){x, y, right, y + SPELL_ROW_HEIGHT - 5},
                       active || hovered == spell ? RGB(64, 77, 89) : RGB(46, 61, 76));
            draw_node(dc, (SkillIcon){spell->icon_x, spell->icon_y}, x + 7, y + 9, 29, active, locked);
            pixel_paragraph(dc, (RECT){x + 45, y + 4, right - 4, y + 31}, active ? cyan : white, spell->name);
            wchar_t label[24];
            if (active) wcscpy(label, L"SLOT 4");
            else wsprintfW(label, L"LEVEL %d", spell->unlock_level);
            pixel_line(dc, x + 45, y + 32, active ? gold : muted, label);
        }
    }
}

static BOOL panel_cursor(SkillPanelLayout layout, D3DVIEWPORT9 view, POINT *local)
{
    POINT cursor;
    int x, y;
    if (!game_window || GetAncestor(GetForegroundWindow(), GA_ROOT) != GetAncestor(game_window, GA_ROOT) ||
        !GetCursorPos(&cursor) || !ScreenToClient(game_window, &cursor) ||
        !client_panel_point(game_window, layout, view, cursor.x, cursor.y, &x, &y)) return FALSE;
    *local = (POINT){x, y};
    return TRUE;
}

static int tooltip_paragraph_height(HDC dc, const wchar_t *text, int width)
{
    RECT measure = {0, 0, width, 0};
    return DrawTextW(dc, text, -1, &measure, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
}

/* Keep the tooltip in the pane so it cannot cover native skill controls. */
static void paint_spell_tooltip(HDC dc, POINT cursor, int bottom)
{
    const Spell *spell = spell_at_point(cursor.x, cursor.y);
    const int path = skill_branch_at(cursor.x, cursor.y);
    if (!spell && path) spell = class_spell_at(state.role, path, 0);
    if (!spell) return;

    const wchar_t *action = state.online ? L"Mod spells are available in solo play." :
                            state.level < spell->unlock_level ? L"Locked until the required level." :
                            spell == current_spell() ? L"Press 4 to cast. Ctrl+4 uses the native slot." :
                            state.branch && state.branch != spell->branch ? L"F11 resets the path near a town merchant." :
                            L"Click to equip in slot 4.";
    wchar_t details[64], upgrade[48];
    wsprintfW(details, L"Level %d  /  Cooldown %lu.%lu s", spell->unlock_level,
              spell->cooldown / 1000, (spell->cooldown / 100) % 10);
    wsprintfW(upgrade, L"Level %d upgrade", spell->upgrade_level);
    const int width = 228, inset = 9, inner_width = width - 2 * inset;
    const int effect_height = tooltip_paragraph_height(dc, spell->effect, inner_width);
    const int upgrade_height = tooltip_paragraph_height(dc, spell->upgrade, inner_width);
    const int action_height = tooltip_paragraph_height(dc, action, inner_width);
    const int height = 88 + effect_height + upgrade_height + action_height;
    int left = cursor.x + 14;
    if (left + width > PANEL_RIGHT - 4) left = cursor.x - width - 10;
    if (left < PANEL_LEFT + 4) left = PANEL_LEFT + 4;
    int top = cursor.y + 21;
    if (top + height > bottom - 4) top = cursor.y - height - 8;
    if (top < TAB_BOTTOM + 6) top = TAB_BOTTOM + 6;
    const int right = left + width;
    fill_color(dc, (RECT){left, top, right, top + height}, RGB(6, 9, 14));
    fill_color(dc, (RECT){left + 2, top + 2, right - 2, top + height - 2}, RGB(147, 177, 201));
    fill_color(dc, (RECT){left + 3, top + 3, right - 3, top + height - 3}, RGB(24, 35, 51));
    left += inset;
    pixel_line(dc, left, top + 8, RGB(100, 219, 255), path ? path_name(path) : spell->name);
    pixel_line(dc, left, top + 24, RGB(196, 203, 210), details);
    int y = top + 44;
    pixel_paragraph(dc, (RECT){left, y, right - inset, y + effect_height}, RGB(245, 245, 242), spell->effect);
    y += effect_height + 8;
    pixel_line(dc, left, y, RGB(255, 215, 72), upgrade);
    y += 16;
    pixel_paragraph(dc, (RECT){left, y, right - inset, y + upgrade_height}, RGB(245, 245, 242), spell->upgrade);
    y += upgrade_height + 8;
    pixel_paragraph(dc, (RECT){left, y, right - inset, y + action_height}, RGB(196, 203, 210), action);
}

/* The composited pane covers Cube's software cursor, so draw a pointer over this pane. */
static void paint_panel_cursor(HDC dc, POINT cursor, int bottom)
{
    const int x = cursor.x, y = cursor.y;
    const int saved = SaveDC(dc);
    if (!saved) return;
    IntersectClipRect(dc, PANEL_LEFT, PANEL_TOP, PANEL_RIGHT, bottom);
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
    const Spell *spell = current_spell();
    if (spell && pending(now, state.ready_at)) {
        wsprintfW(text, L"%s: %lu s", spell->name, (state.ready_at - now + 999) / 1000);
        return text;
    }
    return NULL;
}

static SkillPanelLayout skillbook_layout(BYTE *gc, D3DVIEWPORT9 view, int rows, SkillTab tab)
{
    void *widget = FIELD(void *, gc, 0x800908);
    void *object = widget ? FIELD(void *, widget, 0x40) : NULL;
    const int gui_width = FIELD(int, gc, 0x11c), gui_height = FIELD(int, gc, 0x120);
    float x = 16, y = 64, width = PANEL_RIGHT - PANEL_LEFT;
    if (object && gui_width > 0 && gui_height > 0) {
        typedef float (__thiscall *WidgetMeasure)(void *);
        const float scale_x = (float)view.Width / gui_width, scale_y = (float)view.Height / gui_height;
        // The native tooltip code reads this same object's position.
        x = ((WidgetMeasure)AT(0x62f630))(object) * scale_x;
        y = ((WidgetMeasure)AT(0x62f660))(object) * scale_y;
        width = ((WidgetMeasure)AT(0x62f600))(object) * scale_x;
    }
    SkillPanelLayout layout = skill_panel_layout((float)view.Width, (float)view.Height, x, y, width, rows, tab);
    layout.x += view.X;
    layout.y += view.Y;
    return layout;
}

/* Use Cube's own action-button layout and draw inside slot 4's frame. */
static BOOL equipped_icon_bounds(BYTE *gc, D3DVIEWPORT9 view, RECT *bounds)
{
    void **buttons = FIELD(void **, gc, 0x8007fc);
    const uintptr_t end = FIELD(uintptr_t, gc, 0x800800);
    if (!buttons || end - (uintptr_t)buttons != 7 * sizeof(*buttons) || !buttons[5] ||
        !FIELD(void *, buttons[5], 0x3c) || !((WidgetVisible)AT(0x47fa10))(buttons[5])) return FALSE;
    const int width = FIELD(int, gc, 0x11c), height = FIELD(int, gc, 0x120);
    if (width <= 0 || height <= 50) return FALSE;
    int x, y;
    hotbar_icon_position((unsigned)width, (unsigned)height, &x, &y);
    bounds->left = view.X + (int)((float)x * view.Width / width);
    bounds->top = view.Y + (int)((float)y * view.Height / height);
    bounds->right = view.X + (int)((float)(x + HOTBAR_ICON_SIZE) * view.Width / width);
    bounds->bottom = view.Y + (int)((float)(y + HOTBAR_ICON_SIZE) * view.Height / height);
    return bounds->right <= (int)(view.X + view.Width) && bounds->bottom <= (int)(view.Y + view.Height) &&
           bounds->left < bounds->right && bounds->top < bounds->bottom;
}

static HRESULT draw_overlay_quad(IDirect3DDevice9 *device, float x, float y, float width, float height,
                                 RECT source, int surface_width, int surface_height)
{
    const float u0 = (float)source.left / surface_width, u1 = (float)source.right / surface_width;
    const float v0 = (float)source.top / surface_height, v1 = (float)source.bottom / surface_height;
    struct { float x, y, z, rhw, u, v; } quad[] = {
        {x, y, 0, 1, u0, v0}, {x + width, y, 0, 1, u1, v0},
        {x, y + height, 0, 1, u0, v1}, {x + width, y + height, 0, 1, u1, v1},
    };
    return IDirect3DDevice9_DrawPrimitiveUP(device, D3DPT_TRIANGLESTRIP, 2, quad, sizeof(quad[0]));
}

/* Rasterize the game overlay and draw it while restoring Direct3D state. */
static void render_panel(IDirect3DDevice9 *device)
{
    static BOOL panel_reported;
    static unsigned reported_icon;
    BYTE *gc = controller();
    painted_layout.scale = 0;
    if (!state.player || !gc || state.world != gc + 0x2e4 ||
        state.player != FIELD(void *, state.world, 0xb8)) {
        skill_book_tab = SKILL_TAB_BASE;
        reported_icon = 0;
        return;
    }
    const BOOL skills_open = native_skill_menu_open(gc);
    if (!skills_open) {
        panel_reported = FALSE;
        spell_scroll = 0;
    }
    const DWORD now = GetTickCount();
    wchar_t status_text[150];
    const wchar_t *status = skills_open ? NULL : spell_status(now, status_text);
    D3DVIEWPORT9 viewport;
    if (FAILED(IDirect3DDevice9_GetViewport(device, &viewport)) || viewport.Width < 360 || viewport.Height < 290) {
        skill_book_tab = SKILL_TAB_BASE;
        return;
    }
    const Spell *equipped = current_spell();
    RECT icon_bounds;
    const BOOL show_icon = equipped && !state.online && state.level >= equipped->unlock_level &&
                           !(GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
                           equipped_icon_bounds(gc, viewport, &icon_bounds);
    if (!skills_open && !status && !show_icon) return;
    const SkillTab tab = (SkillTab)skill_book_tab;
    const int rows = skills_open ? class_spell_rows(state.role) : 0;
    const SkillPanelLayout layout = skills_open ? skillbook_layout(gc, viewport, rows, tab) : (SkillPanelLayout){0};
    const int height = skills_open ? layout.height : status ? 32 : 0;
    const int bottom = height - 10;
    const int surface_width = height ? PANEL_WIDTH : HOTBAR_ICON_SIZE;
    const int surface_height = height + (show_icon ? HOTBAR_ICON_SIZE : 0);

    BITMAPINFO bitmap_info = {0};
    bitmap_info.bmiHeader.biSize = sizeof(bitmap_info.bmiHeader);
    bitmap_info.bmiHeader.biWidth = surface_width;
    bitmap_info.bmiHeader.biHeight = -surface_height;
    bitmap_info.bmiHeader.biPlanes = 1;
    bitmap_info.bmiHeader.biBitCount = 32;
    bitmap_info.bmiHeader.biCompression = BI_RGB;

    HDC dc = CreateCompatibleDC(NULL);
    uint32_t *pixels = NULL;
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &bitmap_info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0) : NULL;
    HFONT font = bitmap && height ? CreateFontW(-11, 0, 0, 0, FW_HEAVY, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                                                 DEFAULT_PITCH, L"Arial Black") : NULL;
    if (!bitmap || (height && !font)) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        skill_book_tab = SKILL_TAB_BASE;
        return;
    }
    HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    HGDIOBJ old_font = font ? SelectObject(dc, font) : NULL;
    RECT rect = {0, 0, surface_width, surface_height};
    HBRUSH background = CreateSolidBrush(RGB(23, 26, 34));
    if (background) { FillRect(dc, &rect, background); DeleteObject(background); }
    SetBkMode(dc, TRANSPARENT);
    if (skills_open) {
        spell_scroll = skill_scroll(spell_scroll, 0, rows);
        POINT cursor = {-1, -1};
        const BOOL hovering = panel_cursor(layout, viewport, &cursor);
        paint_skill_tabs(dc, tab, cursor, bottom);
        if (tab == SKILL_TAB_PATHS) paint_skill_tree(dc, now, cursor, rows);
        if (hovering) {
            if (tab == SKILL_TAB_PATHS) paint_spell_tooltip(dc, cursor, bottom);
            paint_panel_cursor(dc, cursor, bottom);
        }
    } else if (status) line(dc, 12, 8, RGB(255, 202, 114), status);
    if (show_icon)
        draw_skill_icon(dc, (SkillIcon){equipped->icon_x, equipped->icon_y}, 0, height, HOTBAR_ICON_SIZE);
    GdiFlush();

    IDirect3DTexture9 *texture = NULL;
    if (SUCCEEDED(IDirect3DDevice9_CreateTexture(device, surface_width, surface_height, 1, D3DUSAGE_DYNAMIC,
                                                D3DFMT_A8R8G8B8, D3DPOOL_DEFAULT, &texture, NULL))) {
        D3DLOCKED_RECT lock;
        if (SUCCEEDED(IDirect3DTexture9_LockRect(texture, 0, &lock, NULL, D3DLOCK_DISCARD))) {
            for (int y = 0; y < surface_height; ++y) {
                uint32_t *row = (uint32_t *)((BYTE *)lock.pBits + y * lock.Pitch);
                for (int x = 0; x < surface_width; ++x) {
                    const BOOL icon_pixel = show_icon && y >= height && x < HOTBAR_ICON_SIZE;
                    const BOOL pane_pixel = skills_open && x >= PANEL_LEFT && x < PANEL_RIGHT &&
                                            y >= PANEL_TOP && y < bottom;
                    const uint32_t alpha = icon_pixel || pane_pixel ? 0xff000000u :
                                           !skills_open && y < height ? 0xe8000000u : 0;
                    row[x] = (pixels[y * surface_width + x] & 0x00ffffffu) | alpha;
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
                if (show_icon) {
                    HRESULT icon_drawn = draw_overlay_quad(device, (float)icon_bounds.left, (float)icon_bounds.top,
                                                           (float)(icon_bounds.right - icon_bounds.left),
                                                           (float)(icon_bounds.bottom - icon_bounds.top),
                                                           (RECT){0, height, HOTBAR_ICON_SIZE, height + HOTBAR_ICON_SIZE},
                                                           surface_width, surface_height);
                    if (reported_icon != equipped->id && SUCCEEDED(icon_drawn)) {
                        reported_icon = equipped->id;
                        log_progress("slot 4 spell icon drawn");
                    }
                }
                HRESULT drawn = height ? draw_overlay_quad(device, x, y, width, draw_height,
                                                           (RECT){0, 0, PANEL_WIDTH, height},
                                                           surface_width, surface_height) : S_FALSE;
                if (skills_open && SUCCEEDED(drawn)) {
                    painted_layout = layout;
                    painted_viewport = viewport;
                    if (!panel_reported) {
                        log_progress("tabbed skill book drawn");
                        panel_reported = TRUE;
                    }
                }
                IDirect3DStateBlock9_Apply(restore);
                IDirect3DStateBlock9_Release(restore);
            }
        }
        IDirect3DTexture9_Release(texture);
    }
    if (old_font) SelectObject(dc, old_font);
    SelectObject(dc, old_bitmap);
    if (font) DeleteObject(font);
    DeleteObject(bitmap);
    DeleteDC(dc);
    if (skills_open && painted_layout.scale <= 0) skill_book_tab = SKILL_TAB_BASE;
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
