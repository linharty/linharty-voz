/* LinVoice - plugins VST2 dentro do programa (incluido por main.c) */
#define FXMAX 8
#define FX_W 470
#define FX_H 560
typedef struct { WCHAR dll[128], nome[64], par[640]; Fx *f; volatile LONG on; BOOL falhou; HWND ed; } Slot;
static Slot slots[FXMAX]; static int nslot; static volatile LONG fx_on = 1, fx_lento; static WCHAR fx_dir[MAX_PATH], fx_msg[200];
static SRWLOCK fx_lk = SRWLOCK_INIT; static HWND fxw; static HINSTANCE fx_hi; static HICON fx_ic; static Fx *fx_vivo[64]; static void *fx_mod[64]; static WCHAR fx_nm[64][128]; static int fx_nv; static volatile BOOL fx_abrindo;

/* ---- efeito proprio: a mesma curva dos 4 EQs do video em 3 filtros (erro < 0,1 dB) */
#define INTERNO L"efeito do LinVoice"
typedef struct { Fx fx; float b[3][5], z[3][2]; } Enc;
static intptr_t enc_disp(Fx *f, int32_t o, int32_t i, intptr_t v, void *p, float q) { (void)f; (void)o; (void)i; (void)v; (void)p; (void)q; return 0; }
static void enc_set(Fx *f, int32_t i, float v) { (void)f; (void)i; (void)v; } static float enc_get(Fx *f, int32_t i) { (void)f; (void)i; return 0; }
static void enc_proc(Fx *f, float **in, float **out, int32_t n) { Enc *e = (Enc*)f; for (int i = 0; i < n; i++) { float x = in[0][i]*0.700f; for (int k = 0; k < 3; k++) { float *b = e->b[k], *z = e->z[k], y = b[0]*x + z[0]; z[0] = b[1]*x - b[3]*y + z[1]; z[1] = b[2]*x - b[4]*y; x = y; } out[0][i] = x; } }
static Fx *enc_novo(void) {
    static const double P3[3][4] = {{0, 88.9, 27.24, 0.578}, {1, 2576.8, 4.27, 0.314}, {2, 7639.1, 4.05, 0.508}}; Enc *e = calloc(1, sizeof *e); if (!e) return NULL;
    for (int k = 0; k < 3; k++) { double A = pow(10, P3[k][2]/40), w = 6.283185307179586*P3[k][1]/48000, c = cos(w), al = sin(w)/(2*P3[k][3]), r = 2*sqrt(A)*al, s = P3[k][0] == 2 ? -1 : 1, b0, b1, b2, a0, a1, a2;
        if (P3[k][0] == 1) { b0 = 1 + al*A; b1 = a1 = -2*c; b2 = 1 - al*A; a0 = 1 + al/A; a2 = 1 - al/A; }
        else { b0 = A*((A+1) - s*(A-1)*c + r); b1 = s*2*A*((A-1) - s*(A+1)*c); b2 = A*((A+1) - s*(A-1)*c - r); a0 = (A+1) + s*(A-1)*c + r; a1 = -s*2*((A-1) + s*(A+1)*c); a2 = (A+1) + s*(A-1)*c - r; }
        e->b[k][0] = (float)(b0/a0); e->b[k][1] = (float)(b1/a0); e->b[k][2] = (float)(b2/a0); e->b[k][3] = (float)(a1/a0); e->b[k][4] = (float)(a2/a0); }
    e->fx.magic = FX_MAGIC; e->fx.disp = enc_disp; e->fx.setp = enc_set; e->fx.getp = enc_get; e->fx.proc = enc_proc; e->fx.nin = e->fx.nout = 1; return &e->fx;
}
static BOOL interno(const Slot *s) { return !wcscmp(s->dll, INTERNO); }

