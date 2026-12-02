enum { PANEL_WIDTH = 512, PANEL_HEIGHT = 256 };

static IDirect3D9 *(WINAPI *game_create_d3d)(UINT);
static HRESULT (WINAPI *game_create_device)(IDirect3D9 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                           D3DPRESENT_PARAMETERS *, IDirect3DDevice9 **);
static HRESULT (WINAPI *game_end_scene)(IDirect3DDevice9 *);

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

static void line(HDC dc, int left, int top, COLORREF color, const wchar_t *text)
{
    SetTextColor(dc, color);
    TextOutW(dc, left, top, text, (int)wcslen(text));
}

static int paint_panel(HDC dc, DWORD now)
{
    const COLORREF amber = RGB(255, 202, 114);
    const COLORREF white = RGB(242, 240, 233);
    const COLORREF gray = RGB(174, 180, 191);
    wchar_t text[150];
    if (state.open) {
        static const wchar_t *roles[] = {L"", L"Guerrier", L"Rôdeur", L"Mage", L"Voleur"};
        wsprintfW(text, L"Arbre de compétences · %s niveau %d", roles[state.role], state.level);
        line(dc, 16, 11, amber, text);
        line(dc, 16, 43, gray, L"F8 Fermer   F9 / F10 Choisir   F11 Réinitialiser en ville");
        for (int i = 0; i < 2; ++i) {
            const Spell *spell = &spells[state.role - 1][i];
            const BOOL chosen = state.branch == i + 1;
            const wchar_t *availability = chosen ? L"choisi" : state.level < 5 ? L"verrouillé" :
                                                      state.branch ? L"réinitialiser en ville" : L"disponible";
            int top = 68 + 65 * i;
            wsprintfW(text, L"F%d  %s · Niv. 5 · %s", 9 + i, spell->name, availability);
            line(dc, 16, top, chosen ? amber : white, text);
            line(dc, 16, top + 20, gray, spell->effect);
            wsprintfW(text, L"Niv. 10%s · %s", chosen && state.level >= 10 ? L" (actif)" : L"", spell->upgrade);
            line(dc, 16, top + 40, gray, text);
        }
        if (state.online) line(dc, 16, 202, amber, L"Les sorts sont actifs en solo.");
        else if (pending(now, state.message_until)) line(dc, 16, 202, amber, state.message);
        return 231;
    }

    if (state.branch >= 1 && state.branch <= 2 && state.level >= 5) {
        const Spell *spell = current_spell();
        if (pending(now, state.ready_at)) {
            wsprintfW(text, L"F7 %s  ·  Recharge %lu s       F8 Arbre", spell->name,
                      (state.ready_at - now + 999) / 1000);
            line(dc, 12, 8, gray, text);
        } else {
            const wchar_t *prompt = spell->cast == riposte && !pending(now, state.block_until) ?
                                    L"Bloquez une attaque" : L"Prêt";
            wsprintfW(text, L"F7 %s  ·  %s       F8 Arbre", spell->name, prompt);
            line(dc, 12, 8, white, text);
        }
    } else line(dc, 12, 8, gray, L"F8 Arbre de compétences");
    if (pending(now, state.message_until)) line(dc, 12, 29, amber, state.message);
    else if (pending(now, combat.banner_until)) line(dc, 12, 29, amber, L"Bannière active");
    else if (pending(now, combat.trap_until)) line(dc, 12, 29, amber, L"Piège posé");
    else if (pending(now, combat.shields[0].until) || pending(now, combat.shields[1].until))
        line(dc, 12, 29, amber, L"Prisme protecteur actif");
    else return 38;
    return 56;
}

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
                float x = (float)viewport.X + 16.0f;
                float y = (float)(viewport.Y + viewport.Height) - height - 76.0f;
                float width = viewport.Width >= 544 ? PANEL_WIDTH : (float)viewport.Width - 32.0f;
                float v = (float)height / PANEL_HEIGHT;
                struct { float x, y, z, rhw, u, v; } quad[] = {
                    {x, y, 0, 1, 0, 0}, {x + width, y, 0, 1, 1, 0},
                    {x, y + height, 0, 1, 0, v}, {x + width, y + height, 0, 1, 1, v},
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
        game_window = window ? window : parameters->hDeviceWindow;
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
