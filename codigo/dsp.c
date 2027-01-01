/* Linharty Voz
   corte de graves > RNNoise > [espectro: anti-eco + timbre automatico] > nivelador
   > de-esser > compressor > harmonicos > limitador */
#include "dsp.h"
#include "rnnoise.h"
#include "nn.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#define FS 48000.0f
#define LA 240                 /* antecipacao do limitador: 5 ms */
#define RN_DELAY 960           /* atraso da RNNoise (medido) */
#define LAG 6                  /* blocos entre a deteccao de voz e o audio */
#define NF 1024
#define NB (NF/2+1)
#define TL 4                   /* eco tardio: depois de 40 ms */
#define PI 3.14159265358979323846

typedef struct { float b0,b1,b2,a1,a2,z1,z2; } Bq;
struct Dsp {
    DenoiseState *rn;
    Bq hp1, hp2, ess_hp, exc_hp1, exc_hp2, ess_shelf;
    Nn *nn; int warm; float dry[NN_DELAY + FR], rnl[NN_DELAY - RN_DELAY + FR];
    float raw_db, pre_db, pre; int raw_seen;
    float pdb[LAG], sp, sp1; int run, run1;   /* fala de verdade, segundo a propria rede */
    /* espectro */
    float win[2*FR], tw_r[NF/2], tw_i[NF/2];
    float ana[FR], ola[FR];
    float P[NB], hist[TL][NB], R[NB], G[NB], eq[NB];
    int hp; float mbA[7], mbG[7]; int mbn;
    float prof[NBANDS]; float learned;       /* segundos de fala ouvidos */
    float eqb[NBANDS];
    float vads[LAG + 1];
    float vad; int hang; float gate, env_db, gain_db, lin; int seen;
    float ess_f, ess_g, comp_env, dcx, dcy;
    float dl[LA], need[LA], box[LA], rel, boxsum; int pos;
};
static const float FC[NBANDS] = {63,80,100,125,160,200,250,315,400,500,630,800,1000,1250,1600,
    2000,2500,3150,4000,5000,6300,8000,10000,12500,16000};
/* espectro medio de longo prazo da fala (formato de Byrne et al., 1994) */
static const float LTASS[NBANDS] = {38.6f,43.5f,54.4f,57.7f,56.8f,60.2f,60.3f,59.0f,62.1f,62.1f,60.5f,
    56.8f,53.7f,53.0f,52.0f,48.7f,48.1f,46.8f,45.6f,44.5f,44.3f,43.7f,43.4f,41.3f,40.7f};
/* voz de estudio e' mais clara que a fala media captada a 1 m */
static const float STUDIO[NBANDS] = {0,0,0,0,0,0,0,0,0,0,0,0,0,.5f,1,1.5f,2.5f,3,3,2.5f,2,2,1.5f,1,0};
/* desvio de cada estilo em relacao a fala media */
static const float STYLE[3][NBANDS] = {
 /* natural */ {0,0,0,0,0,0,0,-1,-1.5f,-1.5f,-1,0,0,0,.5f,1,1.5f,2,2,2,1.5f,1,1,1,0},
 /* radio   */ {0,2,4,4.5f,4,3,1,-1.5f,-3,-3.5f,-3,-1.5f,-.5f,0,.5f,1,2,3,3,3,2.5f,2,2,1.5f,0},
 /* jogo    */ {-6,-6,-5,-4,-3,-2.5f,-2.5f,-3,-3,-3,-2,-.5f,.5f,1.5f,2.5f,4,5,5,4.5f,3.5f,2,1,0,0,0}};

void (*volatile dsp_fx)(float*,int);
static float db2lin(float d){ return powf(10.0f,d*0.05f); }
static float lin2db(float x){ return 20.0f*log10f(x+1e-9f); }
static float clampf(float x,float a,float b){ return x<a?a:x>b?b:x; }
static inline float bq(Bq *f,float x){
    float y=f->b0*x+f->z1; f->z1=f->b1*x-f->a1*y+f->z2; f->z2=f->b2*x-f->a2*y; return y; }
static void highpass(Bq *f,double fc,double q){
    double w=2*PI*fc/FS,c=cos(w),al=sin(w)/(2*q),a0=1+al;
    f->b0=(float)((1+c)/2/a0); f->b1=(float)(-(1+c)/a0); f->b2=f->b0;
    f->a1=(float)(-2*c/a0); f->a2=(float)((1-al)/a0); }