/* ---- audio: nunca espera a tela; se a lista estiver mudando, pula este bloco */
static void fx_chain(float *x, int n) {
    fx_ult = 0; if (!fx_on || fx_lento || !nslot || !TryAcquireSRWLockShared(&fx_lk)) return;
    LARGE_INTEGER a, b, q; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
    unsigned mx = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr(mx | 0x8040);
    for (int i = 0; i < nslot; i++) if (slots[i].on && slots[i].f) fx_run(slots[i].f, x, n);
    __builtin_ia32_ldmxcsr(mx); ReleaseSRWLockShared(&fx_lk); QueryPerformanceCounter(&b);
    fx_ult = (float)(1000.0*(b.QuadPart-a.QuadPart)/q.QuadPart); fx_ms += (fx_ult - fx_ms)*0.01f;
    static int c; c = fx_ms > 4 ? c + 1 : 0; if (c > 300) { fx_lento = 1; c = 0; }
}
/* ---- configuracao: [plugins] em config.ini */
static void fx_path(const WCHAR *dll, WCHAR *o) { _snwprintf(o, MAX_PATH, L"%ls\\%ls", fx_dir, dll); o[MAX_PATH-1] = 0; }
/* plugins com mais de 64 botoes guardam o estado num arquivo; "par" vira o nome dele */
static void fx_bin(Slot *s, WCHAR *o) { if (wcsncmp(s->par, L"plugin-", 7)) { static int c; swprintf(s->par, 64, L"plugin-%llx-%d.bin", (unsigned long long)GetTickCount64() ^ (GetCurrentProcessId() << 8), c++); } _snwprintf(o, MAX_PATH, L"%ls\\%ls", dir, s->par); o[MAX_PATH-1] = 0; }
static void fx_lepar(Slot *s) {   /* guarda os botoes do plugin como texto */
    if (!s->f || s->f->npar > 64) return;
    WCHAR *q = s->par; *q = 0; for (int i = 0; i < s->f->npar; i++) q += swprintf(q, 10, L"%.4f,", clampf1(s->f->getp(s->f, i), 0, 1));
}
static void fx_save(void) {
    WCHAR k[16], v[16]; if (!ini[0]) return;
    swprintf(v, 16, L"%d", nslot); WritePrivateProfileStringW(L"plugins", L"n", v, ini); WritePrivateProfileStringW(L"plugins", L"ativo", fx_on ? L"1" : L"0", ini);
    for (int i = 0; i < nslot; i++) { Slot *s = slots + i; fx_lepar(s);
        swprintf(k, 16, L"dll%d", i); WritePrivateProfileStringW(L"plugins", k, s->dll, ini); swprintf(k, 16, L"nome%d", i); WritePrivateProfileStringW(L"plugins", k, s->nome, ini);
        /* plugin com muitos botoes: guarda o estado inteiro dele */
        if (s->f && s->f->npar > 64 && (s->f->flags & 32)) { void *d = NULL; intptr_t z = s->f->disp(s->f, FX_GETCHUNK, 0, 0, &d, 0); WCHAR p[MAX_PATH]; fx_bin(s, p); if (z > 0 && z < (16<<20) && d) { FILE *f = _wfopen(p, L"wb"); if (f) { fwrite(d, 1, (size_t)z, f); fclose(f); } } }
        swprintf(k, 16, L"on%d", i); WritePrivateProfileStringW(L"plugins", k, s->on ? L"1" : L"0", ini); swprintf(k, 16, L"par%d", i); WritePrivateProfileStringW(L"plugins", k, s->par, ini); }
}
static BOOL fx_abre(int i) {      /* carrega so quando precisa */
    Slot *s = slots + i; WCHAR p[MAX_PATH]; void *m = NULL; if (s->f) return TRUE;
    if (interno(s)) { Fx *f = enc_novo(); AcquireSRWLockExclusive(&fx_lk); s->f = f; ReleaseSRWLockExclusive(&fx_lk); return f != NULL; }
    fx_path(s->dll, p); if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) { s->falhou = TRUE; s->on = 0; return FALSE; }
    /* se o plugin derrubar o programa aqui, a proxima abertura sabe quem foi */
    WritePrivateProfileStringW(L"plugins", L"carregando", s->dll, ini); WritePrivateProfileStringW(NULL, NULL, NULL, ini);
    fx_abrindo = TRUE; Fx *f = fx_load(p, &m);
    if (f) { if (fx_nv < 64) { fx_vivo[fx_nv] = f; fx_mod[fx_nv] = m; wcscpy(fx_nm[fx_nv++], s->dll); }
        if (f->npar <= 64) { WCHAR *q = s->par; for (int k = 0; k < f->npar && *q; k++) { WCHAR *e; float v = (float)wcstod(q, &e); if (e == q) break; f->setp(f, k, clampf1(v, 0, 1)); q = *e ? e + 1 : e; } }
        else if (f->flags & 32) { WCHAR b[MAX_PATH]; fx_bin(s, b); FILE *h = _wfopen(b, L"rb"); if (h) { fseek(h, 0, SEEK_END); long z = ftell(h); rewind(h); void *d = z > 0 ? malloc(z) : NULL; if (d && fread(d, 1, z, h) == (size_t)z) f->disp(f, FX_SETCHUNK, 0, z, d, 0); free(d); fclose(h); } } }
    fx_abrindo = FALSE; WritePrivateProfileStringW(L"plugins", L"carregando", NULL, ini);
    s->falhou = !f; if (!f) s->on = 0;
    AcquireSRWLockExclusive(&fx_lk); s->f = f; ReleaseSRWLockExclusive(&fx_lk); return f != NULL;
}
static void fx_liga(int i, BOOL on) { if (on && !fx_abre(i)) { swprintf(fx_msg, 200, L"Não consegui abrir %ls", slots[i].dll); return; } slots[i].on = on; }
static int fx_add(const WCHAR *dll, const WCHAR *nome, const WCHAR *par) {
    if (nslot >= FXMAX) return -1;
    Slot s = {0}; wcsncpy(s.dll, dll, 127); wcsncpy(s.nome, nome, 63); wcsncpy(s.par, par, 639);
    AcquireSRWLockExclusive(&fx_lk); slots[nslot++] = s; ReleaseSRWLockExclusive(&fx_lk); return nslot - 1;
}
static void fx_fecha(HWND e) { if (e) DestroyWindow(e); }
static void fx_tira(int i) {
    fx_fecha(slots[i].ed); AcquireSRWLockExclusive(&fx_lk); Fx *f = slots[i].f; for (int k = i; k < nslot - 1; k++) slots[k] = slots[k+1];
    nslot--; memset(slots + nslot, 0, sizeof *slots); ReleaseSRWLockExclusive(&fx_lk); fx_free(f, NULL);
}
static void fx_sobe(int i) { if (i < 1) return; AcquireSRWLockExclusive(&fx_lk); Slot t = slots[i]; slots[i] = slots[i-1]; slots[i-1] = t; ReleaseSRWLockExclusive(&fx_lk); }
/* a mesma corrente do video; o que corta voz longe do microfone comeca desligado */
static const struct { const WCHAR *dll, *nome, *par; int on; } VIDEO[7] = {
    {L"ATKExpander_x64.dll", L"Expander", L"1,1,0.5,1,1", 0},
    {L"basiQ.dll", L"EQ 1 · Guitar Face", L"0,0.73,0.67,0.615,0.317", 1}, {L"basiQ.dll", L"EQ 2 · Bass OK", L"0,0.5,0.615,0.857,0.40", 1},
    {L"basiQ.dll", L"EQ 3 · Sweet Vocal", L"0,0.625,0.675,0.675,0.39", 1}, {L"basiQ.dll", L"EQ 4 · Presence", L"0,0.70,0.21,0.84,0.413", 1},
    {L"LOVEND_x64.dll", L"Grave extra", L"0.5,0.275,0.5,1,0", 0}, {L"rnnoise_stereo.dll", L"Tirar ruído", L"0.25,0,0", 0}};
