"""Final challenge set, excluded from profile selection and performance statistics."""
import json
import numpy as np
from study import N,evaluate
def inputs():
    for i in range(12):
        seed=127193+i
        rng=np.random.default_rng(seed)
        if i<6:
            order=np.tile([-1.,-1.,1.,1.],(N,1))
            x=order*(1-rng.uniform(0,10.**(-2-i),(N,4)))
            yield 'near_corners',seed,rng.permuted(x,axis=1)
        elif i<10:
            sign=rng.choice([-1.,1.])
            x=-sign*rng.uniform(.55,1.,(N,4))
            x[:,i-6]=sign*rng.uniform(.8,1.,N)
            yield 'biased_column',seed,x
        else:
            x=rng.uniform(.50000001,.500002,(N,1))*np.tile([-1.,-1.,1.,1.],(N,1))
            x+=rng.uniform(-.49,.49,(N,1))
            yield 'just_above_floor',seed,rng.permuted(x,axis=1)
if __name__=='__main__':
    results=[]
    for k,s,x in inputs():
        d=evaluate(k,s,x,N)
        print(k,s,d['passed'],d['max_abs'],flush=True)
        results.append(d)
    json.dump(results,open('holdout.json','x'))
    if not all(r['passed'] for r in results):raise SystemExit('accuracy failed')
