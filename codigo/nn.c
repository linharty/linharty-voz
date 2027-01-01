#include "nn.h"
#include "onnxruntime_c_api.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#define HOP 480
#define WIN 960
#define BINS 481
#define PI 3.14159265358979323846

struct Nn {
    const OrtApi *a; OrtEnv *env; OrtSession *s; OrtSessionOptions *o; OrtMemoryInfo *mi;
    OrtValue *vin, *vst[2], *vout;
    float *st[2]; size_t nst; int cur;
    float spec[BINS*2], enh[BINS*2], win[WIN], hist[HOP], ola[HOP];
    float c5[WIN], s5[WIN];                 /* exp(-2 pi i k / 960) */
    int perm[WIN];
    char in0[32], in1[32], out0[32], out1[32];
    int bad; float ini[577];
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
static int ck(Nn *n, OrtStatus *s) { if (!s) return 0; fprintf(stderr, "onnx: %s\n", n->a->GetErrorMessage(s)); n->a->ReleaseStatus(s); return 1; }
#define T(x) do { if (ck(n, n->a->x)) goto fail; } while (0)
static int floats(char *t, float *o, int max) { int k = 0; char *e; while (*t && k < max) { float v = strtof(t, &e); if (e == t) break; o[k++] = v; t = *e == ',' ? e+1 : e; } return k; }

Nn *nn_create(const void *dll, const void *model, size_t size) {
    const OrtApiBase *(ORT_API_CALL *gb)(void) = NULL;
#ifdef _WIN32
    HMODULE h = LoadLibraryExW((const wchar_t*)dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH); if (!h) return NULL;
    gb = (void*)GetProcAddress(h, "OrtGetApiBase");
#else
    void *h = dlopen(dll, RTLD_NOW); if (!h) return NULL; gb = dlsym(h, "OrtGetApiBase");
#endif
    if (!gb) return NULL;
    Nn *n = calloc(1, sizeof *n); if (!n) return NULL;
    n->a = gb()->GetApi(16); if (!n->a) { free(n); return NULL; }
    T(CreateEnv(ORT_LOGGING_LEVEL_ERROR, "voz", &n->env)); T(CreateSessionOptions(&n->o));
    T(SetIntraOpNumThreads(n->o, 1)); T(SetInterOpNumThreads(n->o, 1)); T(SetSessionGraphOptimizationLevel(n->o, ORT_ENABLE_ALL));
    T(AddSessionConfigEntry(n->o, "session.set_denormal_as_zero", "1"));
    T(CreateSessionFromArray(n->env, model, size, n->o, &n->s));
    OrtAllocator *al; T(GetAllocatorWithDefaultOptions(&al)); OrtModelMetadata *md; T(SessionGetModelMetadata(n->s, &md));
    char *v = NULL; T(ModelMetadataLookupCustomMetadataMap(md, al, "state_size", &v)); if (!v) goto fail;
    n->nst = (size_t)atoi(v); al->Free(al, v); if (n->nst < 577 || n->nst > 1u<<22) goto fail;
    for (int i = 0; i < 2; i++) if (!(n->st[i] = calloc(n->nst, 4))) goto fail;
    T(ModelMetadataLookupCustomMetadataMap(md, al, "erb_norm_init", &v)); if (!v || floats(v, n->st[0], 481) != 481) goto fail; al->Free(al, v);
    T(ModelMetadataLookupCustomMetadataMap(md, al, "spec_norm_init", &v)); if (!v || floats(v, n->st[0] + 481, 96) != 96) goto fail; al->Free(al, v);
    n->a->ReleaseModelMetadata(md);
    T(CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &n->mi));
    int64_t d4[4] = {1, 1, BINS, 2}, d1[1] = {(int64_t)n->nst};
    T(CreateTensorWithDataAsOrtValue(n->mi, n->spec, sizeof n->spec, d4, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &n->vin));
    T(CreateTensorWithDataAsOrtValue(n->mi, n->enh, sizeof n->enh, d4, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &n->vout));
    for (int i = 0; i < 2; i++) T(CreateTensorWithDataAsOrtValue(n->mi, n->st[i], n->nst*4, d1, 1, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &n->vst[i]));
    for (int i = 0; i < WIN; i++) { double s = sin(PI*(i+.5)/WIN); n->win[i] = (float)sin(PI/2*s*s); n->c5[i] = (float)cos(2*PI*i/WIN); n->s5[i] = (float)-sin(2*PI*i/WIN); }
    memcpy(n->ini, n->st[0], sizeof n->ini);
    return n;
fail: nn_destroy(n); return NULL;
}
int nn_process(Nn *n, const float *in, float *out) {
    static const char *I[2] = {"spec", "state_in"}, *O[2] = {"spec_e", "state_out"};
    float a[WIN], z[WIN], r[WIN], m[WIN];
    if (n->bad) return 1;
    for (int i = 0; i < HOP; i++) { a[i] = n->hist[i]*n->win[i]; a[i+HOP] = in[i]*n->win[i+HOP]; n->hist[i] = in[i]; }
    memset(z, 0, sizeof z); fft(n, a, z, 1, r, m, WIN, 0);
    for (int i = 0; i < BINS; i++) { n->spec[2*i] = r[i]; n->spec[2*i+1] = m[i]; }
    const OrtValue *iv[2] = {n->vin, n->vst[n->cur]}; OrtValue *ov[2] = {n->vout, n->vst[!n->cur]};
    if (ck(n, n->a->Run(n->s, NULL, I, iv, 2, O, 2, ov))) { n->bad = 1; return 1; }
    n->cur = !n->cur;
    for (int i = 0; i < BINS; i++) { a[i] = n->enh[2*i]; z[i] = (i == 0 || i == HOP) ? 0 : n->enh[2*i+1]; if (!(fabsf(a[i]) < 1e6f)) { n->bad = 1; return 1; } }
    for (int i = 1; i < HOP; i++) { a[WIN-i] = a[i]; z[WIN-i] = -z[i]; }
    fft(n, a, z, 1, r, m, WIN, 1);
    for (int i = 0; i < HOP; i++) { out[i] = n->ola[i] + r[i]*n->win[i]/WIN; n->ola[i] = r[i+HOP]*n->win[i+HOP]/WIN; }
    return 0;
}
void nn_reset(Nn *n) {
    if (!n) return;
    memset(n->st[0], 0, n->nst*4); memset(n->st[1], 0, n->nst*4); memcpy(n->st[0], n->ini, sizeof n->ini);
    memset(n->hist, 0, sizeof n->hist); memset(n->ola, 0, sizeof n->ola); n->cur = 0; n->bad = 0;
}
void nn_destroy(Nn *n) {
    if (!n) return;
    if (n->vin) n->a->ReleaseValue(n->vin);
    if (n->vout) n->a->ReleaseValue(n->vout);
    for (int i = 0; i < 2; i++) { if (n->vst[i]) n->a->ReleaseValue(n->vst[i]); free(n->st[i]); }
    if (n->mi) n->a->ReleaseMemoryInfo(n->mi);
    if (n->s) n->a->ReleaseSession(n->s);
    if (n->o) n->a->ReleaseSessionOptions(n->o);
    if (n->env) n->a->ReleaseEnv(n->env);
    free(n);
}
