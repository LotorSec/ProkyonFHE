"""Build an isolated event-instrumented v7 client from the completed GPU replay."""
import argparse
from pathlib import Path
import hashlib
import json
import shlex
import shutil
import subprocess

EXPECTED = {
    "driver6.cpp": "d6e39dffed5a7918c86abae96ff7ea7ce22886e37b35ba24d2580f0ae5aebc6b",
    "choices.json": "d377332e5ac198caa4211a8460f5923d79432f4a98aab788576c640097cf3f2b",
    "cheddar/src/extension/BootContext.cpp": "d616737adb69f140814239d2245b46a0558653b6309c31a0a018f8078ba3c14a",
    "cheddar/src/core/Context.cpp": "8ff79703967d08a3868f33036645be95de588f4377be9f7571669ada2c877478",
    "cheddar/src/extension/EvalPoly.cpp": "3690967fb446fc90476286d041dbdca1a0d0dbf577462195c93d5b76a9e582a9",
    "cheddar/src/extension/EvalMod.cpp": "9064adbd85022799196a2f7648f893d9f585a18301fd40307424d936b43c6800",
    "cheddar/build/unittest/bootparam_35_stc_first.json": "1445bc851163c2635242b2ccd4d3022dd388d3a6dbb7d0b6368602f68ae1581d",
}

MARKERS = r"""
#include <stdexcept>
namespace {
thread_local cudaEvent_t* profile_events = nullptr;
thread_local unsigned profile_next = 0;
thread_local cudaStream_t profile_origin = nullptr;
}
extern "C" void pk_mark(unsigned index) {
    if (!profile_events) return; // uninstrumented warm-up and initialization
    if (index != profile_next || index >= 8 || cheddar::gpu::stream() != profile_origin)
        throw std::runtime_error("Unexpected refresh path or missing stream join");
    auto status = cudaEventRecordWithFlags(profile_events[index], profile_origin,
                                           cudaEventRecordExternal);
    if (status != cudaSuccess) throw std::runtime_error(cudaGetErrorString(status));
    ++profile_next;
}
extern "C" void pk_capture(cudaEvent_t* events) {
    if (events) {
        profile_events = events;
        profile_next = 0;
        profile_origin = cheddar::gpu::stream();
    } else {
        profile_events = nullptr;
        if (profile_next != 8) throw std::runtime_error("Incomplete stage capture");
    }
}
"""
CLIENT = r"""
extern "C" void pk_capture(cudaEvent_t*);
extern "C" void pk_mark(unsigned);
struct ProfileEvents {
    cudaEvent_t event[8]{};
    static void check(cudaError_t s) {
        if (s != cudaSuccess) throw std::runtime_error(cudaGetErrorString(s));
    }
    ProfileEvents() {
        for (auto& e : event) check(cudaEventCreateWithFlags(&e, cudaEventDefault));
    }
    ~ProfileEvents() { for (auto e : event) if(e) cudaEventDestroy(e); }
    void emit(int index, int kind) const {
        float ms[8]{};
        // The original driver synchronized the graph before validating all outputs.
        // Read each interval before another replay can overwrite the timestamps.
        for (int i=0; i<7; ++i)
            check(cudaEventElapsedTime(&ms[i], event[i], event[i+1]));
        check(cudaEventElapsedTime(&ms[7], event[0], event[7]));
        std::cout << "PK_STAGE " << index << " " << kind;
        for (float x : ms) std::cout << " " << 1000.0 * x;
        std::cout << std::endl;
    }
};
"""


def replace(source, old, new):
    if source.count(old) != 1:
        raise ValueError("unexpected source around " + old)
    return source.replace(old, new)


