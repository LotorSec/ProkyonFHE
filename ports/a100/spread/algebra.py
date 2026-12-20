"""Public interpolation coefficients and a plaintext screen for projected Softmax."""
import math
import numpy as np

# Write t as the mean of exp(x-mean(x)). Inputs are four features in [-1,1].
# The cubic Taylor lower bound and the four-coordinate skew bound give
# t >= 1 + v/2 - v**1.5/(3*sqrt(3)) >= 1.10094 for v in [0.25,1].
# The maximum occurs at a vertex by convexity. Use conservative endpoints.
INTERVAL = (1.1000, 1.5755)
CENTER = sum(INTERVAL)/2.

def recip(degree):
    from numpy.polynomial import Polynomial as P, Chebyshev as T
    radius=(INTERVAL[1]-INTERVAL[0])/2
    # Relative-minimax reciprocal from the Chebyshev residual normalized at t=0.
    p=T.basis(degree+1,domain=[-radius,radius]).convert(kind=P)
    num=P([1])-p/p(-CENTER)
    q,rem=divmod(num,P([CENTER,1.]))
    if max(abs(rem.coef))>1e-12: raise ValueError("reciprocal division residual")
    return q/4

def factors():
    a=recip(5); roots=a.roots()
    real=[v.real for v in roots if abs(v.imag)<1e-8]
    pair=[v for v in roots if v.imag>1e-8]
    if len(real)!=1 or len(pair)!=2: raise ValueError("unexpected quintic factors")
    out=[-real[0]]
    for v in pair: out.extend([-2*v.real,abs(v)**2])
    return [*out,a.coef[-1]]

if __name__=='__main__':
    import json,run,stress
    x=np.vstack([run.batch(20261220,32768),run.batch(20261221,32768),stress.edge_rows(800031,32768)])
    d=x-x.mean(axis=1,keepdims=True)
    exp=np.polynomial.polynomial.polyval(d,run.poly(np.exp,[-1.5,1.5],8))
    denom=exp.mean(axis=1,keepdims=True)
    exact=run.p.softmax_float64(x)
    rows=[]
    for degree in (4,5,6):
        p=recip(degree)
        y=.25+(exp-denom)*p(denom-CENTER)
        rows.append(dict(degree=degree,max_abs=np.max(np.abs(exact-y)),row_sum_max=np.max(abs(y.sum(axis=1)-1))))
    print(json.dumps(dict(interval=INTERVAL,interval_observed=[denom.min(),denom.max()],rows=len(x),tests=rows,coefficients=factors()),indent=2))
