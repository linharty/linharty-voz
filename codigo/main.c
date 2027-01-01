/* LinVoice - microfone tratado em tempo real para Windows 10/11 */
#define COBJMACROS
#define INITGUID
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_WASAPI
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
#include "dsp.h"
#include "nn.h"
#include "sistema.h"
#include "vst.h"

/* ------------------------------------------------ GDI+ (API C) */
typedef void *GP; typedef float REAL; typedef unsigned ARGB;
typedef struct { REAL X,Y,W,H; } RF;
typedef struct { UINT32 v; void *cb; BOOL a,b; } GSI;
#define G(n,...) int __stdcall n(__VA_ARGS__);
G(GdiplusStartup,ULONG_PTR*,const GSI*,void*) G(GdipCreateFromHDC,HDC,GP*) G(GdipDeleteGraphics,GP)
G(GdipSetSmoothingMode,GP,int) G(GdipSetTextRenderingHint,GP,int) G(GdipCreateSolidFill,ARGB,GP*) G(GdipDeleteBrush,GP)
G(GdipCreatePath,int,GP*) G(GdipDeletePath,GP) G(GdipAddPathArc,GP,REAL,REAL,REAL,REAL,REAL,REAL) G(GdipClosePathFigure,GP)
G(GdipFillPath,GP,GP,GP) G(GdipFillEllipse,GP,GP,REAL,REAL,REAL,REAL) G(GdipNewPrivateFontCollection,GP*)
G(GdipPrivateAddMemoryFont,GP,const void*,int) G(GdipGetFontCollectionFamilyList,GP,int,GP*,int*)
G(GdipCreateFont,GP,REAL,int,int,GP*) G(GdipDeleteFont,GP) G(GdipCreateStringFormat,int,LANGID,GP*)
G(GdipSetStringFormatAlign,GP,int) G(GdipSetStringFormatLineAlign,GP,int) G(GdipSetStringFormatTrimming,GP,int)
G(GdipSetStringFormatFlags,GP,int) G(GdipDeleteStringFormat,GP) G(GdipDrawString,GP,const WCHAR*,int,GP,const RF*,GP,GP)
G(GdipCreatePen1,ARGB,REAL,int,GP*) G(GdipDeletePen,GP) G(GdipDrawLine,GP,GP,REAL,REAL,REAL,REAL) G(GdipDrawPath,GP,GP,GP)
typedef struct { REAL X,Y; } PF;
G(GdipCreateLineBrush,const PF*,const PF*,ARGB,ARGB,int,GP*) G(GdipAddPathEllipse,GP,REAL,REAL,REAL,REAL) G(GdipCreatePathGradientFromPath,GP,GP*)
G(GdipSetPathGradientCenterColor,GP,ARGB) G(GdipSetPathGradientSurroundColorsWithCount,GP,const ARGB*,int*) G(GdipStringFormatGetGenericTypographic,GP*)
G(GdipMeasureString,GP,const WCHAR*,int,GP,const RF*,GP,RF*,int*,int*) G(GdipDrawArc,GP,GP,REAL,REAL,REAL,REAL,REAL,REAL) G(GdipSetPenStartCap,GP,int) G(GdipSetPenEndCap,GP,int)

/* ------------------------------------------------ estado */
#define W0 760
#define H0 616
#define SR 48000
#define RING 32768
#define TSEC 8
typedef struct { float b[RING]; volatile ULONG w, r; } Ring;   /* sem sinal: pode dar a volta (12 h ligado) */
typedef struct { WCHAR name[256]; ma_device_id id; } Dev;

static HWND hw; static float S = 1;
static ma_context ctx; static BOOL ctx_ok;
static Dev caps[32], plays[32]; static int ncap, nplay, cur = -1, cable = -1;
static WCHAR want_mic[256], dir[MAX_PATH], ini[MAX_PATH];
static ma_device dcap, dout, dtest; static BOOL cap_on, out_on, test_on, cap_err;
static Dsp *volatile dsp; static Nn *rede; static volatile float rede_ms; static volatile LONG q_lento, q_erro; static volatile float rede_pico; static Ring ring;
static DspParams P = {0.6f, 0.8f, 0.4f, 0.6f, 0.1f, 0.2f, 0.15f, 1, V_NATURAL};
static volatile LONG enabled = 1, restart_req, closing, ticks;
static volatile float lvl_in, lvl_out;
static float vu_in = -60, vu_out = -60, shown_gain;
static float blk[FR]; static int nblk;
static float *recA, *recB; static volatile LONG tstate; /* 0 parado 1 gravando 2 pronto 3 tocando 4 fim */
static volatile LONG tpos, tfim; static BOOL has_rec, autostart, som_cabo; static int cap_pad = -1; static int winvol = -1;
static volatile float fx_ult, fx_ms; static volatile LONG relearn; static BOOL told_tray, in_menu;

/* ------------------------------------------------ audio */
static void push_block(void) {
    float out[FR], a = 0, b = 0;
    static BOOL renova;
    if (InterlockedExchange(&relearn, 0) | renova) { static Dsp *old; Dsp *n = dsp_create(); float pf[NBANDS]; BOOL tem = renova && dsp_get_profile(dsp, pf); renova = FALSE; for (int i = 0; i < NBANDS && tem; i++) if (!(pf[i] >= 0 && pf[i] < 1e12f)) tem = FALSE;
        if (n) { if (tem) dsp_set_profile(n, pf); dsp_set_nn(n, dsp_using_nn(dsp) ? rede : NULL); dsp_destroy(old); old = dsp; dsp = n; } }
    LARGE_INTEGER t0, t1, fq; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&t0);
    unsigned mx = __builtin_ia32_stmxcsr(); __builtin_ia32_ldmxcsr(mx | 0x8040);   /* silencio total nao pode pesar na CPU */
    for (int i = 0; i < FR; i++) if (!(blk[i] > -8 && blk[i] < 8)) blk[i] = 0;      /* driver mandou lixo */
    dsp_process(dsp, &P, blk, out); __builtin_ia32_ldmxcsr(mx);
    for (int i = 0; i < FR; i++) if (!(out[i] >= -1 && out[i] <= 1)) { memset(out, 0, sizeof out); nn_reset(rede); renova = 1; break; }
    QueryPerformanceCounter(&t1); rede_ms += ((float)(1000.0*(t1.QuadPart-t0.QuadPart)/fq.QuadPart) - fx_ult - rede_ms) * 0.01f;
    /* PC sobrecarregado: cai para a rede leve em vez de picotar a voz */
    /* e volta sozinho para a rede boa: tenta em 10 s, depois com intervalos maiores (ate 2 min) */
    static int lento, parado, firme, espera = 1000; static BOOL usava;
#ifdef TESTE_LENTO
    { static int k; if (++k < 1500 && dsp_using_nn(dsp)) rede_ms += 0.12f; }