static void fx_video(void) {
    while (nslot) fx_tira(nslot - 1);
    for (int i = 0; i < 7; i++) { WCHAR p[MAX_PATH]; fx_path(VIDEO[i].dll, p); if (GetFileAttributesW(p) == INVALID_FILE_ATTRIBUTES) continue;
        int k = fx_add(VIDEO[i].dll, VIDEO[i].nome, VIDEO[i].par); if (k >= 0 && VIDEO[i].on) fx_liga(k, TRUE); }
    if (!nslot) { int k = fx_add(INTERNO, L"Voz encorpada", L""); if (k >= 0) fx_liga(k, TRUE); }
    fx_lento = 0; fx_msg[0] = 0; fx_save();
}
/* chamado na queda: o plugin culpado volta desligado */
static BOOL fx_culpado(void *end) {
    HMODULE m = NULL; GetModuleHandleExW(6, (LPCWSTR)end, &m); const WCHAR *q = NULL; WCHAR k[16];
    for (int i = 0; i < fx_nv && m; i++) if (fx_mod[i] == (void*)m) q = fx_nm[i];
    if (!q) return fx_abrindo;     /* quebrou ao abrir: o aviso ja esta em "carregando" */
    for (int i = 0; i < nslot; i++) if (!wcscmp(slots[i].dll, q)) { swprintf(k, 16, L"on%d", i); WritePrivateProfileStringW(L"plugins", k, L"0", ini); }
    WritePrivateProfileStringW(L"plugins", L"caiu", q, ini); return TRUE;
}

