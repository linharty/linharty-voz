/* LinVoice - rede neural DPDFNet (48 kHz) */
#ifndef NN_H
#define NN_H
#include <stddef.h>
typedef struct Nn Nn;
#define NN_DELAY 2400            /* atraso total em amostras (medido) */
/* pesos: conteudo de rede.bin. NULL se falhar. */
Nn  *nn_create(const void *pesos, size_t size);
int  nn_process(Nn *n, const float *in480, float *out480);   /* 0 = ok */
void nn_destroy(Nn *n);
void nn_reset(Nn *n);             /* recomeca do zero (depois de pausa ou erro) */
#endif