#endif
    if (dsp_using_nn(dsp)) {
        usava = TRUE; lento = rede_ms > 8.5f ? lento + 1 : 0; if (++firme > 6000) espera = 1000;
        if (lento > 300) { dsp_set_nn(dsp, NULL); q_lento++; rede_pico = rede_ms; usava = FALSE; parado = lento = 0; }
    } else if (rede) {
        if (usava) { q_erro++; usava = FALSE; parado = 0; }
        if (++parado > espera) { parado = lento = firme = 0; rede_ms = 0; espera = espera*2 > 12000 ? 12000 : espera*2; nn_reset(rede); dsp_set_nn(dsp, rede); }
    }
    if (tstate == 1) {
        LONG t = tpos;
        for (int i = 0; i < FR && t < TSEC * SR; i++, t++) { recA[t] = blk[i]; recB[t] = out[i]; }
        tpos = t; if (t >= TSEC * SR) tstate = 2;
    }
    if (!enabled) memcpy(out, blk, sizeof out);
    for (int i = 0; i < FR; i++) { a += blk[i]*blk[i]; b += out[i]*out[i]; }
    lvl_in = 10*log10f(a/FR + 1e-9f); lvl_out = 10*log10f(b/FR + 1e-9f);
    ULONG w = ring.w;
    if ((LONG)(w - ring.r) < RING - 4*FR) {
        for (int i = 0; i < FR; i++) ring.b[(w + i) & (RING-1)] = out[i];
        MemoryBarrier(); ring.w = w + FR;
    }
}
static void on_cap(ma_device *d, void *o, const void *in, ma_uint32 n) {
    const float *x = in; (void)d; (void)o; ticks++;
    for (ma_uint32 i = 0; i < n; i++) { blk[nblk++] = x[i]; if (nblk == FR) { push_block(); nblk = 0; } }
}
/* interpolador de 16 pontos: o linear fazia os agudos oscilarem para quem ouve */
#define IT 16
#define IP 128
static float itab[IP+1][IT];
static void interp_init(void) {
    for (int p = 0; p <= IP; p++) { double s = 0; for (int k = 0; k < IT; k++) {
            double x = k - (IT/2 - 1) - (double)p/IP, w = 0.5 + 0.5*cos(3.14159265358979*x/(IT/2)), v = fabs(x) < 1e-9 ? 1 : sin(3.14159265358979*x)/(3.14159265358979*x);
            itab[p][k] = fabs(x) >= IT/2 ? 0 : (float)(v*w); s += itab[p][k]; }
        for (int k = 0; k < IT; k++) itab[p][k] /= (float)s; }
}
static inline float interp(ULONG r, double f) {
    double q = f*IP; int p = (int)q; float t = (float)(q - p), y = 0; const float *a = itab[p], *b = itab[p+1];
    for (int k = 0; k < IT; k++) y += ring.b[(r + k) & (RING-1)]*(a[k] + (b[k]-a[k])*t);
    return y;
}
/* le com passo fracionario: microfone e cabo virtual tem relogios diferentes */
static double frac; static BOOL primed; static float fill;
static void on_out(ma_device *d, void *o, const void *in, ma_uint32 n) {
    float *y = o; (void)d; (void)in; const float target = 1200;
    LONG have = (LONG)(ring.w - ring.r); MemoryBarrier();
    if (!primed) { if (have < target + n) { memset(y, 0, n*2*sizeof(float)); return; } primed = TRUE; fill = target; frac = 0; ring.r = ring.w - (LONG)target - n; have = (LONG)target + n; }
    if (have > 7200) { ring.r = ring.w - (LONG)target - n; have = (LONG)target + n; fill = target; }
    fill += ((have - (float)n) - fill) * 0.02f;
    double step = 1 + fmax(-0.004, fmin(0.004, (fill - target) * 4e-6));
    ULONG r = ring.r;
    for (ma_uint32 i = 0; i < n; i++) {
        float v = 0;
        if ((LONG)(ring.w - r) >= IT) {
            v = interp(r, frac); frac += step;
            while (frac >= 1) { frac -= 1; r++; }
        } else primed = FALSE;
        y[2*i] = y[2*i+1] = v;
    }
    ring.r = r;
}
static void on_test(ma_device *d, void *o, const void *in, ma_uint32 n) {
    float *y = o; (void)d; (void)in; const LONG L = TSEC*SR, gap = SR/2;
    for (ma_uint32 i = 0; i < n; i++, tpos++) {
        LONG t = tpos; float v = t < L ? recA[t] : t < L+gap ? 0 : t < 2*L+gap ? recB[t-L-gap] : 0;
        y[2*i] = y[2*i+1] = v; if (t > tfim) tstate = 4;
    }
}
static void on_note(const ma_device_notification *n) {
    if (!closing && (n->type == ma_device_notification_type_stopped)) restart_req = 1;
}
static BOOL is_cable(const WCHAR *n) { return wcsstr(n, L"VB-Audio") || wcsstr(n, L"CABLE"); }
static ma_bool32 on_dev(ma_context *c, ma_device_type t, const ma_device_info *i, void *u) {
    (void)c; (void)u; Dev *d; WCHAR nm[256]; MultiByteToWideChar(CP_UTF8, 0, i->name, -1, nm, 256);
    if (t == ma_device_type_capture) { if (ncap >= 32 || is_cable(nm)) return MA_TRUE; if (i->isDefault) cap_pad = ncap; d = &caps[ncap++]; }
    else { if (nplay >= 32) return MA_TRUE; d = &plays[nplay++]; }
    wcscpy(d->name, nm); d->id = i->id; return MA_TRUE;
}
static void lower(WCHAR *o, const WCHAR *s) { wcsncpy(o, s, 255); o[255] = 0; CharLowerW(o); }
static void enumerate(void) {
    ncap = nplay = 0; cur = cable = cap_pad = -1;
    if (!ctx_ok) return;
    ma_context_enumerate_devices(&ctx, on_dev, NULL);
    for (int i = 0; i < nplay; i++) if (wcsstr(plays[i].name, L"CABLE Input")) { cable = i; break; }
    for (int i = 0; i < nplay && cable < 0; i++) if (wcsstr(plays[i].name, L"VB-Audio Virtual Cable")) cable = i;
    for (int i = 0; i < ncap; i++) if (!wcscmp(caps[i].name, want_mic)) cur = i;
    if (cur < 0 && !want_mic[0]) cur = cap_pad;      /* primeira vez: o microfone padrao do Windows */
    for (int i = 0; i < ncap && cur < 0; i++) { WCHAR l[256]; lower(l, caps[i].name); if (wcsstr(l, L"fifine") || wcsstr(l, L"am8")) cur = i; }
    if (cur < 0 && !want_mic[0] && ncap) cur = 0;
}
static IAudioEndpointVolume *endpoint(void) {
    IMMDeviceEnumerator *e = NULL; IMMDevice *d = NULL; IAudioEndpointVolume *v = NULL;
    if (cur < 0) return NULL;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void**)&e))) return NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDevice(e, (LPCWSTR)caps[cur].id.wasapi, &d))) {
        IMMDevice_Activate(d, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void**)&v); IMMDevice_Release(d); }
    IMMDeviceEnumerator_Release(e); return v;
}
static void read_winvol(void) {
    IAudioEndpointVolume *v = endpoint(); float f = 0; BOOL m = FALSE; winvol = -1;
    if (!v) return;
    if (SUCCEEDED(IAudioEndpointVolume_GetMasterVolumeLevelScalar(v, &f))) winvol = (int)(f*100 + 0.5f);
    if (SUCCEEDED(IAudioEndpointVolume_GetMute(v, &m)) && m) winvol = 0;
    IAudioEndpointVolume_Release(v);
}
/* instalar o VB-CABLE costuma trocar a saida do Windows para ele, e a pessoa fica sem som */
static void le_padrao(void) {
    IMMDeviceEnumerator *e = NULL; IMMDevice *d = NULL; WCHAR *id = NULL; som_cabo = FALSE; if (cable < 0) return;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void**)&e))) return;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(e, eRender, eConsole, &d))) { if (SUCCEEDED(IMMDevice_GetId(d, &id))) { som_cabo = !wcscmp(id, (LPCWSTR)plays[cable].id.wasapi); CoTaskMemFree(id); } IMMDevice_Release(d); }
    IMMDeviceEnumerator_Release(e);
}
static void max_winvol(void) {
    IAudioEndpointVolume *v = endpoint(); if (!v) return;
    IAudioEndpointVolume_SetMasterVolumeLevelScalar(v, 1.0f, NULL); IAudioEndpointVolume_SetMute(v, FALSE, NULL);
    IAudioEndpointVolume_Release(v); read_winvol();
}
static void audio_stop(void) {
    closing = 1;
    if (cap_on) ma_device_uninit(&dcap);
    if (out_on) ma_device_uninit(&dout);
    cap_on = out_on = FALSE; closing = 0; restart_req = 0;
}
static void audio_start(void) {
    audio_stop(); enumerate();
    nblk = 0; ring.r = ring.w = 0; primed = FALSE; lvl_in = lvl_out = -60; cap_err = FALSE;
    if (cable >= 0) {
        ma_device_config c = ma_device_config_init(ma_device_type_playback);
        c.playback.pDeviceID = &plays[cable].id; c.playback.format = ma_format_f32; c.playback.channels = 2;
        c.sampleRate = SR; c.periodSizeInMilliseconds = 10; c.dataCallback = on_out; c.notificationCallback = on_note;
        c.wasapi.usage = ma_wasapi_usage_pro_audio;
        if (ma_device_init(&ctx, &c, &dout) == MA_SUCCESS) { if (ma_device_start(&dout) == MA_SUCCESS) out_on = TRUE; else ma_device_uninit(&dout); }
    }
    if (cur >= 0) {
        ma_device_config c = ma_device_config_init(ma_device_type_capture);
        c.capture.pDeviceID = &caps[cur].id; c.capture.format = ma_format_f32; c.capture.channels = 1;
        c.sampleRate = SR; c.periodSizeInMilliseconds = 10; c.dataCallback = on_cap; c.notificationCallback = on_note;
        c.wasapi.usage = ma_wasapi_usage_pro_audio;
        if (ma_device_init(&ctx, &c, &dcap) == MA_SUCCESS) { if (ma_device_start(&dcap) == MA_SUCCESS) cap_on = TRUE; else ma_device_uninit(&dcap); }
        if (!cap_on) cap_err = TRUE;
    }
    read_winvol(); le_padrao();
}
static void wav(const WCHAR *name, const float *x) {
    WCHAR p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, name); FILE *f = _wfopen(p, L"wb"); if (!f) return;
    DWORD n = TSEC*SR, h[11] = {0x46464952, 36+n*2, 0x45564157, 0x20746d66, 16, 0x00010001, SR, SR*2, 0x00100002, 0x61746164, n*2};
    fwrite(h, 1, 44, f);
    for (DWORD i = 0; i < n; i++) { float v = x[i]*32767; short s = (short)(v > 32767 ? 32767 : v < -32768 ? -32768 : v); fwrite(&s, 2, 1, f); }
    fclose(f);
}
static void test_play(LONG ini_, LONG fim) {
    ma_device_config c = ma_device_config_init(ma_device_type_playback); ma_device_info *pi = NULL; ma_uint32 np = 0; int pick = -1;
    /* nunca toca o teste dentro do cabo virtual */
    if (ma_context_get_devices(&ctx, &pi, &np, NULL, NULL) == MA_SUCCESS)
        for (int pass = 0; pass < 2 && pick < 0; pass++) for (ma_uint32 i = 0; i < np; i++)
            if (!strstr(pi[i].name, "CABLE") && !strstr(pi[i].name, "VB-Audio") && (pass || pi[i].isDefault)) { pick = (int)i; break; }
    tpos = ini_; tfim = fim; if (pick < 0) { tstate = 0; return; }
    ma_device_id id = pi[pick].id; c.playback.pDeviceID = &id; c.playback.format = ma_format_f32; c.playback.channels = 2; c.sampleRate = SR; c.dataCallback = on_test;
    if (ma_device_init(&ctx, &c, &dtest) != MA_SUCCESS) { tstate = 0; return; }
    test_on = TRUE; tstate = 3; if (ma_device_start(&dtest) != MA_SUCCESS) tstate = 4;
}

