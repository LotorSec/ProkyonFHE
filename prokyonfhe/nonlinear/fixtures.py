"""Generate the bounded four-feature fixture, FP64 references and public coefficients."""
import itertools
import numpy as np
if __package__:
    from . import algebra
else:
    import algebra

ROWS = 32768
EPSILON = 1e-5
NAMES = ("unrestricted_order", "variance_near_floor", "high_contrast", "permuted_examples")


def make_fixture(seed, rows=ROWS):
    """Give every group equal weight. Each row holds four logits in [-1, 1]."""
    rng = np.random.default_rng(seed)
    if rows < len(NAMES) or rows % len(NAMES):
        raise ValueError("Each input group must have equal size")
    size = rows // len(NAMES)
    uniform = []
    while len(uniform) < size:
        block = rng.uniform(-1, 1, (size, 4))
        uniform.extend(block[block.var(axis=1) >= 0.25])
    uniform = np.asarray(uniform[:size])
    signs = np.array([-1.0, -1.0, 1.0, 1.0])
    center = rng.uniform(-0.4, 0.4, (size, 1))
    amplitude = rng.uniform(0.5001, 0.51, (size, 1))
    floor = rng.permuted(center + signs * amplitude, axis=1)
    floor[0] = 0.5 * signs
    high = rng.permuted(signs * rng.uniform(0.85, 1.0, (size, 4)), axis=1)
    high[0] = signs
    # Include rank ties and single extreme features in all feature positions.
    motifs = ((-1, 1, 0, 0), (-1, 1, 1, 1), (-1, -1, -1, 1), (-1, -0.5, 0.25, 0.75))
    examples = [p for motif in motifs for p in sorted(set(itertools.permutations(motif)))]
    fixed = np.array([examples[i % len(examples)] for i in range(size)])
    return np.vstack((uniform, floor, high, fixed))


def validate_domain(x):
    if x.ndim != 2 or x.shape[1] != 4 or not np.isfinite(x).all():
        raise ValueError("Expected finite rows of four logits")
    if np.any(np.abs(x) > 1):
        raise ValueError("A logit is outside the exponential approximation interval")
    var = x.var(axis=1)
    if np.any(var < 0.25) or np.any(var + EPSILON > 1.01):
        raise ValueError("A row is outside the tested LayerNorm variance interval")


def check_fixture(x):
    validate_domain(x)
    if x.shape[0] != ROWS:
        raise ValueError("Unexpected fixture shape")
    for excluded in (np.zeros((1, 4)), np.array([[0.2, 0.2, 0.21, 0.21]])):
        try:
            validate_domain(excluded)
        except ValueError:
            continue
        raise ValueError("Low-variance row was admitted")


def softmax_float64(x):
    exp = np.exp(x - x.max(axis=1, keepdims=True))
    return exp / exp.sum(axis=1, keepdims=True)


def layernorm_float64(x):
    centered = x - x.mean(axis=1, keepdims=True)
    return centered / np.sqrt((centered * centered).mean(axis=1, keepdims=True) + EPSILON)


def poly(fn, domain, degree):
    q = np.polynomial.Chebyshev.interpolate(fn, degree, domain=domain).convert(
        kind=np.polynomial.Polynomial
    )
    return q.coef


def quartics(a):
    # Build P8(x)/a8 in y=x^2+h*x, choosing h to absorb the seventh power.
    P=np.polynomial.Polynomial
    x=P([0.,1.])
    m=a/a[-1]
    h=m[7]/4
    y=x*x+h*x
    residual=P(m)-y**4
    vals=[]
    for term in (y**3,x*y**2,y**2,x*y,y,x,P([1.])):
        v=residual.coef[term.degree()]
        vals.append(v)
        residual-=v*term
    A,B,D,E,F,G,H=vals
    # Two monic quadratic-in-y factors, each with one additional x term.
    # u is the squared difference between their linear coefficients in y.
    K=A*B-2*E
    u=x
    S=D-A*A/4+u/4
    W=B*B*u-K*K
    q=(B*S-2*G)*u*u-K*((A*S-2*F)*u+W/2)-h*W*u/2
    roots=[r.real for r in q.roots() if abs(r.imag)<1e-12 and r.real>0]
    if len(roots)!=1:
        raise ValueError('Expected a single positive real root')
    t=roots[0]**.5
    z=K/t
    a1,b,d,e=(A+t)/2,(B+z)/2,(A-t)/2,(B-z)/2
    R=(A*S(t*t)+(B*B-z*z)/2-2*F)/t
    c=(S(t*t)+R)/2
    f=(S(t*t)-R)/2
    k=a1/2
    cp=c-k*k
    fp=f+k*k-d*k
    offset=H-c*f
    yc=(x+h/2)**2+(k-h*h/4)
    p=(yc**2+b*x+cp)*(yc**2+(d-a1)*yc+e*x+fp)+offset
    np.testing.assert_allclose(p.coef*a[-1],a,rtol=1e-12,atol=2e-15)
    return np.array([h/2,k-h*h/4,b,cp,e,d-a1,fp,offset,0.,0.,a[-1]])


def coefficients():
    if algebra.CENTER!=1.33775:
        raise ValueError('Mismatch with compiled centering constant')
    return [quartics(poly(np.exp, [-1.5, 1.5], 8)), np.asarray(algebra.factors())]