/* ---- janela do proprio plugin */
static int fx_de(HWND h) { for (int i = 0; i < nslot; i++) if (slots[i].ed == h) return i; return -1; }
static void ed_size(HWND h, int w, int a) { RECT r = {0, 0, w, a}; AdjustWindowRectExForDpi(&r, WS_CAPTION|WS_SYSMENU, FALSE, 0, GetDpiForWindow(h)); SetWindowPos(h, 0, 0, 0, r.right-r.left, r.bottom-r.top, SWP_NOMOVE|SWP_NOZORDER); }
static void fx_resize(Fx *f, int w, int a) { for (int i = 0; i < nslot; i++) if (slots[i].f == f && slots[i].ed && w > 0 && a > 0) ed_size(slots[i].ed, w, a); }
static LRESULT CALLBACK ed_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_CLOSE) { DestroyWindow(h); fx_save(); return 0; }
    if (m == WM_DESTROY) { int i = fx_de(h); if (i >= 0) { slots[i].f->disp(slots[i].f, FX_EDCLOSE, 0, 0, 0, 0); slots[i].ed = NULL; } return 0; }
    return DefWindowProcW(h, m, w, l);
}
static void fx_painel(int i) {
    Slot *s = slots + i; if (!fx_abre(i)) { swprintf(fx_msg, 200, L"Não consegui abrir %ls", s->dll); return; }
    if (s->ed) { SetForegroundWindow(s->ed); return; }
    if (!(s->f->flags & 1)) { swprintf(fx_msg, 200, L"%ls não tem painel", s->nome); return; }
    WCHAR t[128]; swprintf(t, 128, L"%ls", s->nome); RECT r; HWND dono = fxw && IsWindowVisible(fxw) ? fxw : hw; GetWindowRect(dono, &r);
    s->ed = CreateWindowExW(0, L"LinhartyEd", t, WS_CAPTION|WS_SYSMENU|WS_CLIPCHILDREN, r.left + 40, r.top + 60, 400, 300, dono, 0, fx_hi, 0); if (!s->ed) return;
    short *q = NULL; s->f->disp(s->f, FX_RECT, 0, 0, &q, 0); s->f->disp(s->f, FX_EDOPEN, 0, 0, s->ed, 0); s->f->disp(s->f, FX_RECT, 0, 0, &q, 0);
    if (q && q[3] > q[1]) ed_size(s->ed, q[3]-q[1], q[2]-q[0]);
    ShowWindow(s->ed, SW_SHOW);
}
static void fx_tick(void) { for (int i = 0; i < nslot; i++) if (slots[i].ed) slots[i].f->disp(slots[i].f, FX_EDIDLE, 0, 0, 0, 0); static int n; if (fxw && IsWindowVisible(fxw) && ++n % 12 == 0) InvalidateRect(fxw, 0, 0); }