#define T_DEP (TSEC*SR + SR/2)      /* onde comeca o "depois" */
#define T_FIM (2*TSEC*SR + SR/2)

/* ------------------------------------------------ configuracao */
static float rd(const WCHAR *k, float d) { WCHAR b[32], e[32]; swprintf(e, 32, L"%d", (int)(d*100+.5f)); GetPrivateProfileStringW(L"voz", k, e, b, 32, ini); return _wtoi(b)/100.0f; }
static void wr(const WCHAR *k, float v) { WCHAR b[32]; swprintf(b, 32, L"%d", (int)(v*100+.5f)); WritePrivateProfileStringW(L"voz", k, b, ini); }
#define RUNKEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
static float clampf1(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static void load_cfg(void) {
    SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, dir); wcscat(dir, L"\\LinhartyVoz"); CreateDirectoryW(dir, NULL);
    _snwprintf(ini, MAX_PATH, L"%ls\\config.ini", dir);
    /* UTF-16 para aceitar nomes com acento */
    if (GetFileAttributesW(ini) == INVALID_FILE_ATTRIBUTES) { FILE *f = _wfopen(ini, L"wb"); if (f) { fwrite(L"\xFEFF[voz]\r\n", 2, 8, f); fclose(f); } }
    GetPrivateProfileStringW(L"voz", L"mic", L"", want_mic, 256, ini);
    /* a 1.3 refez as regulagens: valores antigos nao servem mais, so o perfil e as escolhas ficam */
    BOOL v3 = rd(L"versao", 1) > 2.5f;
    if (v3) { P.volume = clampf1(rd(L"volume", P.volume), 0, 1); P.noise = clampf1(rd(L"ruido", P.noise), 0, 1); P.echo = clampf1(rd(L"eco", P.echo), 0, 1);
        P.tone = clampf1(rd(L"timbre", P.tone), 0, 1); P.shine = clampf1(rd(L"brilho", P.shine), 0, 1); P.power = clampf1(rd(L"potencia", P.power), 0, 1); P.bass = clampf1(rd(L"grave", P.bass), 0, 1); }
    P.voice = (int)clampf1(rd(L"estilo", 0), 0, 2); enabled = rd(L"ligado", 1) > 0.5f;
    told_tray = rd(L"bandeja", 0) > 0.5f;
    P.longe = rd(L"distancia", 1) > 0.5f;
    WCHAR b[600]; float pr[NBANDS]; int n = 0; GetPrivateProfileStringW(L"voz", L"perfil", L"", b, 600, ini);
    WCHAR *q = b; while (*q && n < NBANDS) { WCHAR *e; float v = (float)wcstod(q, &e); if (e == q) break; pr[n++] = powf(10, v/10); q = *e ? e+1 : e; }
    if (n == NBANDS && v3) dsp_set_profile(dsp, pr);
    HKEY k; if (!RegOpenKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, KEY_READ, &k)) { autostart = !RegQueryValueExW(k, L"LinhartyVoz", 0, 0, 0, 0); RegCloseKey(k); }
}
static void save_cfg(void) {
    WritePrivateProfileStringW(L"voz", L"mic", want_mic, ini);
    wr(L"volume", P.volume); wr(L"ruido", P.noise); wr(L"eco", P.echo); wr(L"timbre", P.tone); wr(L"brilho", P.shine);
    wr(L"estilo", (float)P.voice); wr(L"potencia", P.power); wr(L"distancia", (float)P.longe); wr(L"grave", P.bass); wr(L"versao", 3); wr(L"ligado", (float)enabled); wr(L"bandeja", (float)told_tray);
    { WCHAR z[120]; swprintf(z, 120, L"%ls rede=%d ms=%.1f pico=%.1f lento=%d erro=%d plugins=%.2f", VERSAO, dsp ? dsp_using_nn(dsp) : 0, rede_ms, rede_pico, (int)q_lento, (int)q_erro, fx_ms); WritePrivateProfileStringW(L"voz", L"diag", z, ini); }
    float pr[NBANDS]; if (dsp && dsp_get_profile(dsp, pr)) { WCHAR b[600] = L""; for (int i = 0; i < NBANDS; i++) { WCHAR t[24]; swprintf(t, 24, L"%d,", (int)(10*log10f(pr[i]+1e-9f))); wcscat(b, t); }
        WritePrivateProfileStringW(L"voz", L"perfil", b, ini); }
}
static void set_auto(BOOL on) {
    HKEY k; if (RegCreateKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, 0, 0, KEY_WRITE, 0, &k, 0)) return;
    if (on) { WCHAR p[MAX_PATH], c[MAX_PATH+16]; GetModuleFileNameW(NULL, p, MAX_PATH); _snwprintf(c, MAX_PATH+16, L"\"%ls\" --bandeja", p); RegSetValueExW(k, L"LinhartyVoz", 0, REG_SZ, (BYTE*)c, (DWORD)(wcslen(c)+1)*2); }
    else RegDeleteValueW(k, L"LinhartyVoz");
    RegCloseKey(k); autostart = on;
}

