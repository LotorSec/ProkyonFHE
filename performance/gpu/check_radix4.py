"""Check the GPU activation schedule on a CPU using C++20 coroutines.

Run from the candidate ports/a100 directory with an existing SEAL/HEXL
installation: python3 -B check_radix4.py build/deps --out emulation.json

The host executes the actual arithmetic and checks every ciphertext output
against Microsoft SEAL. A coroutine per CUDA lane yields at each block
barrier. The temporary executable never loads CUDA. This cannot establish
device timing, host/device synchronization or CUDA graph correctness.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

# Emulate CUDA vector reads and per-thread private state. The permutation of
# resumed threads changes across stages and covers every lane exactly once.
LANES = r"""
#include <coroutine>
#include <array>
#include <exception>
#include <cstring>
#include <cstdlib>
struct alignas(16) ulonglong2 { unsigned long long x,y; };
inline ulonglong2 __ldg(const ulonglong2* p) {
    ulonglong2 out;
    std::memcpy(&out,p,16);
    return out;
}
struct EmuLane {
    struct promise_type {
        EmuLane get_return_object() {
            return EmuLane{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_always initial_suspend()noexcept{return {};}
        std::suspend_always final_suspend()noexcept{return {};}
        void unhandled_exception(){std::terminate();}
        void return_void(){}
    };
    std::coroutine_handle<promise_type> lane;
};
"""
BLOCK = r"""
template<bool high,bool inv,int kind=0>
inline void runBlock(int block,W*x,const Info*m,const Pair*tw,int single,
        int period,int every,int special,const W*src=nullptr,int l=0,int drop=0,
        W*dst=nullptr,const W*original=nullptr) {
    alignas(16) W scratch[1024]={};
    std::array<EmuLane,256> lanes;
    for(int i=0;i<256;i++) {
        lanes[i]=pass1024<high,inv,kind>(block,i,scratch,x,m,tw,
                       single,period,every,special,src,l,drop,dst,original);
    }
    for(int z=0;z<(high?3:4);z++) {
        for(int i=0;i<256;i++) {
            auto &lane=lanes[(i*101+z*37)&255].lane;
            if(lane.done())std::abort();
            lane.resume();
        }
    }
    for(auto &v:lanes) {
        if(!v.lane.done())std::abort();
        v.lane.destroy();
    }
}
"""


def once(text, old, new):
    if text.count(old) != 1:
        raise RuntimeError(f"Host emulation needs updating at {old!r}")
    return text.replace(old, new)


def kernel_model(source):
    # The CPU model initially excludes the shared-memory transforms. Compile
    # the candidate body on the host, renaming only the lane environment and
    # barriers. Reuse the candidate wrappers and their original arguments.
    split = source.index("#ifdef __CUDACC__\n// Fuse")
    start = source.index("template<int kind>", split)
    end = source.index("#else\ntemplate<bool high,bool inv,int kind=0>", start)
    wrappers = source.index('extern "C" __global__ void vr_fend', end)
    stop = source.index('#else\ninline void vr_fend', wrappers)
    body = source[start:end]
    body = body.replace("__device__ __forceinline__", "inline")
    body = once(body, '#if VR_RADIX4\nextern "C" { __device__ unsigned prokyon_radix=4; }', '')
    body = once(body, "inline void pass1024(", "inline EmuLane pass1024(int block,int thread,W* scratch,")
    body = once(body, "__shared__ __align__(16) W scratch[1024];", "")
    body = body.replace("threadIdx.x", "thread").replace("blockIdx.x", "block")
    body = once(body, "__syncthreads();", "co_await std::suspend_always{};")
    entry = source[wrappers:stop]
    entry = once(entry, "#endif\n#define PASS", "#define PASS")
    entry = entry.replace('extern "C" __global__', 'inline')
    entry = entry.replace("pass1024<", "if(count%512==0)runBlock<")
    entry = entry.replace(">(x,m,tw,", ">(count/512,x,m,tw,")
    if entry.count(">(count/512,x,m,tw,") != 3:
        raise RuntimeError("Unexpected transform wrappers")
    return "#define VR_RADIX4 1\n" + source[:split] + LANES + body + BLOCK + entry


def evaluator_model(source):
    cut = source.index("    void transform(W*")
    host = source[:cut] + source[cut:].replace("#ifdef VR_CUDA", "#if 1")
    host = once(host, "bool radix=false,fast=false;", "bool radix=true,fast=true;")
    host = once(host, "++launches;", "++launches; ++counters[name];")
    # Fail closed if a source change diverts the optimized path to CPU stubs.
    host = once(host, "~Engine(){delete[] base;}", r"""
    map<string,size_t> counters;
    ~Engine(){
        delete[] base;
        for(auto k:{"vr_fend","vr_switch_pair","vr_pt_mul","vr_g3","vr_flo"})
            if(!counters[k]) std::abort();
    }""")
    return host


def check(source, prefix, cases, folder):
    include = prefix / "include"
    config = include / "SEAL-4.1/seal/util/config.h"
    if not config.is_file():
        raise ValueError("Provide the installation prefix containing include/SEAL-4.1")
    inputs = {}
    for pattern in ["kernels.cu", "engine.hpp", "*.inc", "generate.py", "point_ops.py",
                    "measure.py", "spread/*.py", "spread/act.cpp", "spread/constants.txt"]:
        for path in source.glob(pattern):
            if path.name in {"baseline.inc", "circuit.inc"}:
                continue
            name = str(path.relative_to(source))
            inputs[name] = hashlib.sha256(path.read_bytes()).hexdigest()
            dest = folder / name
            dest.parent.mkdir(exist_ok=True, parents=True)
            shutil.copyfile(path, dest)
    for name, convert in [("kernels.cu", kernel_model), ("engine.hpp", evaluator_model)]:
        dest = folder / name
        dest.write_text(convert(dest.read_text()))
    env = os.environ.copy()
    for flag in ("VR_STAGED", "VR_SEPARATE", "VR_UNFUSED"):
        env.pop(flag, None)
    env.update(VR_POINT="1", OPENBLAS_NUM_THREADS="1")
    env.setdefault("OMP_NUM_THREADS", "4")
    subprocess.run([sys.executable, "-B", "generate.py"], cwd=folder, env=env, check=True)
    flags = ["-std=c++20", "-O2", "-fno-strict-aliasing", "-march=native",
             "-fopenmp", "-I"+str(include / "SEAL-4.1"), "-I"+str(include),
             "-I"+str(include / "cpu_features"), "main.cpp", "-o", "emubench",
             "-L"+str(prefix / "lib"), "-lseal-4.1", "-lhexl", "-lcpu_features", "-ldl"]
    if "#define SEAL_USE_ZSTD" in config.read_text():
        flags.append("-lzstd")
    subprocess.run([os.getenv("CXX", "g++"), *flags], cwd=folder, env=env, check=True)
    subprocess.run([sys.executable, "-B", "measure.py", "./emubench", "-", "--runs", "1",
                    "--cases", str(cases), "--out", "raw.json"], cwd=folder, env=env,
                   stdout=subprocess.DEVNULL, check=True)
    data = json.loads((folder / "raw.json").read_text())
    if not data["passed"] or len(data["cases"]) != cases:
        raise RuntimeError("Invalid host emulation results")
    results = []
    for row in data["cases"]:
        run = row["benchmark"]
        if (not row["passed"] or run["gpu_ms"] or run["words_per_pair"] <= 0
                or run["words_compared"] < run["words_per_pair"] or row["rows"] != 32768):
            raise RuntimeError("Output checks missing")
        record = dict(seed=row["seed"], rows=row["rows"], input_sha256=row["input_sha256"],
                      nodes=run["nodes"], matched_output_words=run["words_per_pair"],
                      softmax_error=row["softmax"]["max_abs"], layernorm_error=row["layernorm"]["max_abs"],
                      row_sum_error=row["row_sum_max"])
        results.append(record)
        print("PASS", row["seed"], record["matched_output_words"], "SEAL words, nodes", run["nodes"])
    return dict(mode="CPU coroutine emulation", gpu_executed=False, passed=True,
                max_absolute_error_limit=data["max_abs_limit"], cases=results, source_sha256=inputs)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("prefix", type=Path, help="SEAL and HEXL installation prefix")
    ap.add_argument("--source", type=Path, default=Path.cwd(), help="Candidate A100 source folder")
    ap.add_argument("--cases", choices=[1, 2, 3], type=int, default=3)
    ap.add_argument("--out", type=Path)
    args = ap.parse_args()
    if args.out and args.out.exists():
        ap.error("Use a new output path")
    with tempfile.TemporaryDirectory() as directory:
        data = check(args.source.resolve(), args.prefix.resolve(), args.cases, Path(directory))
    if args.out:
        with args.out.open("x") as fh:
            json.dump(data, fh, indent=2, sort_keys=True, allow_nan=False)
            fh.write("\n")
    print("CPU emulation only. No GPU timings were collected.")


if __name__ == "__main__":
    main()
