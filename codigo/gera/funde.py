import onnx,numpy as np,collections,copy
from onnx import numpy_helper as H,helper as h
src='src/dpdfnet2_48khz_hr.onnx';m=onnx.load(src);meta=[(p.key,p.value) for p in m.metadata_props]
try:
    from onnxsim import simplify; m,ok=simplify(m,skip_fuse_bn=False);print('simplificado',ok,len(m.graph.node))
except Exception as e:
    print('sem onnxsim',e); import onnxruntime as o; s=o.SessionOptions();s.graph_optimization_level=o.GraphOptimizationLevel.ORT_ENABLE_BASIC;s.optimized_model_filepath='/tmp/b.onnx';o.InferenceSession(src,s);m=onnx.load('/tmp/b.onnx')
m=onnx.shape_inference.infer_shapes(m);g=m.graph
I={t.name:H.to_array(t) for t in g.initializer};U=collections.defaultdict(list);P={}
for n in g.node:
    for x in n.input:U[x].append(n)
    for x in n.output:P[x]=n
SH={v.name:[d.dim_value for d in v.type.tensor_type.shape.dim] for v in list(g.value_info)+list(g.output)+list(g.input)}
new={};dead=set();add=[]
for n in g.node:
    if n.op_type!='Split':continue
    u=[U[o] for o in n.output]
    if not all(len(k)==1 and k[0].op_type=='Gemm' for k in u):continue
    G=[k[0] for k in u];c=U[G[0].output[0]][0]
    if c.op_type!='Concat' or list(c.input)!=[q.output[0] for q in G]:continue
    W=np.stack([I[q.input[1]].T for q in G]);B=np.stack([I[q.input[2]] for q in G]);k,i,o=W.shape;b=n.name or n.output[0];b=b.replace('/','_')
    print(SH.get(n.input[0]),'->',k,i,o,SH.get(c.output[0]),[a.i for a in n.attribute],[a.i for a in c.attribute])
    L=SH[n.input[0]];assert np.prod(L)==k*i,L
    for nm,v in ((b+'_s1',np.array([k,1,i])),(b+'_s2',np.array(SH[c.output[0]])),(b+'_W',W.astype(np.float32)),(b+'_B',B.reshape(1,-1).astype(np.float32))): g.initializer.append(H.from_array(v if v.dtype==np.float32 else v.astype(np.int64),nm))
    new[id(n)]=[h.make_node('Reshape',[n.input[0],b+'_s1'],[b+'_a']),h.make_node('MatMul',[b+'_a',b+'_W'],[b+'_b']),h.make_node('Reshape',[b+'_b',b+'_s2'],[b+'_c']),h.make_node('Add',[b+'_c',b+'_B'],[c.output[0]])]
    dead|={id(c)}|{id(q) for q in G}
L=[]
for n in g.node:
    if id(n) in new:L+=new[id(n)]
    elif id(n) not in dead:L.append(n)
del g.node[:];g.node.extend(L);us={x for n in g.node for x in n.input};keep=[t for t in g.initializer if t.name in us];del g.initializer[:];g.initializer.extend(keep);del g.value_info[:]
del m.metadata_props[:]
for a,b in meta: q=m.metadata_props.add();q.key=a;q.value=b
onnx.checker.check_model(m);onnx.save(m,'/tmp/fundido.onnx');print('nos',len(L))