/* ------------------------------------------------ desenho */
#define BG   0xFF111113
#define CARD 0xFF1A1A1D
#define LINE 0xFF2C2C31
#define TXT  0xFFF3F3F5
#define DIM  0xFF9C9CA4
#define ACC  0xFFEDEDF0
#define OKC  0xFF5AC98B
#define WARN 0xFFFFC457
static GP g, famR, famB;
static void box(float x, float y, float w, float h, float r, ARGB c) {
    GP p, b; if (w <= 0) return; if (r*2 > h) r = h/2; if (r*2 > w) r = w/2;
    x*=S; y*=S; w*=S; h*=S; r*=S; float d = r*2; if (d < 1) d = 1;
    GdipCreatePath(0, &p); GdipAddPathArc(p,x,y,d,d,180,90); GdipAddPathArc(p,x+w-d,y,d,d,270,90);
    GdipAddPathArc(p,x+w-d,y+h-d,d,d,0,90); GdipAddPathArc(p,x,y+h-d,d,d,90,90); GdipClosePathFigure(p);
    GdipCreateSolidFill(c, &b); GdipFillPath(g, b, p); GdipDeleteBrush(b); GdipDeletePath(p);
}
static void dot(float x, float y, float r, ARGB c) { GP b; GdipCreateSolidFill(c, &b); GdipFillEllipse(g, b, (x-r)*S, (y-r)*S, 2*r*S, 2*r*S); GdipDeleteBrush(b); }
static void tick(float a, float b, float c, float d, float e, float f, float w, ARGB k) { GP p; GdipCreatePen1(k, w*S, 2, &p); GdipDrawLine(g, p, a*S, b*S, c*S, d*S); GdipDrawLine(g, p, c*S, d*S, e*S, f*S); GdipDeletePen(p); }
/* al: 0 esquerda 1 centro 2 direita */
static void text(const WCHAR *s, float x, float y, float w, float h, float sz, BOOL bold, ARGB c, int al) {
    GP f, sf, b; RF r = {x*S, y*S, w*S, h*S};
    GdipCreateFont(bold ? famB : famR, sz*S, 0, 2, &f); GdipCreateStringFormat(0, 0, &sf);
    GdipSetStringFormatAlign(sf, al); GdipSetStringFormatLineAlign(sf, 1); GdipSetStringFormatTrimming(sf, 3);
    if (h < sz*2.2f) GdipSetStringFormatFlags(sf, 0x1000);
    GdipCreateSolidFill(c, &b); GdipDrawString(g, s, -1, f, &r, sf, b);
    GdipDeleteBrush(b); GdipDeleteStringFormat(sf); GdipDeleteFont(f);
}
enum { I_NONE, I_TOGGLE, I_MIC, I_VOL, I_V0, I_V1, I_V2, I_S0, I_S1, I_S2, I_S3, I_S4, I_S5, I_S6, I_FAR, I_TEST, I_OPEN, I_RELEARN, I_AUTO, I_CABLE, I_UPD, I_FX, I_OUVA, I_OUVD, I_MENU, I_SOM, I_FAD, I_E0, I_P0 = I_E0 + 8, I_N = I_P0 + 8 };
static struct { float x, y, w, h; } hit[I_N]; static int hot, drag, foc;
static void area(int i, float x, float y, float w, float h) { hit[i].x = x; hit[i].y = y; hit[i].w = w; hit[i].h = h; }
static void button(int id, const WCHAR *s, float x, float y, float w, float h, BOOL pri) {
    area(id, x, y, w, h); box(x, y, w, h, 10, pri ? (hot == id ? 0xFFFFFFFF : 0xFFEDEDF0) : (hot == id ? 0xFF34343A : 0xFF26262A));
    text(s, x, y+1, w, h, 12.5f, TRUE, pri ? 0xFF111113 : TXT, 1);
}
static const WCHAR *SN[7] = {L"Volume", L"Potência", L"Grave", L"Tirar ruído", L"Tirar eco", L"Corrigir timbre", L"Brilho"};
static float sget(int i) { return i == 0 ? P.volume : i == 1 ? P.power : i == 2 ? P.bass : i == 3 ? P.noise : i == 4 ? P.echo : i == 5 ? P.tone : P.shine; }
static void sset(int i, float v) { v = clampf1(v, 0, 1); if (i == 0) P.volume = v; else if (i == 1) P.power = v; else if (i == 2) P.bass = v; else if (i == 3) P.noise = v; else if (i == 4) P.echo = v; else if (i == 5) P.tone = v; else P.shine = v; }
#include "plug.h"
static const float DEF[7] = {0.6f, 0.2f, 0.15f, 0.8f, 0.4f, 0.6f, 0.1f};
static float ax, ay, av, esc = 170;   /* inicio do arrasto */
static void contorno(float x, float y, float w, float h, float r, float e, ARGB c) {
    GP p, n; x*=S; y*=S; w*=S; h*=S; r*=S; float d = r*2 > h ? h : r*2; GdipCreatePath(0, &p); GdipAddPathArc(p,x,y,d,d,180,90); GdipAddPathArc(p,x+w-d,y,d,d,270,90);
    GdipAddPathArc(p,x+w-d,y+h-d,d,d,0,90); GdipAddPathArc(p,x,y+h-d,d,d,90,90); GdipClosePathFigure(p); GdipCreatePen1(c, e*S, 2, &n); GdipDrawPath(g, n, p); GdipDeletePen(n); GdipDeletePath(p);
}
/* letras espacadas, como rotulo de equipamento; al: 0 esquerda 1 centro */
static void rotulo(const WCHAR *s, float x, float y, float sz, float esp, BOOL bold, ARGB c, int al) {
    GP f, sf, b; int n = (int)wcslen(s); float w[40], t = 0; RF r = {0, 0, 4000, 4000}, o; if (n > 40) n = 40;
    GdipCreateFont(bold ? famB : famR, sz*S, 0, 2, &f); GdipStringFormatGetGenericTypographic(&sf); GdipCreateSolidFill(c, &b);
    for (int i = 0; i < n; i++) { if (s[i] == ' ') w[i] = sz*0.3f*S; else { GdipMeasureString(g, s + i, 1, f, &r, sf, &o, NULL, NULL); w[i] = o.W; } t += w[i] + (i < n-1 ? esp*S : 0); }
    x = x*S - (al ? t/2 : 0); for (int i = 0; i < n; i++) { RF q = {x, y*S, 4000, 4000}; GdipDrawString(g, s + i, 1, f, &q, sf, b); x += w[i] + esp*S; }
    GdipDeleteBrush(b); GdipDeleteFont(f);
}
static void disco(float x, float y, float r, ARGB c1, ARGB c2) { PF a = {x*S, (y-r)*S - 1}, z = {x*S, (y+r)*S + 1}; GP b; GdipCreateLineBrush(&a, &z, c1, c2, 3, &b); GdipFillEllipse(g, b, (x-r)*S, (y-r)*S, 2*r*S, 2*r*S); GdipDeleteBrush(b); }
static void halo(float x, float y, float r, ARGB c) { GP p, b; ARGB z = c & 0xFFFFFF; int n = 1; GdipCreatePath(0, &p); GdipAddPathEllipse(p, (x-r)*S, (y-r)*S, 2*r*S, 2*r*S); GdipCreatePathGradientFromPath(p, &b); GdipSetPathGradientCenterColor(b, c); GdipSetPathGradientSurroundColorsWithCount(b, &z, &n); GdipFillPath(g, b, p); GdipDeleteBrush(b); GdipDeletePath(p); }
static void led(float x, float y, ARGB c) { halo(x, y, 9, (c & 0xFFFFFF) | 0x70000000); dot(x, y, 3.2f, c); }
/* botao giratorio: r = raio da tampa, n = pontos de luz em volta */
static void giro(int i, const WCHAR *nome, float x, float y, float r, int n, float yr) {
    WCHAR b[16]; float v = sget(i), an = r + (r > 40 ? 17 : r > 25 ? 12 : 9), pt = r > 40 ? 2.3f : r > 25 ? 1.9f : 1.6f; BOOL on = hot == I_S0+i || drag == I_S0+i || foc == I_S0+i;
    area(I_S0+i, x-an-5, y-an-5, 2*an+10, yr+38-(y-an-5));
    for (int k = 0; k < n; k++) { float f = (float)k/(n-1), a = (135 + 270*f)*0.0174533f, px = x + an*cosf(a), py = y + an*sinf(a); BOOL l = f <= v + 0.001f && v > 0.004f;
        if (l && enabled) halo(px, py, pt*3.0f, 0x40FFFFFF); dot(px, py, pt, !l ? 0xFF34343A : enabled ? ACC : 0xFF77777F); }
    { float a = (135 + 270*DEF[i])*0.0174533f, q = an + (r > 40 ? 8 : 6); dot(x + q*cosf(a), y + q*sinf(a), 1, 0xFF77777F); }   /* marca do padrao */
    halo(x, y + r*0.28f, r*1.28f, 0xFF000000); disco(x, y, r, on ? 0xFF6A6A72 : 0xFF4A4A50, 0xFF0B0B0C); disco(x, y, r*0.945f, on ? 0xFF333338 : 0xFF2B2B2F, 0xFF161618);
    { float a = (135 + 270*v)*0.0174533f, c = cosf(a), z = sinf(a); GP p; GdipCreatePen1(0xFFFFFFFF, (r > 40 ? 3.2f : r > 25 ? 2.6f : 2.1f)*S, 2, &p); GdipSetPenStartCap(p, 2); GdipSetPenEndCap(p, 2); GdipDrawLine(g, p, (x+c*r*0.58f)*S, (y+z*r*0.58f)*S, (x+c*r*0.84f)*S, (y+z*r*0.84f)*S); GdipDeletePen(p); }
    rotulo(nome, x, r > 40 ? yr-1.2f : yr, r > 40 ? 11.5f : 10, r > 40 ? 2 : 1.2f, TRUE, on ? TXT : 0xFFCFCFD4, 1); swprintf(b, 16, L"%d%%", (int)lroundf(v*100)); text(b, x-40, yr+15, 80, 20, r > 40 ? 15 : 12, r > 40, on || r > 40 ? TXT : DIM, 1);
}
/* ajustes menores: tampa clara chapada com arco em volta */
static void arco(float x, float y, float r, float a, float w, float e, ARGB c) { GP p; if (w < 0.5f) return; GdipCreatePen1(c, e*S, 2, &p); GdipDrawArc(g, p, (x-r)*S, (y-r)*S, 2*r*S, 2*r*S, a, w); GdipDeletePen(p); }
static void chato(int i, const WCHAR *nome, float x, float y, float r, float yr) {
    WCHAR b[16]; float v = sget(i), an = r + 6.5f; BOOL on = hot == I_S0+i || drag == I_S0+i || foc == I_S0+i; ARGB c = !enabled ? 0xFF85858C : on ? 0xFFFFFFFF : 0xFFE6E6E9;
    area(I_S0+i, x-an-8, y-an-5, 2*an+16, yr+36-(y-an-5)); arco(x, y, an, 135, 270, 4, 0xFF39393E); arco(x, y, an, 135, 270*v, 4, c); dot(x, y, r, c);
    { float a = (135 + 270*v)*0.0174533f, k = cosf(a), z = sinf(a); GP p; GdipCreatePen1(0xFF111113, 2.6f*S, 2, &p); GdipDrawLine(g, p, (x+k*r*0.5f)*S, (y+z*r*0.5f)*S, (x+k*r*0.92f)*S, (y+z*r*0.92f)*S); GdipDeletePen(p); }
    rotulo(nome, x, yr, 10, 1.2f, TRUE, on ? TXT : 0xFFCFCFD4, 1); swprintf(b, 16, L"%d%%", (int)lroundf(v*100)); text(b, x-40, yr+15, 80, 20, 12, FALSE, on ? TXT : DIM, 1);
}
static void forca(float x, float y, ARGB c) { arco(x, y, 5, -50, 280, 1.7f, c); GP p; GdipCreatePen1(c, 1.7f*S, 2, &p); GdipDrawLine(g, p, x*S, (y-7)*S, x*S, (y-1)*S); GdipDeletePen(p); }
static void chavinha(float x, float y, BOOL on, float k) { float w = 46*k, h = 26*k; box(x, y, w, h, h/2, on ? ACC : 0xFF34343A); dot(on ? x+w-h/2 : x+h/2, y+h/2, h/2-3, on ? 0xFF111113 : 0xFFB9B9C0); }
static void seta(float x, float y, BOOL esq, ARGB c) { if (esq) tick(x+3, y-5, x-2, y, x+3, y+5, 2, c); else tick(x-3, y-5, x+2, y, x-3, y+5, 2, c); }
static const WCHAR *DICA[7] = {L"O quanto te ouvem", L"Voz mais cheia e firme", L"Mais corpo na voz", L"Tira chiado e barulho", L"Menos som do quarto", L"Equilibra a sua voz", L"Realça os agudos"};
/* parte parada da tela: so e' redesenhada quando algo muda */
static void paint(HDC dc) {
    WCHAR b[200]; memset(hit, 0, sizeof hit); GdipCreateFromHDC(dc, &g); GdipSetSmoothingMode(g, 4); GdipSetTextRenderingHint(g, 4);
    { PF a = {0, -1}, z = {0, (H0+1)*S}; GP q; GdipCreateLineBrush(&a, &z, 0xFF1C1C1F, 0xFF0C0C0D, 3, &q); GP p2; GdipCreatePath(0, &p2); GdipAddPathArc(p2,-9,-9,4,4,180,90); GdipAddPathArc(p2,(W0+9)*S,-9,4,4,270,90); GdipAddPathArc(p2,(W0+9)*S,(H0+9)*S,4,4,0,90); GdipAddPathArc(p2,-9,(H0+9)*S,4,4,90,90); GdipClosePathFigure(p2); GdipFillPath(g, q, p2); GdipDeletePath(p2); GdipDeleteBrush(q); }
    /* visor */
    box(14, 14, 486, 196, 14, 0xFF070708); contorno(14.5f, 14.5f, 485, 195, 14, 1, 0xFF242428);
    rotulo(L"LINVOICE", 32, 29, 13.5f, 2.6f, TRUE, TXT, 0);
    const WCHAR *st; ARGB sc = 0xFF77777F; BOOL aviso = TRUE;
    if (cap_err) st = L"Não consegui abrir o microfone", sc = WARN; else if (cur < 0) st = L"Nenhum microfone encontrado", sc = WARN;
    else if (!out_on) st = L"Falta um passo: o microfone virtual", sc = WARN; else if (som_cabo) st = L"O som do Windows foi para o CABLE: arrumar", sc = WARN, area(I_SOM, 24, 49, 340, 28); else if (!enabled) st = L"Desligado: passando o som original";
    else if (!dsp_using_nn(dsp)) st = rede ? L"PC pesado: limpeza simples por uns segundos" : L"A rede de voz não abriu: limpeza simples", sc = WARN;
    else if (winvol >= 0 && winvol < 95) { swprintf(b, 200, L"Windows em %d%% do volume: pôr em 100%%", winvol); st = b; sc = WARN; area(I_VOL, 24, 49, 320, 28); }
    else st = L"Tratando sua voz", sc = OKC, aviso = FALSE;
    { int k = drag ? drag : hot ? hot : foc; WCHAR d[120]; led(38, 62, sc); if (!aviso && k >= I_S0 && k <= I_S6) { swprintf(d, 120, L"%ls: %ls", SN[k-I_S0], DICA[k-I_S0]); text(d, 48, 52, 340, 20, 12.5f, FALSE, TXT, 0); } else text(st, 48, 52, 340, 20, 12.5f, FALSE, sc == WARN ? WARN : DIM, 0); }
    if (!out_on && cable < 0) { static const WCHAR *q[3] = {L"Baixe o VB-CABLE, que é grátis, e extraia o .zip", L"Abra o VBCABLE_Setup_x64 como administrador", L"Reinicie o PC. O LinVoice acha ele sozinho"};
        for (int i = 0; i < 3; i++) { float y = 94 + i*24.0f; WCHAR nn[2] = {(WCHAR)('1' + i), 0}; dot(42, y, 9, 0xFF2B2B2F); text(nn, 32, y-10, 20, 20, 11, TRUE, TXT, 1); text(q[i], 60, y-11, 330, 22, 12.5f, FALSE, 0xFFCFCFD4, 0); }
        button(I_CABLE, L"Baixar", 400, 103, 84, 30, TRUE); }
    area(I_MENU, 394, 23, 36, 32); if (hot == I_MENU) box(396, 25, 32, 28, 8, 0xFF26262A); for (int i = 0; i < 3; i++) dot(405 + i*7.0f, 39, 1.7f, hot == I_MENU ? TXT : DIM);
    area(I_TOGGLE, 434, 21, 54, 36); chavinha(438, 26, enabled, 1);
    box(30, 168, 454, 1, 0.5f, 0xFF1F1F23); area(I_MIC, 20, 171, 380, 36); text(cur >= 0 ? caps[cur].name : L"Escolher microfone", 32, 178, 330, 22, 12.5f, FALSE, hot == I_MIC ? TXT : 0xFFCFCFD4, 0);
    { float w = 0; GP f, sf; RF r = {0, 0, 4000, 4000}, o; GdipCreateFont(famR, 12.5f*S, 0, 2, &f); GdipStringFormatGetGenericTypographic(&sf); GdipMeasureString(g, cur >= 0 ? caps[cur].name : L"Escolher microfone", -1, f, &r, sf, &o, NULL, NULL); w = o.W/S; GdipDeleteFont(f); if (w > 322) w = 322; tick(44+w, 187, 48.5f+w, 191.5f, 53+w, 187, 1.8f, hot == I_MIC ? TXT : DIM); }
    /* estilo */
    static const WCHAR *vn[3] = {L"NATURAL", L"RÁDIO", L"JOGO"}; box(14, 222, 486, 38, 11, 0xFF0A0A0B); contorno(14.5f, 222.5f, 485, 37, 11, 1, 0xFF222226);
    for (int i = 0; i < 3; i++) { float x = 18 + i*159.3f; BOOL on = P.voice == i; area(I_V0+i, x, 226, 159.3f, 30);
        if (on) box(x, 226, 159.3f, 30, 8, 0xFFEDEDF0); else if (hot == I_V0+i) box(x, 226, 159.3f, 30, 8, 0xFF1F1F23); rotulo(vn[i], x+79.6f, 233.5f, 11, 1.8f, TRUE, on ? 0xFF111113 : DIM, 1); }
    /* o essencial, grande; o resto, pequeno */
    giro(3, L"TIRAR RUÍDO", 96, 358, 35, 19, 414); giro(0, L"VOLUME", 257, 345, 54, 27, 414); giro(2, L"GRAVE", 418, 358, 35, 19, 414);
    box(14, 466, 486, 106, 14, 0xFF151517); contorno(14.5f, 466.5f, 485, 105, 14, 1, 0xFF202024);
    chato(1, L"POTÊNCIA", 74.7f, 503, 15, 534); chato(4, L"TIRAR ECO", 196.2f, 503, 15, 534); chato(5, L"TIMBRE", 317.8f, 503, 15, 534); chato(6, L"BRILHO", 439.3f, 503, 15, 534);
    /* nivel: barras desenhadas em onda() */
    box(514, 14, 232, 196, 14, 0xFF151517); contorno(514.5f, 14.5f, 231, 195, 14, 1, 0xFF202024);
    rotulo(L"ENTRADA", 568, 182, 9.5f, 1.2f, TRUE, DIM, 1); rotulo(L"SAÍDA", 682, 182, 9.5f, 1.2f, TRUE, TXT, 1); box(629, 30, 1, 164, 0.5f, 0xFF242428);
    /* efeitos */
    box(514, 222, 232, 266, 14, 0xFF151517); contorno(514.5f, 222.5f, 231, 265, 14, 1, 0xFF202024);
    area(I_FAD, 658, 34, 48, 146); area(I_FX, 518, 225, 224, 30); rotulo(L"EFEITOS", 530, 234, 10.5f, 1.6f, TRUE, TXT, 0); text(fx_lento ? L"pesados: pausados" : fx_on ? L"Organizar" : L"desligados", 610, 230, 112, 22, 11.5f, FALSE, hot == I_FX ? TXT : fx_lento ? WARN : DIM, 2); seta(732, 241, FALSE, hot == I_FX ? TXT : DIM);
    for (int i = 0; i <= nslot && i < 8; i++) { float y = 258 + i*28.2f; int e = I_E0+i, q = I_P0+i;
        if (i == nslot) { area(I_P0+7, 522, y, 216, 25.5f); box(522, y, 216, 25.5f, 6, hot == I_P0+7 ? 0xFF34343A : 0xFF222226); tick(626, y+12.7f, 634, y+12.7f, 634, y+12.7f, 1.6f, DIM); tick(630, y+8.7f, 630, y+16.7f, 630, y+16.7f, 1.6f, DIM); break; }
        BOOL v = slots[i].on && fx_on && !fx_lento; area(e, 522, y, 30, 25.5f); area(q, 552, y, 186, 25.5f);
        box(522, y, 216, 25.5f, 6, hot == q || hot == e ? 0xFF26262A : 0xFF1B1B1E); box(551, y, 1, 25.5f, 0.5f, 0xFF111113); forca(536.5f, y+13.2f, hot == e ? 0xFFFFFFFF : v ? 0xFFEDEDF0 : 0xFF55555C);
        text(slots[i].nome, 560, y+2, 154, 22, 12, FALSE, slots[i].falhou ? WARN : v ? TXT : 0xFF85858C, 0); box(721, y+10, 9, 1.5f, 0.7f, 0xFF77777F); box(721, y+14, 9, 1.5f, 0.7f, 0xFF77777F); }
    /* distancia, gravar e comparar */
    area(I_FAR, 514, 498, 232, 34); box(514, 498, 232, 34, 10, hot == I_FAR ? 0xFF232327 : CARD); text(L"Modo distância", 528, 504, 130, 22, 12.5f, FALSE, TXT, 0); chavinha(698, 505, P.longe, 0.78f);
    WCHAR t[80] = L"Gravar e comparar"; BOOL toca = tstate >= 3;
    if (tstate == 1) { int q = TSEC - tpos/SR; if (q < 1) q = 1; swprintf(t, 80, L"Fale normal… %d", q); } else if (tstate == 2) wcscpy(t, L"Preparando…"); else if (toca) wcscpy(t, L"Parar"); else if (has_rec) wcscpy(t, L"Gravar");
    if (!has_rec || tstate == 1 || tstate == 2) button(I_TEST, t, 514, 538, 232, 34, TRUE);
    else { BOOL d = tpos >= T_DEP; button(I_TEST, t, 514, 538, 76, 34, TRUE); button(I_OUVA, L"Antes", 594, 538, 74, 34, FALSE); button(I_OUVD, L"Depois", 672, 538, 74, 34, FALSE); if (toca) contorno(d ? 673 : 595, 539, 72, 32, 9, 1.6f, ACC); }
    /* rodape */
    led(24, 594, out_on ? OKC : WARN);
    if (out_on) text(L"No Discord e no jogo, escolha o microfone CABLE Output", 34, 583, 400, 22, 12, FALSE, DIM, 0); else { text(cable < 0 ? L"Falta instalar o VB-CABLE" : L"O VB-CABLE está instalado", 34, 583, 170, 22, 12, FALSE, WARN, 0); if (cable >= 0) text(L"(não abriu: reinicie o PC)", 196, 583, 220, 22, 12, FALSE, DIM, 0); }
    { LONG u = upd; WCHAR z[80]; ARGB c = DIM; area(I_UPD, 590, 578, 158, 32);
      if (u == U_NOVA || u == U_BAIXA) { if (u == U_NOVA) swprintf(z, 80, L"Atualizar para %ls", upd_v); else swprintf(z, 80, upd_pct < 100 ? L"Baixando… %d%%" : L"Instalando…", (int)upd_pct); button(I_UPD, z, 590, 579, 156, 29, TRUE); }
      else { if (u == U_PROCURA) wcscpy(z, L"Procurando…"); else if (u == U_IGUAL && upd_manual) wcscpy(z, L"Está atualizado"); else if (u == U_SEMREDE && upd_manual) wcscpy(z, L"Nada encontrado"); else if (u == U_ERRO) wcscpy(z, L"Falhou, tentar de novo"), c = WARN; else swprintf(z, 80, L"%ls · atualizar", VERSAO);
        text(z, 584, 583, 160, 22, 11.5f, FALSE, hot == I_UPD ? TXT : c, 2); } }
    if (foc && hit[foc].w > 0 && !(foc >= I_S0 && foc <= I_S6)) contorno(hit[foc].x-1, hit[foc].y-1, hit[foc].w+2, hit[foc].h+2, 10, 2, 0xFFFFFFFF);
    GdipDeleteGraphics(g);
}
/* canal: duas barras brancas finas, com o pico marcado */
static void canal(float x, float db, float *pico, ARGB c) {
    float v = (db + 60)/57; v = v < 0 ? 0 : v > 1 ? 1 : v; *pico = v > *pico ? v : *pico - 0.006f; if (*pico < 0) *pico = 0;
    for (int i = 0; i < 2; i++) { float q = x + (i ? 3 : -8); box(q, 42, 5, 130, 1.5f, 0xFF0A0A0B); if (v > 0.01f) box(q, 42 + 130*(1-v), 5, 130*v, 1.5f, c); if (*pico > 0.02f) box(q, 42 + 129*(1-*pico), 5, 1.4f, 0.5f, 0xFF9C9CA4); }
}
static void onda(HDC dc) {
    WCHAR b[16]; static float p1, p2; GdipCreateFromHDC(dc, &g); GdipSetSmoothingMode(g, 4); GdipSetTextRenderingHint(g, 4);
    if (out_on || cable >= 0) for (int i = 0; i < 2; i++) { float v = ((i ? vu_out : vu_in) + 60)/57, y = 104 + i*29.0f, pk = i ? p2 : p1; v = v < 0 ? 0 : v > 1 ? 1 : v;
        text(i ? L"Saiu" : L"Entrou", 32, y-10, 60, 20, 12.5f, FALSE, i ? TXT : DIM, 0); box(92, y-4, 392, 8, 4, 0xFF1E1E21);
        if (v > 0.02f) box(92, y-4, 392*v, 8, 4, i && enabled ? 0xFFEDEDF0 : 0xFF77777F); if (pk > v + 0.01f) box(91 + 392*pk, y-4, 2, 8, 1, 0xFF9C9CA4); }
    canal(568, vu_in, &p1, 0xFF8A8A92); canal(682, vu_out, &p2, enabled ? 0xFFFFFFFF : 0xFF8A8A92);
    { static const int D[4] = {-6, -18, -30, -48}; for (int i = 0; i < 4; i++) { float y = 42 + 130*(1 - (D[i]+60)/57.0f); swprintf(b, 16, L"%d", -D[i]); text(b, 696, y-8, 30, 16, 9.5f, FALSE, 0xFF77777F, 0); text(b, 520, y-8, 30, 16, 9.5f, FALSE, 0xFF77777F, 2); } }
    { float y = 42 + 130*(1 - P.volume); box(664, y-5.5f, 36, 11, 3, 0xFF050506); box(664.8f, y-5, 34.4f, 9.6f, 2.5f, hot == I_FAD || drag == I_S0 ? 0xFF6A6A72 : 0xFF47474D); box(666, y-0.7f, 32, 1.4f, 0.5f, 0xFFF3F3F5); }   /* fader = volume */
    swprintf(b, 16, L"%+d dB", (int)lroundf(shown_gain)); text(b, 410, 178, 74, 22, 12.5f, TRUE, TXT, 2);
    GdipDeleteGraphics(g);
}
/* retrato do que aparece na parte parada */
static BOOL mudou(void) {
    struct { DspParams p; float s; LONG v[30]; } a; static struct { char c[sizeof a]; } u; memset(&a, 0, sizeof a); memcpy(&a.p, (void*)&P, sizeof P); a.s = S; int k = 0, n = 0; for (int i = 0; i < nslot; i++) n += slots[i].on;
    LONG m = 0; for (int i = 0; i < nslot; i++) m = m*4 + slots[i].on + 2*slots[i].falhou;
    LONG x[] = {som_cabo, cable, m, hot, drag, foc, enabled, out_on, cap_err, cur, winvol, upd, upd_pct, upd_manual, tstate, tstate == 1 ? tpos/SR : tstate == 3 ? tpos >= T_DEP : 0, autostart, has_rec, n, fx_on, fx_lento, dsp_using_nn(dsp), rede != NULL, nslot};
    for (; k < (int)(sizeof x/sizeof *x); k++) a.v[k] = x[k];
    if (!memcmp(&a, &u, sizeof a)) return FALSE; memcpy(&u, &a, sizeof a); return TRUE;
}

