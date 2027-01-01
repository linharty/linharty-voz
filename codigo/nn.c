/* LinVoice - rede neural DPDFNet (48 kHz) com motor proprio, sem biblioteca externa */
#include "nn.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "rede_tam.h"
#ifdef _WIN32
#include <windows.h>
#endif
#define HOP 480
#define WIN 960
#define BINS 481
#define PI 3.14159265358979323846
typedef void (*Rede)(const float *w, float *m, const float *spec, const float *st, float *enh, float *st2);
void rede_avx2(const float*, float*, const float*, const float*, float*, float*);
void rede_sse(const float*, float*, const float*, const float*, float*, float*);
struct Nn {
    Rede f; void *bruto; float *w, *m, *st[2]; int cur, bad;
    float spec[BINS*2], enh[BINS*2], win[WIN], hist[HOP], ola[HOP];
    float c5[WIN], s5[WIN];                 /* exp(-2 pi i k / 960) */
    const float *ini;
};
/* FFT complexa de 960 = 2^6 * 15, recursiva com raizes tabeladas */
static void fft(const Nn *n, const float *ir, const float *ii, int st, float *r, float *m, int N, int inv) {
    int p = N % 2 == 0 ? 2 : N % 3 == 0 ? 3 : N % 5 == 0 ? 5 : 1, M = N / p, q = WIN / N;
    if (N == 1) { r[0] = ir[0]; m[0] = ii[0]; return; }
    for (int k = 0; k < p; k++) fft(n, ir + k*st, ii + k*st, st*p, r + k*M, m + k*M, M, inv);
    for (int j = 0; j < M; j++) {
        float tr[5], ti[5];
        for (int k = 0; k < p; k++) { int w = j*k*q % WIN; float c = n->c5[w], s = inv ? -n->s5[w] : n->s5[w], a = r[j+k*M], b = m[j+k*M]; tr[k] = a*c - b*s; ti[k] = a*s + b*c; }
        if (p == 2) { r[j] = tr[0]+tr[1]; m[j] = ti[0]+ti[1]; r[j+M] = tr[0]-tr[1]; m[j+M] = ti[0]-ti[1]; continue; }
        for (int u = 0; u < p; u++) { float a = 0, b = 0;
            for (int k = 0; k < p; k++) { int w = (u*k % p) * (WIN/p); float c = n->c5[w], s = inv ? -n->s5[w] : n->s5[w]; a += tr[k]*c - ti[k]*s; b += tr[k]*s + ti[k]*c; }
            r[j+u*M] = a; m[j+u*M] = b; }
    }
}

Nn *nn_create(const void *pesos, size_t size) {
    if (!pesos || size != (size_t)(REDE_PESOS + 577)*4) return NULL;
    Nn *n = calloc(1, sizeof *n); if (!n) return NULL;
    size_t t = REDE_PESOS + 592 + REDE_MEM + 16 + 2*(REDE_ESTADO + 16);
    n->bruto = calloc(1, t*4 + 64); if (!n->bruto) { free(n); return NULL; }
    n->w = (float*)(((size_t)n->bruto + 63) & ~(size_t)63); memcpy(n->w, pesos, size); n->ini = n->w + REDE_PESOS;
    n->m = n->w + ((REDE_PESOS + 577 + 15) & ~15); n->st[0] = n->m + ((REDE_MEM + 15) & ~15); n->st[1] = n->st[0] + ((REDE_ESTADO + 15) & ~15);
#ifdef _WIN32   /* minimizado, o Windows poderia tirar a rede da memoria e a voz picotar na volta */
    SetProcessWorkingSetSize(GetCurrentProcess(), 48u << 20, 512u << 20); VirtualLock(n->bruto, t*4);
#endif
    __builtin_cpu_init(); n->f = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma") ? rede_avx2 : rede_sse;
    if (getenv("LINVOICE_SSE")) n->f = rede_sse;
    for (int i = 0; i < WIN; i++) { double s = sin(PI*(i+.5)/WIN); n->win[i] = (float)sin(PI/2*s*s); n->c5[i] = (float)cos(2*PI*i/WIN); n->s5[i] = (float)-sin(2*PI*i/WIN); }
    nn_reset(n); return n;
}
int nn_process(Nn *n, const float *in, float *out) {
    float a[WIN], z[WIN], r[WIN], m[WIN];
    if (n->bad) return 1;
    for (int i = 0; i < HOP; i++) { a[i] = n->hist[i]*n->win[i]; a[i+HOP] = in[i]*n->win[i+HOP]; n->hist[i] = in[i]; }
    memset(z, 0, sizeof z); fft(n, a, z, 1, r, m, WIN, 0);
    for (int i = 0; i < BINS; i++) { n->spec[2*i] = r[i]; n->spec[2*i+1] = m[i]; }
    n->f(n->w, n->m, n->spec, n->st[n->cur], n->enh, n->st[!n->cur]);
    n->cur = !n->cur;
    for (int i = 0; i < BINS; i++) { a[i] = n->enh[2*i]; z[i] = (i == 0 || i == HOP) ? 0 : n->enh[2*i+1]; if (!(fabsf(a[i]) < 1e6f)) { n->bad = 1; return 1; } }
    for (int i = 1; i < HOP; i++) { a[WIN-i] = a[i]; z[WIN-i] = -z[i]; }
    fft(n, a, z, 1, r, m, WIN, 1);
    for (int i = 0; i < HOP; i++) { out[i] = n->ola[i] + r[i]*n->win[i]/WIN; n->ola[i] = r[i+HOP]*n->win[i+HOP]/WIN; }
    return 0;
}
void nn_reset(Nn *n) {
    if (!n) return;
    memset(n->st[0], 0, REDE_ESTADO*4); memset(n->st[1], 0, REDE_ESTADO*4); memcpy(n->st[0], n->ini, 577*4);
    memset(n->hist, 0, sizeof n->hist); memset(n->ola, 0, sizeof n->ola); n->cur = 0; n->bad = 0;
}
void nn_destroy(Nn *n) { if (n) { free(n->bruto); free(n); } }
