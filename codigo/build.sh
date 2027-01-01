set -e; cd /home/claude; C=x86_64-w64-mingw32-gcc; R=dl/rn/w/external/rnnoise; mkdir -p b/w
A=-Wa,-muse-unaligned-vector-move
D="$A -O2 -w -I$R/include -I$R/src -DDISABLE_DEBUG_FLOAT -DCPU_INFO_BY_ASM -DRNN_ENABLE_X86_RTCD"
if [ ! -f b/w/nnet_sse4_1.o ]; then
for f in celt_lpc denoise kiss_fft nnet nnet_default parse_lpcnet_weights pitch rnn rnnoise_tables rnnoise_data x86/x86cpu x86/x86_dnn_map; do $C $D -c $R/src/$f.c -o b/w/$(basename $f).o; done
$C $D -mavx2 -mfma -c $R/src/x86/nnet_avx2.c -o b/w/nnet_avx2.o; $C $D -msse4.1 -c $R/src/x86/nnet_sse4_1.c -o b/w/nnet_sse4_1.o; fi
P="$C $A -O3 -fno-math-errno -Wno-psabi -w -Isrc"; $P -mavx2 -mfma -ffp-contract=fast -c src/rede_avx2.c -o b/ra_w.o; $P -msse2 -c src/rede_sse.c -o b/rs_w.o
(cd src; x86_64-w64-mingw32-windres app.rc -o ../b/app.o)
$C $A -O3 -fwrapv -Wall -Wno-psabi -I$R/include -Isrc -D_Frees_ptr_opt_= -municode -mwindows -static -s $X src/main.c src/dsp.c src/nn.c src/vst.c b/app.o b/ra_w.o b/rs_w.o b/w/*.o -o ${O:-b/LinhartyVoz.exe} -lgdiplus -lole32 -luuid -lshell32 -lgdi32 -luser32 -ladvapi32 -lwinhttp -lbcrypt -lm
ls -la ${O:-b/LinhartyVoz.exe}
