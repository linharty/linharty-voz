"""Transforma a rede (ONNX, formas fixas) em C: src/rede_gerada.h + src/rede.bin (pesos)."""
import onnx,numpy as np,collections,sys
from onnx import numpy_helper as H,helper as h
m=onnx.shape_inference.infer_shapes(onnx.load(sys.argv[1]));g=m.graph
I={t.name:H.to_array(t) for t in g.initializer}
for n in g.node:
    if n.op_type=='Constant':I[n.output[0]]=H.to_array(n.attribute[0].t)
SH={v.name:tuple(d.dim_value for d in v.type.tensor_type.shape.dim) for v in list(g.value_info)+list(g.output)+list(g.input)};SH.update({k:v.shape for k,v in I.items()})
N=[n for n in g.node if n.op_type!='Constant'];sz=lambda x:int(np.prod(SH[x],dtype=np.int64))
alias={}  # nome -> (raiz, desloc)
def root(x): return alias.get(x,(x,0))
def al(o,i,off=0): r,b=root(i);alias[o]=(r,b+off)
def nz(s): return [d for d in s if d!=1]
blob=[];pos=0;W={}
def peso(a,key=None):
    global pos
    key=key or id(a)
    if key in W:return W[key]
    a=np.ascontiguousarray(a,dtype=np.float32).ravel();W[key]=pos;blob.append(a);pos+=len(a)
    p=-pos%16
    if p:blob.append(np.zeros(p,np.float32));pos+=p
    return W[key]
