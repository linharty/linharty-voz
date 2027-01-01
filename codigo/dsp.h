/* Linharty Voz - motor de audio (48 kHz, mono, blocos de 480 amostras = 10 ms) */
#ifndef DSP_H
#define DSP_H
#define FR 480
#define NBANDS 25
typedef struct Dsp Dsp;
enum { V_NATURAL, V_RADIO, V_JOGO };
/* controles, podem mudar a qualquer momento */
typedef struct {
    volatile float volume;       /* 0..1: volume final da voz (o ganho e' automatico) */
    volatile float noise;        /* 0..1: remocao de ruido   */
    volatile float echo;         /* 0..1: reducao do eco do quarto */
    volatile float tone;         /* 0..1: correcao automatica de timbre */
    volatile float shine;        /* 0..1: harmonicos e brilho */
    volatile float power;        /* 0..1: voz mais cheia e mais alta */
    volatile float bass;         /* 0..1: grave/corpo em 120 Hz */
    volatile int   longe;         /* modo distancia */
    volatile int   voice;        /* V_* */
} DspParams;
struct Nn;
extern void (*volatile dsp_fx)(float *x, int n);   /* plugins: depois da limpeza, antes do nivelador */
Dsp  *dsp_create(void);
void  dsp_set_nn(Dsp *d, struct Nn *n);   /* NULL = modo leve (RNNoise) */
void  dsp_destroy(Dsp *d);
void  dsp_process(Dsp *d, const DspParams *p, const float *in, float *out); /* -1..1 */
float dsp_gain_db(const Dsp *d);
float dsp_vad(const Dsp *d);
int   dsp_using_nn(const Dsp *d);
/* retrato da voz aprendido: salva/restaura para nao recomecar do zero */
int   dsp_get_profile(const Dsp *d, float *bands);          /* 1 = ja aprendeu */
void  dsp_set_profile(Dsp *d, const float *bands);
#endif
