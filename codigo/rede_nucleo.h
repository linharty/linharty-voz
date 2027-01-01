/* LinVoice - nucleos de calculo da rede; compilado uma vez para AVX2 e outra para qualquer PC de 64 bits */
#include <math.h>
#include <string.h>
#include <stdint.h>
/* vetor do tamanho da maquina: 8 numeros com AVX2, 4 sem */
#ifdef __AVX2__
#define VL 8
#define MP 6            /* paineis juntos (uma linha) */
#define ML 6            /* linhas juntas (um painel) */
#else
#define VL 4
#define MP 3
#define ML 2
#endif
#define VP (16/VL)      /* vetores por painel */
typedef float vf __attribute__((vector_size(VL*4)));
typedef float vfu __attribute__((vector_size(VL*4), aligned(4), may_alias));
typedef int32_t vi __attribute__((vector_size(VL*4)));
#define IN static inline __attribute__((always_inline))
#define LACO(n) for (int i = 0; i < (n); i++)
#define S8(x) ((vf){0} + (x))
#define LE(p) ((vf)*(const vfu*)(p))
#define GR(p, v) (*(vfu*)(p) = (v))
static void copia3(float *restrict o, const float *restrict x, int a, int sa, int b, int sb, int c, int sc, int n) { for (int i = 0; i < a; i++) for (int j = 0; j < b; j++) for (int k = 0; k < c; k++) { memcpy(o, x + i*sa + j*sb + k*sc, n*4); o += n; } }
static void troca(float *restrict o, const float *restrict x, int a, int sa, int b, int sb, int c, int sc, int d, int sd) { for (int i = 0; i < a; i++) for (int j = 0; j < b; j++) for (int k = 0; k < c; k++) { const float *q = x + i*sa + j*sb + k*sc; for (int l = 0; l < d; l++) *o++ = q[l*sd]; } }
static void junta(float *restrict o, const float *restrict x, int l, int so, int n) { for (int i = 0; i < l; i++) memcpy(o + i*so, x + i*n, n*4); }
static void soma(float *restrict o, const float *restrict x, int a, int n, int b) { for (int i = 0; i < a; i++) for (int k = 0; k < b; k++) { float s = 0; for (int j = 0; j < n; j++) s += x[(i*n + j)*b + k]; o[i*b + k] = s; } }
static void raiz(float *restrict o, const float *restrict x, int n) { for (int i = 0; i < n; i++) o[i] = sqrtf(x[i]); }
static void loga(float *restrict o, const float *restrict x, int n) { for (int i = 0; i < n; i++) o[i] = logf(x[i]); }
static void relu(float *restrict o, const float *restrict x, int n) { for (int i = 0; i < n; i++) o[i] = x[i] > 0 ? x[i] : 0; }
/* exp vetorial (Cephes) */
IN vf expv(vf x) {
    vf hi = S8(88.0f), lo = S8(-87.0f); x = (vf)(((vi)x & (x < hi)) | ((vi)hi & ~(x < hi))); x = (vf)(((vi)x & (x > lo)) | ((vi)lo & ~(x > lo)));
    vf k = x*1.44269504088896341f; k += 12582912.0f; vi e = (vi)k - 0x4B400000; k -= 12582912.0f; x -= k*0.693359375f; x -= k*-2.12194440e-4f;
    vf y = S8(1.9875691500e-4f); y = y*x + 1.3981999507e-3f; y = y*x + 8.3334519073e-3f; y = y*x + 4.1665795894e-2f; y = y*x + 1.6666665459e-1f; y = y*x + 5.0000001201e-1f; y = y*x*x + x + 1.0f;
    return (vf)((vi)y + (e << 23));
}
IN void sigm(float *o, const float *x, int n) { int i = 0; for (; i + VL <= n; i += VL) GR(o+i, 1.0f/(1.0f + expv(-LE(x+i)))); for (; i < n; i++) o[i] = 1/(1 + expf(-x[i])); }
IN void tanh_(float *o, const float *x, int n) { int i = 0; for (; i + VL <= n; i += VL) { vf e = expv(LE(x+i)*-2.0f); GR(o+i, (1.0f - e)/(1.0f + e)); } for (; i < n; i++) o[i] = tanhf(x[i]); }
static void lnorm(float *restrict o, const float *restrict x, const float *restrict g, const float *restrict b, int r, int n, float eps) {
    for (int k = 0; k < r; k++, o += n, x += n) { float m = 0, v = 0; for (int i = 0; i < n; i++) m += x[i]; m /= n; for (int i = 0; i < n; i++) v += (x[i]-m)*(x[i]-m); v = 1/sqrtf(v/n + eps); for (int i = 0; i < n; i++) o[i] = (x[i]-m)*v*g[i] + b[i]; }
}
/* densa: pesos em paineis [O/16][I][16] */
IN void d_lin(float *restrict o, const float *restrict x, const float *restrict w, const float *restrict b, int P, int I) {   /* uma linha, P paineis juntos */
    vf a[12]; for (int p = 0; p < VP*P; p++) a[p] = LE(b + VL*p);
    for (int i = 0; i < I; i++) { vf k = S8(x[i]); for (int p = 0; p < P; p++) { const float *q = w + (p*I + i)*16; for (int u = 0; u < VP; u++) a[VP*p+u] += LE(q + VL*u)*k; } }
    for (int p = 0; p < VP*P; p++) GR(o + VL*p, a[p]);
}
IN void d_col(float *restrict o, const float *restrict x, const float *restrict w, const float *restrict b, int L, int I, int O) {   /* L linhas, um painel */
    vf a[12]; for (int l = 0; l < L; l++) for (int u = 0; u < VP; u++) a[VP*l+u] = LE(b + VL*u);
    for (int i = 0; i < I; i++) for (int l = 0; l < L; l++) { vf k = S8(x[l*I + i]); for (int u = 0; u < VP; u++) a[VP*l+u] += LE(w + 16*i + VL*u)*k; }
    for (int l = 0; l < L; l++) for (int u = 0; u < VP; u++) GR(o + l*O + VL*u, a[VP*l+u]);
}
static void densa(float *restrict o, const float *restrict x, const float *restrict w, const float *restrict b, int N, int I, int O) {
    int P = O/16;
    if (N == 1) { int p = 0;
#define DL(k) { d_lin(o + 16*p, x, w + p*I*16, b + 16*p, k, I); p += k; }
        while (p + MP <= P) DL(MP)
#if MP > 4
        if (P - p >= 4) DL(4)
#endif
        if (P - p >= 2) DL(2)
        if (p < P) DL(1)
        return; }
    for (int p = 0; p < P; p++) { int n = 0; const float *q = w + p*I*16;
#define DC(k) { d_col(o + n*O + 16*p, x + n*I, q, b + 16*p, k, I, O); n += k; }
        while (n + ML <= N) DC(ML)
#if ML > 4
        if (N - n >= 4) DC(4)
#endif
        if (N - n >= 2) DC(2)
        if (n < N) DC(1)
    }
}
static void grupos(float *restrict o, const float *restrict x, const float *restrict w, int k, int I, int O) {
    for (int g = 0; g < k; g++, o += O, x += I, w += I*O) { int j = 0;
        for (; j + 4*VL <= O; j += 4*VL) { vf a[4] = {{0}}; for (int i = 0; i < I; i++) { vf t = S8(x[i]); const float *q = w + i*O + j; for (int u = 0; u < 4; u++) a[u] += LE(q + VL*u)*t; } for (int u = 0; u < 4; u++) GR(o + j + VL*u, a[u]); }
        for (; j + VL <= O; j += VL) { vf a = {0}; for (int i = 0; i < I; i++) a += LE(w + i*O + j)*x[i]; GR(o + j, a); }
        for (; j < O; j++) { float a = 0; for (int i = 0; i < I; i++) a += w[i*O + j]*x[i]; o[j] = a; } }
}
/* GRU nos dois sentidos (porta reset aplicada depois da matriz), saida [T][2][H] */
static void gru2(float *restrict o, const float *restrict x, const float *wf, const float *rf, const float *bf, const float *wb, const float *rb, const float *bb, int T, int F, int H) {
    float h[64] __attribute__((aligned(32))), a[192], c[192], z[192];
    for (int d = 0; d < 2; d++) { const float *w = d ? wb : wf, *r = d ? rb : rf, *b = d ? bb : bf; memset(h, 0, sizeof h);
        for (int s = 0; s < T; s++) { int t = d ? T-1-s : s; densa(a, x + t*F, w, b, 1, F, 3*H); densa(c, h, r, b + 3*H, 1, H, 3*H);   /* ordem ONNX: z r h */
            LACO(2*H) z[i] = a[i] + c[i];
            sigm(z, z, 2*H);
            LACO(H) a[i] = a[2*H+i] + z[H+i]*c[2*H+i];
            tanh_(a, a, H);
            LACO(H) h[i] = (1 - z[i])*a[i] + z[i]*h[i];
            memcpy(o + (2*t + d)*H, h, H*4); } }
}
/* convolucao 1x1: mistura canais, vetor ao longo da frequencia (multiplo de 8) */
IN void p_mic(float *restrict y, const float *restrict x, const float *restrict w, const float *b, int R, int C, int F, int q) {
    vf a[12]; for (int r = 0; r < R; r++) for (int j = 0; j < q; j++) a[r*q+j] = S8(b ? b[r] : 0);
    for (int c = 0; c < C; c++) { vf t[3]; for (int j = 0; j < q; j++) t[j] = LE(x + c*F + VL*j); for (int r = 0; r < R; r++) { vf k = S8(w[r*C + c]); for (int j = 0; j < q; j++) a[r*q+j] += t[j]*k; } }
    for (int r = 0; r < R; r++) for (int j = 0; j < q; j++) GR(y + r*F + VL*j, a[r*q+j]);
}
static void ponto(float *restrict y, const float *restrict x, const float *restrict w, const float *b, int O, int C, int F) {
    for (int o = 0; o < O; ) { int R = O - o >= 4 ? 4 : O - o >= 2 ? 2 : 1, f = 0; float *Y = y + o*F; const float *W = w + o*C, *B = b ? b + o : 0;
#define PP(r) for (; f + 3*VL <= F; f += 3*VL) p_mic(Y + f, x + f, W, B, r, C, F, 3); if (F - f >= 2*VL) { p_mic(Y + f, x + f, W, B, r, C, F, 2); f += 2*VL; } if (F - f >= VL) p_mic(Y + f, x + f, W, B, r, C, F, 1);
        if (R == 4) { PP(4) } else if (R == 2) { PP(2) } else { PP(1) }
        o += R; }
}
static void conv(float *restrict y, const float *restrict x, const float *restrict w, const float *b, int O, int C, int K, int F, int G, int kw, int st, int pad, int gr) {
    int Cg = C/gr, Og = O/gr;
    for (int o = 0; o < O; o++, y += G) { float b0 = b ? b[o] : 0; LACO(G) y[i] = b0; int c0 = o/Og*Cg;
        for (int c = 0; c < Cg; c++) for (int k = 0; k < K; k++) { const float *q = x + ((c0 + c)*K + k)*F;
            for (int j = 0; j < kw; j++) { float a = *w++; int d = j - pad, i0 = 0, i1 = G; while (i0*st + d < 0) i0++; while ((i1-1)*st + d >= F) i1--;
                if (st == 1) for (int i = i0; i < i1; i++) y[i] += a*q[i+d]; else if (st == 2) for (int i = i0; i < i1; i++) y[i] += a*q[2*i+d]; else for (int i = i0; i < i1; i++) y[i] += a*q[i*st+d]; } } }
}
#include "rede_gerada.h"