/* ------------------------------------------------ janela */
#define WM_TRAY (WM_APP+1)
#define WM_SHOWME (WM_APP+2)
static NOTIFYICONDATAW nid; static ULONGLONG nasceu; static BOOL teste_queda, saindo, refaz; static BOOL mudou(void); static UINT taskbar_msg;
static void tray_add(void) { Shell_NotifyIconW(NIM_ADD, &nid); }
static void mic_menu(void) {
    enumerate(); HMENU m = CreatePopupMenu();
    for (int i = 0; i < ncap; i++) { WCHAR e[520]; int k = 0; for (WCHAR *s = caps[i].name; *s; s++) { if (*s == '&') e[k++] = '&'; e[k++] = *s; } e[k] = 0; AppendMenuW(m, MF_STRING | (i == cur ? MF_CHECKED : 0), 100+i, e); }
    if (!ncap) AppendMenuW(m, MF_STRING|MF_GRAYED, 1, L"Nenhum microfone encontrado");
    POINT p = {(LONG)(28*S), (LONG)(206*S)}; ClientToScreen(hw, &p);
    in_menu = TRUE; int r = TrackPopupMenu(m, TPM_RETURNCMD, p.x, p.y, 0, hw, NULL); in_menu = FALSE; DestroyMenu(m);
    if (r >= 100) { if (r-100 != cur) { relearn = 1; WritePrivateProfileStringW(L"voz", L"perfil", NULL, ini); } wcscpy(want_mic, caps[r-100].name); audio_start(); save_cfg(); }
}
static void opcoes(void) {
    HMENU m = CreatePopupMenu(); AppendMenuW(m, MF_STRING, 1, L"Voltar tudo ao padrão"); AppendMenuW(m, MF_STRING, 2, L"Reaprender minha voz"); AppendMenuW(m, MF_STRING, 3, L"Abrir pasta das gravações"); AppendMenuW(m, MF_SEPARATOR, 0, 0); AppendMenuW(m, MF_STRING | (autostart ? MF_CHECKED : 0), 4, L"Abrir junto com o Windows"); AppendMenuW(m, MF_SEPARATOR, 0, 0); AppendMenuW(m, MF_STRING, 5, L"Sobre e licenças");
    POINT p = {(LONG)(430*S), (LONG)(58*S)}; ClientToScreen(hw, &p); in_menu = TRUE; int r = TrackPopupMenu(m, TPM_RETURNCMD|TPM_RIGHTALIGN, p.x, p.y, 0, hw, NULL); in_menu = FALSE; DestroyMenu(m);
    if (r == 1) { for (int k = 0; k < 7; k++) sset(k, DEF[k]); P.longe = 1; save_cfg(); } else if (r == 2) { relearn = 1; WritePrivateProfileStringW(L"voz", L"perfil", NULL, ini); } else if (r == 3) ShellExecuteW(hw, L"open", dir, 0, 0, SW_SHOW); else if (r == 4) set_auto(!autostart); else if (r == 5) ShellExecuteW(hw, L"open", L"https://github.com/linharty/linharty-voz", 0, 0, SW_SHOW);
}
static int at(LPARAM l) { float x = GET_X_LPARAM(l)/S, y = GET_Y_LPARAM(l)/S; for (int i = 1; i < I_N; i++) if (hit[i].w > 0 && x >= hit[i].x && x < hit[i].x+hit[i].w && y >= hit[i].y && y < hit[i].y+hit[i].h) return i; return 0; }
static void show(void) { ShowWindow(hw, SW_SHOW); ShowWindow(hw, SW_RESTORE); SetForegroundWindow(hw); read_winvol(); le_padrao(); }
static void click(int i) {
    if (i == I_TOGGLE) enabled = !enabled; else if (i == I_MIC) { mic_menu(); return; } else if (i == I_VOL) max_winvol(); else if (i == I_FAR) P.longe = !P.longe; else if (i == I_FX) { fx_show(); return; } else if (i == I_UPD) { if (upd == U_NOVA) atualiza(); else procura(TRUE); return; }
    else if (i >= I_V0 && i <= I_V2) P.voice = i - I_V0;
    else if (i == I_TEST) { if (tstate == 0 && cap_on) { tpos = 0; tstate = 1; } else if (tstate == 3) tstate = 4; }
    else if (i == I_MENU) { opcoes(); return; } else if (i == I_SOM) { ShellExecuteW(hw, L"open", L"ms-settings:sound", 0, 0, SW_SHOW); return; }
    else if (i >= I_P0 && i < I_N) { if (i - I_P0 < nslot && interno(slots + i - I_P0)) { click(i - I_P0 + I_E0); return; } if (i - I_P0 < nslot) fx_painel(i - I_P0); else fx_show(); return; } else if (i >= I_E0 && i < I_P0) { if (i - I_E0 < nslot) { if (!fx_on) fx_on = 1, slots[i-I_E0].on = 0; fx_lento = 0; fx_liga(i - I_E0, !slots[i-I_E0].on); fx_save(); } return; }
    else if (i == I_OUVA || i == I_OUVD) { if (tstate == 0) { if (i == I_OUVA) test_play(0, TSEC*SR); else test_play(T_DEP, T_FIM); } else if (tstate == 3) { tfim = T_FIM; tpos = i == I_OUVA ? 0 : T_DEP; tfim = i == I_OUVA ? TSEC*SR : T_FIM; } return; }
    else if (i == I_OPEN) ShellExecuteW(hw, L"open", dir, 0, 0, SW_SHOW); else if (i == I_RELEARN) { relearn = 1; WritePrivateProfileStringW(L"voz", L"perfil", NULL, ini); return; }
    else if (i == I_AUTO) set_auto(!autostart); else if (i == I_CABLE) ShellExecuteW(hw, L"open", L"https://vb-audio.com/Cable/", 0, 0, SW_SHOW);
    save_cfg();
}
static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == taskbar_msg && m) { tray_add(); return 0; }
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r); static HDC ba, mm; static HBITMAP bb, bm; static LONG lw, la;
        if (lw != r.right || la != r.bottom) { if (ba) { DeleteDC(ba); DeleteDC(mm); DeleteObject(bb); DeleteObject(bm); } ba = CreateCompatibleDC(dc); mm = CreateCompatibleDC(dc); bb = CreateCompatibleBitmap(dc, r.right, r.bottom); bm = CreateCompatibleBitmap(dc, r.right, r.bottom); SelectObject(ba, bb); SelectObject(mm, bm); lw = r.right; la = r.bottom; refaz = TRUE; }
        if (mudou() || refaz) { refaz = FALSE; paint(ba); }
        BitBlt(mm, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right-ps.rcPaint.left, ps.rcPaint.bottom-ps.rcPaint.top, ba, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY); onda(mm);
        BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right-ps.rcPaint.left, ps.rcPaint.bottom-ps.rcPaint.top, mm, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER: {
        static int n; static LONG last; n++;
        vu_in += ((lvl_in > vu_in) ? 0.6f : 0.15f) * (lvl_in - vu_in); vu_out += ((lvl_out > vu_out) ? 0.6f : 0.15f) * (lvl_out - vu_out);
        shown_gain += 0.2f * ((enabled && cap_on ? dsp_gain_db(dsp) : 0) - shown_gain);
        if (tstate == 2) { wav(L"teste-antes.wav", recA); wav(L"teste-depois.wav", recB); has_rec = TRUE; test_play(0, T_FIM); }
        if (tstate == 4 && test_on) { ma_device_uninit(&dtest); test_on = FALSE; tstate = 0; }
        if (n % 50 == 0) { BOOL stuck = cap_on && last == ticks; last = ticks; if (!out_on && cap_on && !in_menu) { enumerate(); if (cable >= 0) restart_req = 1; }
            if (!in_menu && (restart_req || stuck || !cap_on)) { if (tstate == 1) tstate = 0; if (tstate == 0) audio_start(); } }
        if (n % 125 == 0 && IsWindowVisible(h) && !IsIconic(h)) le_padrao();
        if (n % 15000 == 0) { save_cfg(); fx_save(); }   /* o que voce muda ja e salvo na hora */
        fx_tick();
        if (teste_queda && GetTickCount64() - nasceu > 32000) RaiseException(0xE0000001, 0, 0, NULL);
        if (n == 250 || n % 540000 == 0) procura(FALSE);   /* ao abrir e a cada 6 h */
        { static LONG avisou; if (upd == U_NOVA && !avisou) { avisou = 1; if (!IsWindowVisible(h)) { nid.uFlags |= NIF_INFO; swprintf(nid.szInfoTitle, 64, L"LinVoice %ls disponível", upd_v); wcsncpy(nid.szInfo, upd_notas[0] ? upd_notas : L"Abra o programa e clique em Atualizar.", 200); Shell_NotifyIconW(NIM_MODIFY, &nid); nid.uFlags &= ~NIF_INFO; } } }
        /* atras de outra janela (jogando) redesenha pouco: a CPU fica para o jogo */
        if (IsWindowVisible(h) && !IsIconic(h) && (GetForegroundWindow() == h || n % 12 == 0)) {
            if (mudou()) refaz = TRUE, InvalidateRect(h, NULL, FALSE); else if (n % 2 == 0) { RECT q = {(LONG)(24*S), (LONG)(28*S), (LONG)(742*S), (LONG)(204*S)}; InvalidateRect(h, &q, FALSE); } }
        return 0; }
    case WM_MOUSEMOVE: if (drag) { sset(drag-I_S0, av + (ay - GET_Y_LPARAM(l)/S + (esc > 150 ? GET_X_LPARAM(l)/S - ax : 0))/esc); InvalidateRect(h, 0, 0); } else { int o = at(l); if (o != hot) { hot = o; InvalidateRect(h, 0, 0); } TRACKMOUSEEVENT t = {sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t); } return 0;
    case WM_MOUSELEAVE: hot = 0; return 0;
    case WM_SETCURSOR: if (LOWORD(l) == HTCLIENT) { SetCursor(LoadCursor(NULL, hot ? IDC_HAND : IDC_ARROW)); return TRUE; } break;
    case WM_LBUTTONDBLCLK: { int i = at(l); if (i == I_FAD) i = I_S0; if (i >= I_S0 && i <= I_S6) { sset(i-I_S0, DEF[i-I_S0]); save_cfg(); InvalidateRect(h, 0, 0); return 0; } }   /* dois cliques: padrao */
    /* fallthrough */
    case WM_LBUTTONDOWN: { int i = at(l); foc = 0; esc = 170; if (i == I_FAD) { i = I_S0; esc = 130; } if (i >= I_S0 && i <= I_S6) { drag = i; SetCapture(h); ax = GET_X_LPARAM(l)/S; ay = GET_Y_LPARAM(l)/S; av = sget(i-I_S0); } else if (i) click(i); InvalidateRect(h, 0, 0); return 0; }
    case WM_LBUTTONUP: if (drag) { drag = 0; ReleaseCapture(); save_cfg(); } return 0;
    case WM_CAPTURECHANGED: drag = 0; return 0;
    case WM_KEYDOWN: {   /* teclado: Tab anda, setas mexem, Enter aciona, Esc volta */
        if (w == VK_TAB) { int d = GetKeyState(VK_SHIFT) < 0 ? -1 : 1, o = foc; float best = 1e9f, k0 = o ? hit[o].y*1000 + hit[o].x : d > 0 ? -1 : 1e8f; int b = 0;
            for (int pass = 0; pass < 2 && !b; pass++) { for (int i = 1; i < I_N; i++) if (hit[i].w > 0 && i != o) { float k = (hit[i].y*1000 + hit[i].x - k0)*d; if (k > 0 && k < best) best = k, b = i; } k0 = d > 0 ? -1 : 1e8f; }
            foc = b; }
        else if (w == VK_ESCAPE) foc = 0;
        else if (foc >= I_S0 && foc <= I_S6 && (w == VK_LEFT || w == VK_RIGHT || w == VK_UP || w == VK_DOWN)) { sset(foc-I_S0, sget(foc-I_S0) + (w == VK_RIGHT || w == VK_UP ? .05f : -.05f)); save_cfg(); }
        else if ((w == VK_RETURN || w == VK_SPACE) && foc && !(foc >= I_S0 && foc <= I_S6) && !(l & (1 << 30))) click(foc);
        InvalidateRect(h, 0, 0); return 0; }
    case WM_MOUSEWHEEL: { POINT p = {GET_X_LPARAM(l), GET_Y_LPARAM(l)}; ScreenToClient(h, &p); int i = at(MAKELPARAM(p.x, p.y)); if (i == I_FAD) i = I_S0; if (i >= I_S0 && i <= I_S6) { sset(i-I_S0, sget(i-I_S0) + (GET_WHEEL_DELTA_WPARAM(w) > 0 ? .05f : -.05f)); save_cfg(); } return 0; }
    case WM_DPICHANGED: { S = HIWORD(w)/96.0f; RECT *r = (RECT*)l; SetWindowPos(h, 0, r->left, r->top, r->right-r->left, r->bottom-r->top, SWP_NOZORDER); return 0; }
    case WM_SHOWME: if (saindo) return 0; show(); return 77;
    case WM_APP+3: DestroyWindow(h); return 0;
    case WM_TRAY:
        if (LOWORD(l) == WM_LBUTTONUP) show();
        else if (LOWORD(l) == WM_RBUTTONUP) { HMENU mn = CreatePopupMenu(); AppendMenuW(mn, MF_STRING, 1, L"Abrir"); AppendMenuW(mn, MF_STRING|(enabled ? MF_CHECKED : 0), 2, L"Tratamento ligado"); AppendMenuW(mn, MF_SEPARATOR, 0, 0); AppendMenuW(mn, MF_STRING, 3, L"Sair");
            POINT p; GetCursorPos(&p); SetForegroundWindow(h); int r = TrackPopupMenu(mn, TPM_RETURNCMD, p.x, p.y, 0, h, 0); DestroyMenu(mn); if (r == 1) show(); if (r == 2) click(I_TOGGLE); if (r == 3) DestroyWindow(h); }
        return 0;
    case WM_CLOSE: ShowWindow(h, SW_HIDE); if (!told_tray) { told_tray = TRUE; nid.uFlags |= NIF_INFO; wcscpy(nid.szInfoTitle, L"Continuo funcionando"); wcscpy(nid.szInfo, L"O LinVoice está aqui na bandeja. Para encerrar, clique com o botão direito e escolha Sair."); Shell_NotifyIconW(NIM_MODIFY, &nid); nid.uFlags &= ~NIF_INFO; } save_cfg(); return 0;
    case WM_ENDSESSION: if (w) { save_cfg(); fx_save(); } return 0;
    case WM_DESTROY: saindo = TRUE; KillTimer(h, 1); save_cfg(); fx_save(); Shell_NotifyIconW(NIM_DELETE, &nid); if (test_on) ma_device_uninit(&dtest); audio_stop(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}
