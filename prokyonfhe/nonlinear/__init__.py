"""Evaluate bounded four-column Softmax and LayerNorm locally using CKKS."""

import hashlib
import os
from pathlib import Path
import platform
import subprocess
import sys
import tempfile

import numpy as np

from .fixtures import ROWS, coefficients, layernorm_float64, softmax_float64, validate_domain


_SOURCE = Path(__file__).resolve().parent
_FILES = ("evaluate.cpp", "service.cpp", "candidate.inc", "bothntt.hpp", "frames.hpp", "deps.sh")


def _run_build(command):
    try:
        subprocess.run(command, stdout=sys.stderr, check=True)
    except subprocess.CalledProcessError as exc:
        raise RuntimeError("Native build failed. See compiler output above.") from exc


def _native():
    """Build once for these sources, host features, and dependency prefix."""
    if platform.system() != "Linux" or platform.machine() != "x86_64":
        raise RuntimeError("The nonlinear module requires Linux on x86-64.")
    import fcntl

    flags = next(line.split() for line in Path("/proc/cpuinfo").read_text().splitlines()
                 if line.startswith("flags"))
    missing = {"avx2", "fma", "avx512f", "avx512dq", "avx512ifma", "sse4_2"} - set(flags)
    if missing:
        raise RuntimeError("Missing CPU features: " + ", ".join(sorted(missing)))
    base = Path(os.environ.get("XDG_CACHE_HOME") or Path.home() / ".cache").resolve()
    cache = base / "prokyonfhe"
    cache.mkdir(mode=0o700, parents=True, exist_ok=True)
    if cache.is_symlink() or cache.stat().st_uid != os.getuid() or cache.stat().st_mode & 0o022:
        raise RuntimeError("Choose a private XDG_CACHE_HOME directory.")
    signature = hashlib.sha256(" ".join(flags).encode())
    signature.update((_SOURCE / "deps.sh").read_bytes())
    package = cache / ("build-" + signature.hexdigest()[:16])
    supplied = os.environ.get("PREFIX")
    prefix = Path(supplied).resolve() if supplied else package / "deps"
    signature.update(str(prefix).encode())
    for name in _FILES:
        signature.update((_SOURCE / name).read_bytes())
    executable = cache / ("evaluate-" + signature.hexdigest()[:24])
    with (cache / "build.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        if executable.is_file():
            return executable
        if not supplied and not (package / "ready").is_file():
            with tempfile.TemporaryDirectory(dir=cache) as tmp:
                _run_build(["bash", str(_SOURCE / "deps.sh"), f"{tmp}/build"])
                (Path(tmp) / "build" / "ready").touch()
                os.replace(Path(tmp) / "build", package)
        if not (prefix / "include" / "SEAL-4.1").is_dir():
            raise RuntimeError(f"SEAL 4.1 headers were not found under {prefix}.")
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            target = Path(tmp) / "evaluate"
            _run_build([
                "g++", "-std=c++17", "-O3", "-DNDEBUG", "-march=native", "-fopenmp",
                f"-I{prefix}/include/SEAL-4.1", f"-I{prefix}/include",
                f"-I{prefix}/include/cpu_features", str(_SOURCE / "evaluate.cpp"),
                "-o", str(target), f"-L{prefix}/lib", "-lseal-4.1",
                "-lzstd", "-lhexl", "-lcpu_features", "-ldl",
            ])
            os.replace(target, executable)
    return executable


def evaluate(rows):
    """Return decrypted Softmax and LayerNorm results for 1 to 32,768 real rows.

    Each row needs four values in [-1, 1] and population variance >= 0.25.
    The local owner checks the actual encrypted output against a NumPy reference.
    Raises ValueError for unsupported input and RuntimeError for a failed evaluation.
    """
    values = np.asarray(rows)
    if values.ndim != 2 or values.shape[1] != 4 or not 1 <= len(values) <= ROWS:
        raise ValueError("Provide 1 to 32768 rows of four numbers each.")
    if values.dtype.kind not in "iuf":
        raise ValueError("Rows must contain real numbers.")
    values = np.asarray(values, dtype="<f8")
    validate_domain(values)
    padded = np.empty((ROWS, 4), dtype="<f8")
    padded[:len(values)] = values
    padded[len(values):] = [-0.75, -0.75, 0.75, 0.75]
    truth = np.stack([softmax_float64(padded), layernorm_float64(padded)])
    payload = padded.tobytes() + truth.tobytes() + np.concatenate(coefficients()).tobytes()
    executable = _native()
    env = {k: v for k, v in os.environ.items()
           if not k.startswith(("OMP_", "VR_", "GOMP_"))}
    env.update(OMP_NUM_THREADS=str(min(len(os.sched_getaffinity(0)), 8)),
               OMP_DYNAMIC="FALSE", GOMP_SPINCOUNT="5000",
               VR_ROWS="2", VR_RELIN="1", VR_DYAD="1", VR_RESCALE="1")
    process = subprocess.run([str(executable)], input=payload, capture_output=True, env=env)
    if process.returncode or len(process.stdout) != truth.nbytes:
        detail = process.stderr.decode(errors="replace").strip() or "incomplete output"
        raise RuntimeError(f"Encrypted evaluation failed. {detail}")
    output = np.frombuffer(process.stdout, dtype="<f8").reshape(truth.shape)[:, :len(values)]
    error = float(np.max(np.abs(output - truth[:, :len(values)])))
    if not np.isfinite(error) or error >= 1e-6:
        raise RuntimeError("Decoded output exceeded the numerical tolerance.")
    return {"softmax": output[0].tolist(), "layernorm": output[1].tolist(),
            "max_abs_error": error}


__all__ = ["evaluate"]