/* ---- janela da lista */
enum { F_MASTER = 1, F_VIDEO, F_ADD, F_PASTA, F_L0 = 10 }; /* por linha: liga, painel, sobe, tira */
static struct { float x, y, w, h; int id; } fh[64]; static int fn, fhot; static float FS_ = 1;
static void farea(int id, float x, float y, float w, float h) { if (fn < 64) { fh[fn].x = x; fh[fn].y = y; fh[fn].w = w; fh[fn].h = h; fh[fn++].id = id; } }
static void fbtn(int id, const WCHAR *s, float x, float y, float w, float h, BOOL pri) { farea(id, x, y, w, h); box(x, y, w, h, 9, pri ? (fhot == id ? 0xFFFFFFFF : 0xFFEDEDF0) : (fhot == id ? 0xFF34343A : 0xFF26262A)); if (s) text(s, x, y+1, w, h, 12.5f, TRUE, pri ? 0xFF111113 : TXT, 1); }
static void chave(float x, float y, BOOL on) { box(x, y, 42, 24, 12, on ? ACC : 0xFF34343A); dot(on ? x+30 : x+12, y+12, 9, on ? 0xFF111113 : 0xFFB9B9C0); }
static BOOL tem_video;
static void fx_paint(HDC dc) {
    float s0 = S; S = FS_; fn = 0; GdipCreateFromHDC(dc, &g); GdipSetSmoothingMode(g, 4); GdipSetTextRenderingHint(g, 4); box(-4, -4, FX_W+8, FX_H+8, 1, BG);
    text(L"Plugins", 18, 14, 260, 30, 21, TRUE, TXT, 0); farea(F_MASTER, 400, 18, 54, 32); chave(410, 20, fx_on);
    const WCHAR *m = fx_lento ? L"Pesaram demais para este PC: desliguei para a voz não picotar" : fx_msg[0] ? fx_msg : fx_on ? L"Entram depois da limpeza da voz, de cima para baixo" : L"Tudo desligado: só o som do LinVoice";
    text(m, 18, 42, 434, 20, 12.5f, FALSE, fx_lento || fx_msg[0] ? WARN : DIM, 0);
    for (int i = 0; i < nslot; i++) { Slot *s = slots + i; float y = 74 + i*48.0f; int b = F_L0 + i*4; BOOL v = s->on && fx_on;
        box(18, y, 434, 42, 11, CARD); farea(b, 24, y+4, 54, 34); chave(30, y+9, s->on);
        text(s->nome, 84, y+4, 190, 19, 13, TRUE, v ? TXT : DIM, 0); text(s->falhou ? L"não abriu" : s->dll, 84, y+21, 190, 16, 10.5f, FALSE, s->falhou ? WARN : 0xFF8A8D99, 0);
        if (!interno(s)) fbtn(b+1, L"Ajustar", 282, y+7, 84, 28, FALSE); fbtn(b+2, NULL, 372, y+7, 34, 28, FALSE); tick(383, y+24, 389, y+18, 395, y+24, 2, i ? TXT : 0xFF5A5D66);
        fbtn(b+3, NULL, 411, y+7, 34, 28, FALSE); tick(423, y+16, 433, y+26, 433, y+26, 2, TXT); tick(433, y+16, 423, y+26, 423, y+26, 2, TXT); }
    if (!nslot) text(L"Nenhum plugin na lista. Use “Voz encorpada” ou “Adicionar”.", 40, 180, 390, 60, 13, FALSE, DIM, 1);
    fbtn(F_VIDEO, tem_video ? L"Igual ao vídeo" : L"Voz encorpada", 18, 468, 166, 38, TRUE); fbtn(F_ADD, L"Adicionar", 192, 468, 126, 38, FALSE); fbtn(F_PASTA, L"Abrir pasta", 326, 468, 126, 38, FALSE);
    text(L"Aceita plugins VST2 de 64 bits (.dll). Coloque na pasta e clique em Adicionar.", 18, 514, 434, 34, 11.5f, FALSE, DIM, 0);
    GdipDeleteGraphics(g); S = s0;
}
static void fx_menu(void) {
    WCHAR p[MAX_PATH], nm[64][128]; int n = 0; HMENU m = CreatePopupMenu(); WIN32_FIND_DATAW d; fx_path(L"*.dll", p); HANDLE h = FindFirstFileW(p, &d);
    if (h != INVALID_HANDLE_VALUE) { do { if (wcslen(d.cFileName) < 128) { wcscpy(nm[n], d.cFileName); AppendMenuW(m, MF_STRING, 100 + n, nm[n]); n++; } } while (n < 64 && FindNextFileW(h, &d)); FindClose(h); }
    if (!n) AppendMenuW(m, MF_STRING|MF_GRAYED, 1, L"A pasta de plugins está vazia");
    POINT q = {(LONG)(192*FS_), (LONG)(466*FS_)}; ClientToScreen(fxw, &q); in_menu = TRUE; int r = TrackPopupMenu(m, TPM_RETURNCMD|TPM_BOTTOMALIGN, q.x, q.y, 0, fxw, NULL); in_menu = FALSE; DestroyMenu(m);
    if (r < 100) return;
    if (nslot >= FXMAX) { wcscpy(fx_msg, L"Limite de 8 plugins: tire um antes"); return; }
    WCHAR t[64]; wcsncpy(t, nm[r-100], 63); t[63] = 0; WCHAR *e = wcsrchr(t, '.'); if (e) *e = 0;
    int k = fx_add(nm[r-100], t, L""); if (k >= 0) fx_liga(k, TRUE); if (k >= 0 && slots[k].f) fx_lepar(slots + k);
}
static void fx_click(int id) {
    fx_msg[0] = 0;
    if (id == F_MASTER) { fx_on = !fx_on; fx_lento = 0; fx_ms = 0; } else if (id == F_VIDEO) { fx_video(); return; } else if (id == F_ADD) fx_menu();
    else if (id == F_PASTA) ShellExecuteW(fxw, L"open", fx_dir, 0, 0, SW_SHOW);
    else if (id >= F_L0) { int i = (id-F_L0)/4, a = (id-F_L0)%4; if (i >= nslot) return; if (a == 0) fx_liga(i, !slots[i].on); else if (a == 1) fx_painel(i); else if (a == 2) fx_sobe(i); else fx_tira(i); }
    fx_save();
}
static LRESULT CALLBACK fx_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r); HDC mm = CreateCompatibleDC(dc); HBITMAP bm = CreateCompatibleBitmap(dc, r.right, r.bottom); HGDIOBJ o = SelectObject(mm, bm); fx_paint(mm); BitBlt(dc, 0, 0, r.right, r.bottom, mm, 0, 0, SRCCOPY); SelectObject(mm, o); DeleteObject(bm); DeleteDC(mm); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: case WM_LBUTTONDOWN: { float x = GET_X_LPARAM(l)/FS_, y = GET_Y_LPARAM(l)/FS_; int o = 0; for (int i = 0; i < fn; i++) if (x >= fh[i].x && x < fh[i].x+fh[i].w && y >= fh[i].y && y < fh[i].y+fh[i].h) o = fh[i].id; fhot = o; if (m == WM_LBUTTONDOWN && o) fx_click(o); InvalidateRect(h, 0, 0); return 0; }
    case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) { SetCursor(LoadCursor(NULL, fhot ? IDC_HAND : IDC_ARROW)); return TRUE; } break;
    case WM_CLOSE: fx_save(); ShowWindow(h, SW_HIDE); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static void fx_show(void) {
    { WCHAR p[MAX_PATH]; fx_path(L"basiQ.dll", p); tem_video = GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES; }
    if (!fxw) { FS_ = S; RECT r = {0, 0, (LONG)(FX_W*S), (LONG)(FX_H*S)}, q; DWORD ws = WS_CAPTION|WS_SYSMENU; AdjustWindowRectExForDpi(&r, ws, FALSE, 0, GetDpiForWindow(hw)); GetWindowRect(hw, &q); int ww = r.right-r.left, x = q.left - ww - 8; if (x < 0) x = q.right + 8;
        HMONITOR mo = MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST); MONITORINFO mi = {sizeof mi}; GetMonitorInfoW(mo, &mi); if (x + ww > mi.rcWork.right) x = mi.rcWork.right - ww; if (x < mi.rcWork.left) x = mi.rcWork.left;
        fxw = CreateWindowExW(0, L"LinhartyFx", L"Plugins do LinVoice", ws, x, q.top, ww, r.bottom-r.top, hw, 0, fx_hi, 0);
        HMODULE dw = GetModuleHandleW(L"dwmapi.dll"); HRESULT (WINAPI *f)(HWND, DWORD, LPCVOID, DWORD) = dw ? (void*)GetProcAddress(dw, "DwmSetWindowAttribute") : NULL; BOOL t = 1; COLORREF c = 0x00111111; if (f) { f(fxw, 20, &t, 4); f(fxw, 35, &c, 4); } }
    ShowWindow(fxw, SW_SHOW); SetForegroundWindow(fxw);
}
static void fx_load_cfg(HINSTANCE hi, HICON ic) {
    WCHAR k[16], b[640], ruim[128], caiu_[128]; fx_hi = hi; fx_ic = ic; casa(fx_dir); CreateDirectoryW(fx_dir, NULL); wcscat(fx_dir, L"\\plugins"); CreateDirectoryW(fx_dir, NULL);
    WNDCLASSEXW wc = {sizeof wc}; wc.hInstance = hi; wc.hIcon = wc.hIconSm = ic; wc.hCursor = LoadCursor(NULL, IDC_ARROW); wc.lpfnWndProc = fx_proc; wc.lpszClassName = L"LinhartyFx"; RegisterClassExW(&wc);
    wc.lpfnWndProc = ed_proc; wc.lpszClassName = L"LinhartyEd"; wc.hbrBackground = GetStockObject(BLACK_BRUSH); RegisterClassExW(&wc);
    fx_size = fx_resize; dsp_fx = fx_chain;
    int n = GetPrivateProfileIntW(L"plugins", L"n", -1, ini); fx_on = GetPrivateProfileIntW(L"plugins", L"ativo", 1, ini) != 0;
    if (n < 0) { WCHAR p[MAX_PATH]; fx_path(L"basiQ.dll", p); if (GetFileAttributesW(p) != INVALID_FILE_ATTRIBUTES) fx_video(); else fx_add(INTERNO, L"Voz encorpada", L""); return; }
    GetPrivateProfileStringW(L"plugins", L"carregando", L"", ruim, 128, ini); GetPrivateProfileStringW(L"plugins", L"caiu", L"", caiu_, 128, ini);
    for (int i = 0; i < n && i < FXMAX; i++) { WCHAR d[128], nm[64];
        swprintf(k, 16, L"dll%d", i); GetPrivateProfileStringW(L"plugins", k, L"", d, 128, ini); swprintf(k, 16, L"nome%d", i); GetPrivateProfileStringW(L"plugins", k, d, nm, 64, ini); swprintf(k, 16, L"par%d", i); GetPrivateProfileStringW(L"plugins", k, L"", b, 640, ini);
        if (!d[0] || wcspbrk(d, L"\\/:")) continue;
        int j = fx_add(d, nm, b); swprintf(k, 16, L"on%d", i); if (j >= 0 && GetPrivateProfileIntW(L"plugins", k, 0, ini)) { if (!wcscmp(d, ruim)) slots[j].falhou = TRUE; else fx_liga(j, TRUE); } }
    if (ruim[0] || caiu_[0]) { swprintf(fx_msg, 200, L"%ls deu erro e voltou desligado", ruim[0] ? ruim : caiu_); WritePrivateProfileStringW(L"plugins", L"carregando", NULL, ini); WritePrivateProfileStringW(L"plugins", L"caiu", NULL, ini); fx_save(); }
}
