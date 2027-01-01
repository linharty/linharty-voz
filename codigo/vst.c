#include "vst.h"
#include <windows.h>
#include <string.h>
void (*fx_size)(Fx*, int, int);
static intptr_t host(Fx *f, int32_t op, int32_t i, intptr_t v, void *p, float o) {
    (void)o;
    switch (op) {
    case 1: return 2400;                       /* versao VST 2.4 */
    case 16: return 48000; case 17: return 480;/* taxa e bloco */
    case 15: if (f && fx_size) fx_size(f, i, (int)v); return 1;
    case 23: return 2;                         /* processo em tempo real */
    case 32: if (p) strcpy(p, "Linharty"); return 1;
    case 33: if (p) strcpy(p, "Linharty Voz"); return 1;
    case 34: return 1400;
    }
    return 0;
}
Fx *fx_load(const wchar_t *path, void **mod) {
    HMODULE h = LoadLibraryExW(path, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); if (!h) return NULL;
    Fx *(*mk)(FxHost) = (void*)GetProcAddress(h, "VSTPluginMain"); if (!mk) mk = (void*)GetProcAddress(h, "main");
    Fx *f = mk ? mk(host) : NULL;
    if (!f || f->magic != FX_MAGIC || !f->proc || f->nin > 8 || f->nout > 8 || f->nout < 1) { FreeLibrary(h); return NULL; }
    f->disp(f, FX_OPEN, 0, 0, 0, 0); f->disp(f, FX_RATE, 0, 0, 0, 48000.0f); f->disp(f, FX_BLOCK, 0, 480, 0, 0);
    f->disp(f, FX_MAINS, 0, 1, 0, 0); f->disp(f, FX_START, 0, 0, 0, 0); *mod = h; return f;
}
void fx_free(Fx *f, void *mod) { if (!f) return; f->disp(f, FX_STOP, 0, 0, 0, 0); f->disp(f, FX_MAINS, 0, 0, 0, 0); f->disp(f, FX_CLOSE, 0, 0, 0, 0); if (mod) FreeLibrary(mod); }
void fx_run(Fx *f, float *m, int n) {
    float in[2][480], out[8][480], z[480], *pi[8], *po[8]; if (n > 480) return;
    memcpy(in[0], m, n*4); memcpy(in[1], m, n*4); memset(z, 0, sizeof z); memset(out, 0, sizeof out);
    for (int i = 0; i < 8; i++) { pi[i] = i < 2 ? in[i] : z; po[i] = out[i]; }
    f->proc(f, pi, po, n);
    for (int i = 0; i < n; i++) { float v = f->nout > 1 ? 0.5f*(out[0][i] + out[1][i]) : out[0][i]; m[i] = v == v && v < 8 && v > -8 ? v : 0; }
}
