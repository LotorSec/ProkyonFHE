"""Emit precisely the archived input, compare every floating-point result."""

import numpy as np
import sys, json, hashlib, subprocess, tempfile, os
import precision as p
import algebra

from pathlib import Path


def batch(seed, rows):
    x = p.make_fixture(seed, rows)
    p.check_fixture(x)
    return x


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


def main(exe, dest, rows, seed):
    x = batch(seed, rows)
    soft = p.softmax_float64(x)
    norm = p.layernorm_float64(x)
    d = {
        "seed": seed,
        "rows": rows,
        "fixture_sha256": hashlib.sha256(x.astype("<f8").tobytes()).hexdigest(),
    }
    coefs = coefficients()
    d["cpus"] = sorted(os.sched_getaffinity(0))
    d["executable_sha256"] = hashlib.sha256(Path(exe).read_bytes()).hexdigest()
    d["numpy"] = np.__version__
    recorded = {}
    with tempfile.TemporaryDirectory() as tmp:
        w = Path(tmp)
        x.astype("<f8").tofile(w / "input")
        np.concatenate(coefs).astype("<f8").tofile(w / "coefs")
        info = subprocess.run(
            [str(Path(exe).resolve()), str(rows), tmp],
            check=True,
            capture_output=False,
            stdout=subprocess.PIPE,
            text=True,
        )
        d.update(json.loads(info.stdout))
        d['steady']=np.loadtxt(w/'steady').tolist()
        order = ["softmax_s", "layernorm_s"]
        if d["norm_first"]:
            order.reverse()
        if [d[k] for k in order] != [d["stage1_s"], d["stage2_s"]]:
            raise ValueError("Chronological stage mismatch")
        if (
            abs(
                sum(
                    d[k + "_s"]
                    for k in ["setup", "encrypt", "softmax", "layernorm", "decode"]
                )
                - d["total_s"]
            )
            > 1e-8
        ):
            raise ValueError("Timing mismatch")
        d["public_key_sha256"] = hashlib.sha256((w / "public").read_bytes()).hexdigest()
        for name, ref in [
            ("softmax", soft),
            ("layernorm", norm),
            ("affine", x * 0.5 - 0.125),
        ]:
            got = np.fromfile(w / name, dtype="<f8").reshape(rows, 4)
            recorded[name] = got
            d[name] = p.metrics(got, ref)
            if name == "softmax":
                d["row_sum_max"] = float(np.max(abs(got.sum(axis=1) - 1)))
    for name, func, expected in [
        ("softmax", p.softmax_float64, soft),
        ("layernorm", p.layernorm_float64, norm),
    ]:
        bench = p.measure_float64(x, func, expected)
        d[name]["clear"] = bench
        d[name]["overhead"] = d[name + "_s"] / bench["median_s"]
        d[name]["vs_affine"] = d[name + "_s"] / d["affine_s"]
    d["passed"] = (
        max(d[n]["max_abs"] for n in ("softmax", "layernorm", "affine")) <= 1e-6
        and d["row_sum_max"] <= 1e-6
    )
    archive = Path(dest).with_suffix(".npz")
    if archive.exists() or Path(dest).exists():
        raise FileExistsError("Use new output names")
    np.savez_compressed(
        archive, softmax=recorded["softmax"], layernorm=recorded["layernorm"]
    )
    d["output_sha256"] = hashlib.sha256(archive.read_bytes()).hexdigest()
    with Path(dest).open("x") as file:
        json.dump(d, file, indent=2, allow_nan=False)
    print(
        json.dumps(
            {k: v for k, v in d.items() if k not in ("softmax", "layernorm", "affine")},
            indent=1,
        )
    )
    print(
        [
            (k, d[k]["max_abs"], d[k].get("overhead"))
            for k in ("softmax", "layernorm", "affine")
        ]
    )
    if not d["passed"]:
        raise RuntimeError("accuracy regression")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))