static GP font(int id) { HRSRC r = FindResourceW(0, MAKEINTRESOURCEW(id), (LPCWSTR)RT_RCDATA); GP c = 0, f = 0; int n = 0; if (!r) return 0;
    GdipNewPrivateFontCollection(&c); GdipPrivateAddMemoryFont(c, LockResource(LoadResource(0, r)), (int)SizeofResource(0, r)); GdipGetFontCollectionFamilyList(c, 1, &f, &n); return f; }
/* se algo der errado: anota o motivo e volta sozinho, para voce nao ficar mudo no jogo */
static LONG WINAPI caiu(EXCEPTION_POINTERS *e) {
    static LONG uma; if (InterlockedExchange(&uma, 1)) return EXCEPTION_EXECUTE_HANDLER;
    if (saindo) TerminateProcess(GetCurrentProcess(), 0);
    WCHAR f[MAX_PATH + 16], me[MAX_PATH], c[MAX_PATH + 32]; _snwprintf(f, MAX_PATH + 16, L"%ls\\erro.txt", dir); GetModuleFileNameW(NULL, me, MAX_PATH);
    HANDLE h = CreateFileW(f, FILE_APPEND_DATA, 7, 0, OPEN_ALWAYS, 0, 0); if (h != INVALID_HANDLE_VALUE) { char b[200]; SYSTEMTIME t; GetLocalTime(&t); DWORD w;
        HMODULE m = NULL; GetModuleHandleExW(6, (LPCWSTR)e->ExceptionRecord->ExceptionAddress, &m); char mn[64] = ""; WCHAR mw[MAX_PATH] = L""; if (m) GetModuleFileNameW(m, mw, MAX_PATH); WCHAR *q = wcsrchr(mw, '\\'); if (q) WideCharToMultiByte(CP_UTF8, 0, q + 1, -1, mn, 64, 0, 0);
        int n = snprintf(b, 200, "%04d-%02d-%02d %02d:%02d:%02d %ls codigo %08lx em %s+%llx\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, VERSAO, (unsigned long)e->ExceptionRecord->ExceptionCode, mn, (unsigned long long)((char*)e->ExceptionRecord->ExceptionAddress - (char*)m)); WriteFile(h, b, (DWORD)n, &w, 0); CloseHandle(h); }
    BOOL foi = fx_culpado(e->ExceptionRecord->ExceptionAddress);
    if (foi || GetTickCount64() - nasceu > 30000) { Shell_NotifyIconW(NIM_DELETE, &nid); STARTUPINFOW si = {sizeof si}; PROCESS_INFORMATION pi; _snwprintf(c, MAX_PATH + 32, L"\"%ls\" --bandeja --voltou", me); CreateProcessW(me, c, 0, 0, FALSE, 0, 0, 0, &si, &pi); }
    TerminateProcess(GetCurrentProcess(), 1); return EXCEPTION_EXECUTE_HANDLER;
}
int WINAPI wWinMain(HINSTANCE hi, HINSTANCE p0, LPWSTR cmd, int sw) {
    (void)p0; (void)sw; CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    if (wcsstr(cmd, L"--remover")) { remove_tudo(); return 0; }
    if (wcsstr(cmd, L"--voltou")) Sleep(1500);
    if (!instala(cmd)) return 0;
    nasceu = GetTickCount64(); SetUnhandledExceptionFilter(caiu);
    /* ja aberto: mostra a janela dele. Se ele esta acabando de fechar, espera e abre de verdade */
    for (int t = 0; ; t++) { HANDLE mx = CreateMutexW(NULL, FALSE, L"LinhartyVoz.Unico"); if (GetLastError() != ERROR_ALREADY_EXISTS) break;
        if (mx) CloseHandle(mx);
        HWND o = FindWindowW(L"LinhartyVoz", NULL); if (o) { AllowSetForegroundWindow(ASFW_ANY); DWORD_PTR ok = 0; if (SendMessageTimeoutW(o, WM_SHOWME, 0, 0, SMTO_ABORTIFHUNG, 3000, &ok) && ok == 77) return 0; }
        if (t > 40) return 0;
        Sleep(250); }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    teste_queda = wcsstr(cmd, L"--teste-queda") != NULL;
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    { struct { ULONG v, c, s; } t = {1, 1, 0}; BOOL (WINAPI *f)(HANDLE, int, void*, DWORD) = (void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"); if (f) f(GetCurrentProcess(), 4, &t, sizeof t); }   /* minimizado nao pode virar "economia de energia" */
    GSI si = {1, 0, 0, 0}; ULONG_PTR tk; GdiplusStartup(&tk, &si, NULL); famR = font(2); famB = font(3);
    interp_init(); recA = calloc(TSEC*SR, 4); recB = calloc(TSEC*SR, 4); dsp = dsp_create(); if (!recA || !recB || !dsp) return 1;
    rede = carrega_rede(); dsp_set_nn(dsp, rede);
    load_cfg(); ma_backend be[] = {ma_backend_wasapi}; ctx_ok = ma_context_init(be, 1, NULL, &ctx) == MA_SUCCESS;
    WNDCLASSEXW wc = {sizeof wc}; wc.style = CS_DBLCLKS; wc.lpfnWndProc = proc; wc.hInstance = hi; wc.lpszClassName = L"LinhartyVoz"; wc.hIcon = LoadIconW(hi, MAKEINTRESOURCEW(1)); wc.hIconSm = wc.hIcon; RegisterClassExW(&wc);
    fx_load_cfg(hi, wc.hIcon);
    S = GetDpiForSystem()/96.0f;
#ifdef FOTO
    S = FOTO;
#endif
 RECT wa; SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    DWORD ws = WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX; RECT r = {0, 0, (LONG)(W0*S), (LONG)(H0*S)}; AdjustWindowRectExForDpi(&r, ws, FALSE, 0, (UINT)(S*96));
    int ww = r.right-r.left, wh = r.bottom-r.top, y = wa.top + (wa.bottom-wa.top-wh)/2; 
    if (wh > wa.bottom-wa.top) { /* tela baixa (ex.: notebook em 125%): encolhe tudo junto */
        float k = (float)(wa.bottom-wa.top-(wh-H0*S))/(H0*S); S *= k; ww = (int)(W0*S)+(ww-(int)(W0*S/k)); wh = wa.bottom-wa.top; y = wa.top; }
    hw = CreateWindowExW(0, L"LinhartyVoz", L"LinVoice", ws, wa.left+(wa.right-wa.left-ww)/2, y < wa.top ? wa.top : y, ww, wh, 0, 0, hi, 0);
    { HMODULE ux = LoadLibraryExW(L"uxtheme.dll", NULL, 0x800); typedef int (WINAPI *M)(int); M f = ux ? (M)(void*)GetProcAddress(ux, MAKEINTRESOURCEA(135)) : NULL; if (f) f(2); }   /* menus escuros */
    HMODULE dw = LoadLibraryW(L"dwmapi.dll"); if (dw) { HRESULT (WINAPI *f)(HWND, DWORD, LPCVOID, DWORD) = (void*)GetProcAddress(dw, "DwmSetWindowAttribute"); BOOL t = 1; COLORREF c = 0x00070707; if (f) { f(hw, 20, &t, 4); f(hw, 35, &c, 4); } }
    taskbar_msg = RegisterWindowMessageW(L"TaskbarCreated"); nid.cbSize = sizeof nid; nid.hWnd = hw; nid.uID = 1; nid.uFlags = NIF_ICON|NIF_MESSAGE|NIF_TIP; nid.uCallbackMessage = WM_TRAY; nid.hIcon = wc.hIcon; wcscpy(nid.szTip, L"LinVoice"); tray_add();
    audio_start(); SetTimer(hw, 1, 40, NULL); if (!wcsstr(cmd, L"--bandeja")) show();
    MSG ms; while (GetMessageW(&ms, 0, 0, 0) > 0) { TranslateMessage(&ms); DispatchMessageW(&ms); }
    if (ctx_ok) ma_context_uninit(&ctx);
    TerminateProcess(GetCurrentProcess(), 0);   /* nao deixa um plugin travar a saida */
    return 0;
}
