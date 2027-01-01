#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "../src/dsp.h"
#include "../src/nn.h"
/* run in out gain noise echo tone shine voice */
int main(int c,char**v){FILE*i=fopen(v[1],"rb"),*o=fopen(v[2],"wb");DspParams p={atof(v[3]),atof(v[4]),atof(v[5]),atof(v[6]),atof(v[7]),c>9?atof(v[9]):0,c>11?atof(v[11]):0,c>10?atoi(v[10]):0,atoi(v[8])};Dsp*d=dsp_create();if(getenv("NN")){FILE*f=fopen("/home/claude/dl/m/dpdfnet2_48khz_hr.onnx","rb");static char mm[12000000];size_t z=fread(mm,1,sizeof mm,f);Nn*q=nn_create("/home/claude/dl/ort/onnxruntime-linux-x64-1.17.3/lib/libonnxruntime.so",mm,z);if(!q){puts("sem nn");return 3;}dsp_set_nn(d,q);}float a[FR],b[FR],pr[NBANDS];int n=0;clock_t t=clock();
while(fread(a,4,FR,i)==FR){dsp_process(d,&p,a,b);fwrite(b,4,FR,o);n++;}
fprintf(stderr,"%.3f ms/10ms g=%.1f",1000.*(clock()-t)/CLOCKS_PER_SEC/n,dsp_gain_db(d));}
