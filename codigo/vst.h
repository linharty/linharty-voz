/* Linharty Voz - hospedeiro minimo de plugins VST2 (interface escrita do zero) */
#ifndef VST_H
#define VST_H
#include <stdint.h>
#include <wchar.h>
typedef struct Fx Fx;
typedef intptr_t (*FxHost)(Fx*, int32_t, int32_t, intptr_t, void*, float);
struct Fx {
    int32_t magic; intptr_t (*disp)(Fx*, int32_t, int32_t, intptr_t, void*, float);
    void *old; void (*setp)(Fx*, int32_t, float); float (*getp)(Fx*, int32_t);
    int32_t nprog, npar, nin, nout, flags; intptr_t r1, r2;
    int32_t delay, q1, q2; float ratio; void *obj, *user; int32_t id, ver;
    void (*proc)(Fx*, float**, float**, int32_t); void *procd; char fut[56];
};
enum { FX_OPEN=0, FX_CLOSE=1, FX_SETPROG=2, FX_PROGNAME=5, FX_LABEL=6, FX_DISPLAY=7, FX_PARNAME=8, FX_RATE=10, FX_BLOCK=11, FX_MAINS=12,
       FX_RECT=13, FX_EDOPEN=14, FX_EDCLOSE=15, FX_EDIDLE=19, FX_GETCHUNK=23, FX_SETCHUNK=24, FX_PROGNAMEI=29, FX_NAME=45, FX_START=71, FX_STOP=72 };
#define FX_MAGIC 0x56737450
Fx  *fx_load(const wchar_t *path, void **mod);      /* NULL se nao for VST2 de 64 bits */
void fx_free(Fx *f, void *mod);
void fx_run(Fx *f, float *mono, int n);             /* entra e sai em mono */
extern void (*fx_size)(Fx *f, int w, int h);        /* o plugin pediu outro tamanho de janela */
#endif
