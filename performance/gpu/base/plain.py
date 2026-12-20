"""Compare the GPU-resident FP64 pair with independent NumPy references."""
import hashlib, json, subprocess, sys
from pathlib import Path
import numpy as np
root = Path(__file__).resolve().parent
sys.path.insert(0, str(root/'spread'))
import run, precision as p

exe = root/'plain'
data = dict(exe_sha256=hashlib.sha256(exe.read_bytes()).hexdigest(), rows=32768,
            columns_us=['hot_event', 'ring32_event', 'hot_host_sync'],
            launches_per_event=256, launches_per_host_median=51, cases=[])
for seed in [20261220,20261221]:
    x=run.batch(seed,32768).astype('<f8')
    out=subprocess.check_output([str(exe)],input=x.T.tobytes())
    text, binary=out[:-2*x.nbytes],out[-2*x.nbytes:]
    times=np.fromstring(text.decode('ascii'),dtype=float,sep=' ').reshape(11,3)
    if not (np.isfinite(times).all() and (times>0).all()):
        raise ValueError('Invalid latency')
    got=np.frombuffer(binary,dtype='<f8').reshape(2,4,32768).transpose(0,2,1)
    gold=np.stack([p.softmax_float64(x),p.layernorm_float64(x)])
    errors=np.abs(got-gold).max(axis=(1,2))
    if not (errors<3e-14).all():
        raise ValueError(errors)
    data['cases'].append(dict(seed=seed,input_sha256=hashlib.sha256(x.tobytes()).hexdigest(),
                              max_abs=errors.tolist(), samples_us=times.tolist()))
data['median_us']=np.median(np.concatenate([c['samples_us'] for c in data['cases']]),axis=0).tolist()
print(json.dumps(data,allow_nan=False,separators=(',',':')))