def instrument(boot, driver):
    boot = replace(boot, "namespace cheddar {", MARKERS + "\nnamespace cheddar {")
    for number, line in enumerate((
        "    SlotToCoeff(main_ct, num_slots, *working_ct, evk_map, min_ks);",
        "  Trace(main_ct, num_slots, (half_degree / num_slots), main_ct, evk_map);",
        "  CoeffToSlot(main_ct, num_slots, main_ct, evk_map, min_ks);",
        "    this->MultImaginaryUnit(ct_conj, ct_conj);\n    static const bool paired",
    ), 1):
        start = line.split("\n")[0]
        boot = replace(boot, line, line.replace(start, start + f"\n    pk_mark({number});"))
    boot = replace(boot, "    this->Add(res, res, ct_conj);",
                   "    pk_mark(5);\n    this->Add(res, res, ct_conj);")
    driver = replace(driver, "namespace fixtures {", CLIENT+"\nnamespace fixtures {")
    driver = replace(driver, "    gpu::Graph graph;", "    ProfileEvents events;\n    gpu::Graph graph;")
    driver = replace(driver, "        cc->Boot(tmp,in,ev);",
                     "        pk_capture(events.event);\n        pk_mark(0);\n        cc->Boot(tmp,in,ev);\n        pk_mark(6);")
    driver = replace(driver, "        cc->Copy(recorded,tmp);",
                     "        cc->Copy(recorded,tmp);\n        pk_mark(7);\n        pk_capture(nullptr);")
    boundary = "        const auto done_all=Clock::now();"
    driver = replace(driver, boundary, boundary+"\n        if(write) events.emit(index,kind);")
    return boot, driver


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(work, out):
    work, out = work.resolve(), out.resolve()
    if out.exists() or " " in str(work)+str(out):
        raise ValueError("Use a new directory and paths without spaces")
    for name, expected in EXPECTED.items():
        if digest(work/name) != expected:
            raise ValueError(f"Expected the v7 replay version of {name}")
    root = work/"cheddar"
    base = root/"build"
    if digest(base/"libcheddar.so") != digest(work/"parallel/libcheddar.so"):
        raise ValueError("The last build must be the parallel v7 library")
    out.mkdir(parents=True)
    boot, driver = instrument((root/"src/extension/BootContext.cpp").read_text(),
                              (work/"driver6.cpp").read_text())
    db=json.loads((base/"compile_commands.json").read_text())
    prior = Path(db[0]["directory"]).parent
    for source, text, name, rule, product in (
        ("src/extension/BootContext.cpp",boot,"BootContext.cpp","cheddar","libcheddar.so"),
        ("unittest/Bootstrapping.cpp",driver,"driver_profile.cpp","boot_test","prokyon_profile")
    ):
        match, = [r for r in db if Path(r["file"])==prior/source]
        src, obj = out/name, out/(name+".o")
        src.write_text(text)
        cmd = shlex.split(match["command"].replace(str(prior),str(root)))
        cmd[cmd.index(str(root/source))] = str(src)
        orig_obj = cmd[cmd.index("-o")+1]
        cmd[cmd.index("-o")+1] = str(obj)
        if rule == "boot_test":
            cmd += ["-I"+str(root/"unittest"),"-I"+str(work),"-ffp-contract=off"]
        subprocess.run(cmd,cwd=base,check=True)
        link = shlex.split(subprocess.check_output(
            ["ninja","-t","commands",rule],cwd=base,text=True).strip().splitlines()[-1])
        if link[:2]==[":","&&"]: link=link[2:]
        if link[-2:]==["&&",":"]: link=link[:-2]
        if "&&" in link: raise ValueError("Unexpected linker command")
        link[link.index(orig_obj)] = str(obj)
        link[link.index("-o")+1] = str(out/product)
        for i, arg in enumerate(link):
            if arg.startswith("-Wl,--dependency-file="):
                link[i]="-Wl,--dependency-file="+str(out/(name+".d"))
        if rule=="boot_test":
            link[link.index("libcheddar.so")] = str(out/"libcheddar.so")
            link.insert(1,"-Wl,-rpath,"+str(out))
        subprocess.run(link,cwd=base,check=True)
    for name in ("choices.json","audit6.py","cheddar_records.py"):
        shutil.copy2(work/name,out/name)
    files = ["choices.json","audit6.py","cheddar_records.py","prokyon_profile","libcheddar.so"]
    (out/"profile.sha256").write_text("".join(f"{digest(out/f)}  {f}\n" for f in files))


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("work",type=Path)
    p.add_argument("output",type=Path)
    a=p.parse_args()
    build(a.work,a.output)
