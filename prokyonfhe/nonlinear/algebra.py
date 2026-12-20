"""Public interpolation coefficients and a plaintext screen for projected Softmax."""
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