static void fft(const Dsp *d,float *r,float *m,int inv){
    for(int i=1,j=0;i<NF;i++){ int b=NF>>1; for(;j&b;b>>=1) j^=b; j^=b;
        if(i<j){ float t=r[i];r[i]=r[j];r[j]=t; t=m[i];m[i]=m[j];m[j]=t; } }
    for(int len=2;len<=NF;len<<=1){ int h=len/2,st=NF/len;
        for(int i=0;i<NF;i+=len) for(int k=0;k<h;k++){
            float wr=d->tw_r[k*st],wi=inv?-d->tw_i[k*st]:d->tw_i[k*st];
            float a=r[i+k+h]*wr-m[i+k+h]*wi,b=r[i+k+h]*wi+m[i+k+h]*wr;
            r[i+k+h]=r[i+k]-a; m[i+k+h]=m[i+k]-b; r[i+k]+=a; m[i+k]+=b; } } }

Dsp *dsp_create(void){
    Dsp *d=calloc(1,sizeof *d); if(!d) return NULL;
    d->rn=rnnoise_create(NULL); if(!d->rn){ free(d); return NULL; }
    highpass(&d->hp1,80,0.541); highpass(&d->hp2,80,1.307);
    highpass(&d->ess_hp,5000,0.8); highpass(&d->exc_hp1,2800,0.707); highpass(&d->exc_hp2,5000,0.707);
    for(int i=0;i<2*FR;i++) d->win[i]=(float)sin(PI*(i+0.5)/(2*FR));
    for(int i=0;i<NF/2;i++){ d->tw_r[i]=(float)cos(2*PI*i/NF); d->tw_i[i]=(float)-sin(2*PI*i/NF); }
    for(int i=0;i<NB;i++) d->G[i]=d->eq[i]=1;
    /* parte de um nivel tipico: um barulho isolado nao consegue disparar o ganho */
    d->raw_db=-34; d->raw_seen=1; d->pre_db=9; d->pre=db2lin(9); d->env_db=-25; d->seen=1; d->lin=1; d->gate=1; d->rel=1; d->boxsum=LA; d->ess_g=1;
    for(int i=0;i<LA;i++) d->need[i]=d->box[i]=1;
    return d; }
void dsp_destroy(Dsp *d){ if(d){ rnnoise_destroy(d->rn); free(d); } }
float dsp_gain_db(const Dsp *d){ return d->gain_db+d->pre_db; }
void dsp_set_nn(Dsp *d,Nn *n){ d->warm=0; d->nn=n; }
int dsp_using_nn(const Dsp *d){ return d->nn!=NULL; }
float dsp_vad(const Dsp *d){ return d->vad; }
int dsp_get_profile(const Dsp *d,float *b){ memcpy(b,d->prof,sizeof d->prof); return d->learned>=3; }
void dsp_set_profile(Dsp *d,const float *b){ memcpy(d->prof,b,sizeof d->prof); d->learned=6; }

/* compara a voz aprendida com a curva alvo e devolve o ganho por banda */
static void tone_update(Dsp *d,const DspParams *p,const float *pw,int speech){
    if(speech){
        float b[NBANDS],n2=d->lin*d->lin;  /* energia ja nivelada: perto e longe pesam igual */
        for(int k=0;k<NBANDS;k++){
            int lo=(int)(FC[k]*0.891f*NF/FS+0.5f),hi=(int)(FC[k]*1.122f*NF/FS+0.5f);
            if(hi<=lo) hi=lo+1;
            if(hi>NB) hi=NB;
            float s=0; for(int i=lo;i<hi;i++) s+=pw[i];
            /* bandas estreitas demais para a FFT: corrige pela largura real */
            b[k]=s*(FC[k]*0.231f*NF/FS)/(hi-lo)*n2; }
        d->learned+=0.01f;
        float tau=clampf(d->learned,0.3f,12.0f),a=0.01f/tau;
        for(int k=0;k<NBANDS;k++) d->prof[k]+=(b[k]-d->prof[k])*a;
    }
    float conf=clampf((d->learned-0.7f)/2.5f,0,1)*p->tone;
    float want[NBANDS],m=0,w=0;
    for(int k=0;k<NBANDS;k++) want[k]=LTASS[k]+STUDIO[k]+STYLE[p->voice][k]-10*log10f(d->prof[k]+1e-9f);
    for(int k=5;k<=16;k++){ m+=want[k]; w+=1; } m/=w;           /* alinha 200 Hz..2,5 kHz */
    float s[NBANDS];
    for(int k=0;k<NBANDS;k++){
        float l=k?want[k-1]:want[k],r=k<NBANDS-1?want[k+1]:want[k];
        float up=k<5?3.0f:k>20?4.5f:k>14?7.0f:5.0f;   /* pouco reforco: voz natural */
        s[k]=clampf((0.25f*l+0.5f*want[k]+0.25f*r-m)*0.75f,-7,up)*conf; }
    for(int k=0;k<NBANDS;k++) d->eqb[k]+=(s[k]-d->eqb[k])*0.03f;
    int k=0;
    for(int i=0;i<NB;i++){ float f=i*FS/NF,g;
        while(k<NBANDS-2&&f>FC[k+1]) k++;
        if(f<=FC[0]) g=d->eqb[0]; else if(f>=FC[NBANDS-1]) g=d->eqb[NBANDS-1];
        else g=d->eqb[k]+(d->eqb[k+1]-d->eqb[k])*logf(f/FC[k])/logf(FC[k+1]/FC[k]);
        d->eq[i]=db2lin(g); } }