def pack16(w):  # (I,O) -> [O/16][I][16]
    i,o=w.shape;assert o%16==0,o;return w.reshape(i,o//16,16).transpose(1,0,2)
ops=[]  # (saidas, entradas, funcao que gera texto)
def R(x): return f'«{x}»'
def add(o,i,t): ops.append((list(o),list(i),t))
for n in N:
    at={a.name:h.get_attribute_value(a) for a in n.attribute};t=n.op_type;x=n.input[0];o=n.output[0]
    if t in('Reshape','Unsqueeze','Squeeze','Flatten'): al(o,x);continue
    if t=='Transpose':
        s=SH[x];p=at['perm']
        if [q for q in p if s[q]!=1]==sorted(q for q in p if s[q]!=1): al(o,x);continue
        st=np.cumprod((1,)+s[::-1])[:-1][::-1];d=[(s[q],int(st[q])) for q in p if s[q]!=1];c='';ix=[]
        # junta eixos contiguos
        e=[d[0]]
        for a in d[1:]:
            if e[-1][1]==a[0]*a[1]:e[-1]=(e[-1][0]*a[0],a[1])
            else:e.append(a)
        assert len(e)<=4,(s,p)
        while len(e)<4:e.insert(0,(1,0))
        if e[-1][1]==1: add([o],[x],f'copia3({R(o)},{R(x)},{e[0][0]},{e[0][1]},{e[1][0]},{e[1][1]},{e[2][0]},{e[2][1]},{e[3][0]});')
        else: add([o],[x],f'troca({R(o)},{R(x)},{e[0][0]},{e[0][1]},{e[1][0]},{e[1][1]},{e[2][0]},{e[2][1]},{e[3][0]},{e[3][1]});')
        continue
    if t=='Slice':
        s=SH[x];b=[0]*len(s);st=I[n.input[1]];ax=I[n.input[3]]
        for a,q in zip(ax,st):b[a]=int(q)
        so=SH[o];sd=[int(v) for v in np.cumprod((1,)+s[::-1])[:-1][::-1]];off=sum(a*c for a,c in zip(b,sd))
        k=next((i for i in range(len(s)) if so[i]!=1),len(s)-1)
        if all(so[j]==s[j] for j in range(k+1,len(s))): al(o,x,off);continue
        # ultimo eixo cortado: inner contiguo
        j=max(i for i in range(len(s)) if so[i]!=s[i]);inner=int(np.prod(so[j:]));d=[(so[i],sd[i]) for i in range(j) if so[i]!=1]
        while len(d)<3:d.insert(0,(1,0))
        assert len(d)==3;add([o],[x],f'copia3({R(o)},{R(x)}+{off},{d[0][0]},{d[0][1]},{d[1][0]},{d[1][1]},{d[2][0]},{d[2][1]},{inner});');continue
    if t=='Split':
        s=SH[x];a=at['axis']%len(s);lead=int(np.prod(s[:a]));off=0;st=int(np.prod(s[a:]))
        for q in n.output:
            k=int(np.prod(SH[q][a:]))
            if lead==1: al(q,x,off)
            else: add([q],[x],f'copia3({R(q)},{R(x)}+{off},1,0,1,0,{lead},{st},{k});')
            off+=k
        continue
    if t=='Gather':
        s=SH[x];a=at['axis']%len(s);assert a==len(s)-1;add([o],[x],f'troca({R(o)},{R(x)}+{int(I[n.input[1]])},1,0,1,0,1,0,{sz(o)},{s[-1]});');continue
    if t=='Concat':
        s=SH[o];a=at['axis']%len(s);lead=int(np.prod(s[:a]));st=int(np.prod(s[a:]));off=0;T=''
        for q in n.input:
            k=int(np.prod(SH[q][a:]));T+=f'junta({R(o)}+{off},{R(q)},{lead},{st},{k});';off+=k
        add([o],n.input,T);continue
    if t in('Add','Sub','Mul','Div','Pow'):
        y=n.input[1];c={'Add':'+','Sub':'-','Mul':'*','Div':'/'}.get(t);S=sz(o)
        if t=='Pow':assert float(I[y])==2;add([o],[x],f'LACO({S}) {R(o)}[i]={R(x)}[i]*{R(x)}[i];');continue
        def v(q):
            if q in I:
                if I[q].size==1:return repr(float(np.float32(I[q].ravel()[0])))+'f',None
                return f'w[{peso(I[q],q)}+i]',None
            if sz(q)==S:return f'{R(q)}[i]',q
            if SH[q][-1]==1 and sz(q)*SH[o][-1]==S:return f'{R(q)}[i/{SH[o][-1]}]',q
            raise Exception((t,SH[x],SH[y]))
        a,b=v(x),v(y);assert S==max(sz(x),sz(y));add([o],[q for q in(a[1],b[1]) if q],f'LACO({S}) {R(o)}[i]={a[0]}{c}{b[0]};');continue
    if t in('Relu','Sigmoid','Tanh','Sqrt','Log'):
        f={'Relu':'relu','Sigmoid':'sigm','Tanh':'tanh_','Sqrt':'raiz','Log':'loga'}[t];add([o],[x],f'{f}({R(o)},{R(x)},{sz(o)});');continue
    if t=='ReduceSum':
        s=SH[x];a=int(I[n.input[1]][0])%len(s);add([o],[x],f'soma({R(o)},{R(x)},{int(np.prod(s[:a]))},{s[a]},{int(np.prod(s[a+1:]))});');continue
    if t=='LayerNormalization':
        a=SH[x][-1];add([o],[x],f"lnorm({R(o)},{R(x)},w+{peso(I[n.input[1]],n.input[1])},w+{peso(I[n.input[2]],n.input[2])},{sz(x)//a},{a},{at['epsilon']!r}f);");continue
    if t=='Gemm':
        w=I[n.input[1]];w=w.T if at.get('transB') else w;i,u=w.shape;r=sz(x)//i;add([o],[x],f'densa({R(o)},{R(x)},w+{peso(pack16(w),n.input[1])},w+{peso(I[n.input[2]],n.input[2])},{r},{i},{u});');continue
    if t=='MatMul':
        w=I[n.input[1]];k,i,u=w.shape;add([o],[x],f'grupos({R(o)},{R(x)},w+{peso(w,n.input[1])},{k},{i},{u});');continue
    if t=='GRU':
        w,r,b=(I[q] for q in n.input[1:4]);T,_,F=SH[x];hd=at['hidden_size'];P=[]
        for d in range(2):P+=[peso(pack16(w[d].T),n.input[1]+str(d)),peso(pack16(r[d].T),n.input[2]+str(d)),peso(b[d],n.input[3]+str(d))]
        add([o],[x],f'gru2({R(o)},{R(x)},w+{P[0]},w+{P[1]},w+{P[2]},w+{P[3]},w+{P[4]},w+{P[5]},{T},{F},{hd});');continue
    if t=='Conv':
        w=I[n.input[1]];_,C,Hh,F=SH[x];_,O,Ho,Fo=SH[o];assert Ho==1 and at['dilations']==[1,1];kh,kw=at['kernel_shape'];assert kh==Hh or kh==1;sw=at['strides'][1];pw=at['pads'][1];G=at['group']
        b=f'w+{peso(I[n.input[2]],n.input[2])}' if len(n.input)>2 else '0';q=peso(w,n.input[1])
        if (kh,kw,G)==(1,1,1) and F%8==0: add([o],[x],f'ponto({R(o)},{R(x)},w+{q},{b},{O},{C},{F});')
        else: add([o],[x],f'conv({R(o)},{R(x)},w+{q},{b},{O},{C},{kh},{F},{Fo},{kw},{sw},{pw},{G});')
        continue
    if t=='Pad':
        p=I[n.input[1]].tolist();assert p[:7]==[0]*7 and p[7]==1;k=sz(x);add([o],[x],f'memcpy({R(o)},{R(x)},{k*4}); {R(o)}[{k}]={R(o)}[{k-2}];');continue
    raise Exception(t)
# memoria: reaproveita buffers que ja nao servem
ent=[i.name for i in g.input];sai=[o.name for o in g.output];last={}
for k,(o,i,_) in enumerate(ops):
    for q in list(i)+list(o):last[root(q)[0]]=k
for q in sai:last[root(q)[0]]=10**9
free=[];loc={};top=0;ends=collections.defaultdict(list)
extern={}
for q in ent:extern[q]=q
for k,(o,i,_) in enumerate(ops):
    for q in o:
        r=root(q)[0]
        if r in loc or r in extern:continue
        if r in sai: extern[r]=r;continue
        s=(sz(r)+15)//16*16;best=None
        for f in sorted(free,key=lambda z:z[1]):
            if f[1]>=s:best=f;break
        if best:
            free.remove(best);loc[r]=(best[0],s)
            if best[1]>s:free.append((best[0]+s,best[1]-s))
        else:loc[r]=(top,s);top+=s
        ends[last[r]].append(r)
    for r in ends[k]:
        free.append(loc[r]);free.sort();z=[]
        for f in free:
            if z and z[-1][0]+z[-1][1]==f[0]:z[-1]=(z[-1][0],z[-1][1]+f[1])
            else:z.append(f)
        free=z
def nome(x):
    r,b=root(x);B=extern[r] if r in extern else f'(m+{loc[r][0]})'
    return f'({B}+{b})' if b else B
import re
txt=[re.sub('«(.*?)»',lambda z:nome(z.group(1)),t) for _,_,t in ops]
for q in sai: assert root(q)[0]==q,q
blob=np.concatenate(blob)
open('src/rede_gerada.h','w').write(f'/* gerado por gera/gera.py: nao edite */\n#define REDE_MEM {top}\n#define REDE_PESOS {len(blob)}\n#define REDE_ESTADO {sz(ent[1])}\nvoid NOME(const float *restrict w, float *restrict m, const float *{ent[0]}, const float *{ent[1]}, float *{sai[0]}, float *{sai[1]}) {{\n'+'\n'.join('    '+t for t in txt)+'\n}\n')
blob.tofile('src/rede.bin');print('contas',len(txt),'memoria KB',top*4//1024,'pesos MB',len(blob)*4/1e6,'entradas',ent,'saidas',sai)