/* dinamica por faixas: levanta detalhe fraco e segura faixa que salta */
static const float MB[8]={80,250,600,1400,3000,5500,9000,16000};
static void multiband(Dsp *d,const DspParams *p,float *pw,int speech){
    float amt=p->power; if(speech&&d->mbn<400) d->mbn++;
    for(int b=0;b<7;b++){
        int lo=(int)(MB[b]*NF/FS),hi=(int)(MB[b+1]*NF/FS); float s=1e-9f,l;
        for(int i=lo;i<hi;i++) s+=pw[i]*d->eq[i]*d->eq[i];
        l=10*log10f(s*d->lin*d->lin);
        if(speech) d->mbA[b]+=(l-d->mbA[b])*(d->mbn<100?1.0f/(d->mbn<1?1:d->mbn):0.01f);
        float df=d->mbA[b]-l,g=0;
        if(d->mbn>50&&speech) g=df<0?clampf(df*0.45f,-7,0):df<22?clampf(df*0.30f,0,4):0;
        g*=amt; d->mbG[b]+=(g-d->mbG[b])*(g<d->mbG[b]?0.6f:0.25f); } }

static void spectral(Dsp *d,const DspParams *p,const float *x,float *y,int speech){
    float r[NF],m[NF],pw[NB],g[NB]; memset(r,0,sizeof r); memset(m,0,sizeof m);
    for(int i=0;i<FR;i++){ r[i]=d->ana[i]*d->win[i]; r[i+FR]=x[i]*d->win[i+FR]; }
    memcpy(d->ana,x,FR*sizeof(float));
    fft(d,r,m,0);
    for(int i=0;i<NB;i++) pw[i]=r[i]*r[i]+m[i]*m[i]+1e-12f;
    /* anti-eco: o que soou ha mais de 40 ms e ainda decai e' quarto, nao voz */
    float lam=p->longe?0.82f:0.78f,e=0.55f*p->echo,k0=p->longe?0.95f:0.75f;
    for(int i=0;i<NB;i++){
        d->P[i]+=(pw[i]-d->P[i])*0.6f;
        d->R[i]=lam*d->R[i]+(1-lam)*d->hist[d->hp][i];
        d->hist[d->hp][i]=d->P[i];
        float q=1-k0*e*d->R[i]/d->P[i],fl=1-0.84f*e;       /* piso: -16 dB */
        g[i]=q<fl*fl?fl:sqrtf(q); }
    d->hp=(d->hp+1)%TL;
    tone_update(d,p,pw,speech);
    multiband(d,p,pw,speech); int mb=0;
    for(int i=0;i<NB;i++){
        float s=(i?g[i-1]:g[i])*0.25f+g[i]*0.5f+(i<NB-1?g[i+1]:g[i])*0.25f;
        d->G[i]+=(s-d->G[i])*(s>d->G[i]?0.8f:0.5f);
        float fq=i*FS/NF; while(mb<6&&fq>=MB[mb+1]) mb++;
        /* interpola entre os centros das faixas para nao criar degrau */
        float c=0.5f*(MB[mb]+MB[mb+1]),t; int nb=fq<c?mb-1:mb+1;
        float gm=d->mbG[mb]; if(nb>=0&&nb<7){ float c2=0.5f*(MB[nb]+MB[nb+1]); t=fabsf(fq-c)/fabsf(c2-c); gm+=(d->mbG[nb]-gm)*clampf(t,0,0.5f); }
        float lw=fq/120.0f; gm+=8.0f*p->bass/(1+lw*lw*lw*lw/6.0f);      /* grave: +8 dB max em ~120 Hz */
        float k=d->G[i]*d->eq[i]*db2lin(gm); r[i]*=k; m[i]*=k;
        if(i&&i<NF/2){ r[NF-i]=r[i]; m[NF-i]=-m[i]; } }
    fft(d,r,m,1);
    for(int i=0;i<FR;i++){
        y[i]=d->ola[i]+r[i]*d->win[i]/NF;
        d->ola[i]=r[i+FR]*d->win[i+FR]/NF; } }

void dsp_process(Dsp *d,const DspParams *p,const float *in,float *out){
    float x[FR],den[FR],cur[FR]; const float noise=p->noise,maxg=p->longe?50:36,sh=p->shine;
    for(int i=0;i<FR;i++) x[i]=bq(&d->hp2,bq(&d->hp1,in[i]))*32768.0f;
    float rn[FR],e=0,vad=rnnoise_process_frame(d->rn,rn,x),p0=d->pre;
    d->pre=db2lin(d->pre_db);
    for(int i=0;i<FR;i++){ float k=(p0+(d->pre-p0)*(i+1)/FR)/32768.0f; x[i]*=k; rn[i]*=k; }
    memmove(d->dry,d->dry+FR,NN_DELAY*sizeof(float)); memcpy(d->dry+NN_DELAY,x,sizeof x);
    memmove(d->rnl,d->rnl+FR,(NN_DELAY-RN_DELAY)*sizeof(float)); memcpy(d->rnl+NN_DELAY-RN_DELAY,rn,sizeof rn);
    Nn *nn=d->nn;
    if(!nn||nn_process(nn,x,den)){ d->nn=NULL; memcpy(den,d->rnl,sizeof den); }
    else if(d->warm<60){           /* rede recem-ligada: aquece meio segundo e entra suave */
        float a=clampf((d->warm-40)/20.0f,0,1),b=clampf((d->warm-39)/20.0f,0,1); d->warm++;
        for(int i=0;i<FR;i++){ float k=a+(b-a)*i/FR; den[i]=den[i]*k+d->rnl[i]*(1-k); } }
    /* quem decide se e' fala: se a rede manteve o som e' voz; se tirou quase tudo, era ruido */
    float ei=0,eo=0; for(int i=0;i<FR;i++){ ei+=d->dry[i]*d->dry[i]; eo+=den[i]*den[i]; }
    float red=10*log10f((ei/FR+1e-13f)/(eo/FR+1e-13f)),lev=10*log10f(eo/FR+1e-13f)-d->pdb[LAG-1];
    float keep=clampf((17-red)/10,0,1),sp=keep*clampf((d->vads[LAG-2]-0.1f)*3,0,1);
    if(lev<-88) sp=keep=0;
    for(int k=LAG-1;k>0;k--) d->pdb[k]=d->pdb[k-1];
    d->pdb[0]=d->pre_db; d->sp1=d->sp; d->sp=sp; d->run1=d->run; d->run=sp>0.5f?d->run+1:0;
    /* pre-ganho lento: a rede separa melhor quando a voz chega num nivel normal */
    if(d->run>5&&lev>-95){ if(!d->raw_seen){ d->raw_db=lev; d->raw_seen=1; }
        d->raw_db+=(lev-d->raw_db)*(lev>d->raw_db?0.06f:0.015f);
        d->pre_db+=(clampf(-25-d->raw_db,0,p->longe?34:24)-d->pre_db)*0.1f; }
    /* em dB: 0% = original, 50% = -20 dB de ruido, 100% = -45 dB */
    /* a limpeza simples deforma a voz quando tira demais: ali ela trabalha no maximo pela metade */
    float top_=d->nn?0.5f:0.4f,nz=noise<top_?noise:top_,ldb=nz<0.02f?0:-(4+41*nz)+4*(1-nz),leak=db2lin(ldb);
    /* na fala fica um fiapo do som original (voz natural); o resto sai na porta, quando voce cala */
    float resto=noise<0.02f?0:-(4+41*noise)+4*(1-noise)-ldb; if(resto>0) resto=0;
    for(int i=0;i<FR;i++) den[i]=(1-leak)*den[i]+leak*d->dry[i];
    for(int k=LAG;k>0;k--) d->vads[k]=d->vads[k-1];
    d->vads[0]=vad; d->vad=vad;
    e=0; for(int i=0;i<FR;i++) e+=den[i]*den[i];
    spectral(d,p,den,cur,d->run>3);
    if(dsp_fx) dsp_fx(cur,FR);

    /* nivelador: mede so a fala; no silencio segura o ganho */
    e=0; for(int i=0;i<FR;i++) e+=cur[i]*cur[i];
    float rdb=10*log10f(e/FR+1e-13f);
    const float pw=p->power,tgt=-36+22*p->volume;
    if(d->run1>5){
        if(!d->seen){ d->env_db=rdb; d->seen=1; }
        float tau=rdb>d->env_db?0.30f:p->longe?0.9f:1.8f;
        d->env_db+=(rdb-d->env_db)*(1-expf(-0.01f/tau)); }
    float g=d->seen?clampf(tgt-d->env_db,-12-d->pre_db,maxg-d->pre_db):0;
    d->gain_db+=(g-d->gain_db)*0.15f;
    /* porta guiada pela deteccao de voz, nao pelo volume */
    float ov=d->sp>d->sp1?d->sp:d->sp1;
    if(ov>0.2f||(d->hang>0&&keep>0.3f)) d->hang=25; else if(d->hang>0) d->hang--;
    float gt=d->hang>0?1.0f:db2lin(-30*noise+resto),g0=d->gate;
    d->gate=gt>g0?gt:g0+(gt-g0)*0.12f;
    float l0=d->lin*g0,l1; d->lin=db2lin(d->gain_db); l1=d->lin*d->gate;

    const float dessT=db2lin(tgt)*0.75f;
    const float ca=1-expf(-1/(0.004f*FS)),cr=1-expf(-1/(0.12f*FS)),rr=1-expf(-1/(0.08f*FS));
    const float ea=1-expf(-1/(0.002f*FS)),er=1-expf(-1/(0.05f*FS)),top=0.84f;
    for(int i=0;i<FR;i++){
        float y=cur[i]*(l0+(l1-l0)*(i+1)/FR),a;
        /* de-esser: segura o "sss" so quando passa do ponto */
        float s=bq(&d->ess_hp,y); a=fabsf(s);
        d->ess_f+=(a-d->ess_f)*(a>d->ess_f?ea:er);
        const float T=dessT;
        float over,eg=d->ess_f>T?clampf(powf(T/d->ess_f,0.65f),0.3f,1):1;
        d->ess_g+=(eg-d->ess_g)*(eg<d->ess_g?ea:er);
        y-=s*(1-d->ess_g);
        /* compressor 3:1 com joelho, +3 dB */
        a=fabsf(y); d->comp_env+=(a-d->comp_env)*(a>d->comp_env?ca:cr);
        /* limiar acompanha o volume: aumentar o volume nao esmaga a voz */
        over=lin2db(d->comp_env)-tgt-5+7*pw;
        over=over<-4?0:over<4?(over+4)*(over+4)/16:over;
        y*=db2lin(3.5f*pw-over*(0.4f+0.3f*pw));
        /* harmonicos: saturacao leve (corpo) + excitador (brilho acima de 5 kHz) */
        if(sh>0.001f){
            float dr=1+1.2f*sh,t=tanhf(y*dr+0.12f*sh);
            float dc=t-d->dcx+0.9995f*d->dcy; d->dcx=t; d->dcy=dc;
            float hi=bq(&d->exc_hp1,y),h=bq(&d->exc_hp2,tanhf(hi*6)-hi*3);
            y=y*(1-0.5f*sh)+dc/dr*0.5f*sh*1.06f+h*0.16f*sh; }
        /* limitador com antecipacao */
        a=fabsf(y); d->need[d->pos]=a>top?top/a:1;
        float mn=1; for(int k=0;k<LA;k++) mn=d->need[k]<mn?d->need[k]:mn;
        d->rel+=(1-d->rel)*rr; if(mn<d->rel) d->rel=mn;
        d->boxsum+=d->rel-d->box[d->pos]; d->box[d->pos]=d->rel;
        int nx=(d->pos+1)%LA; float o=d->dl[nx]; d->dl[d->pos]=y; d->pos=nx;
        out[i]=clampf(o*d->boxsum/LA,-0.99f,0.99f); }
    d->boxsum=0; for(int k=0;k<LA;k++) d->boxsum+=d->box[k]; }
