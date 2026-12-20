"""Compile a standalone CUDA C++ kernel translation unit using NVRTC and ptxas.
Requires no GPU. This checks code generation and cannot verify GPU execution.
"""
import argparse
import ctypes as c
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

def sha(data):
    return hashlib.sha256(data).hexdigest()

def resolve():
    roots = [Path(__file__).resolve().parent / 'pkgs'] + [Path(p) for p in sys.path if p]
    def wheel(name):
        return next((p/'nvidia'/name for p in roots if (p/'nvidia'/name).is_file()),None)
    nv = os.getenv('NVRTC_LIB') or wheel('cuda_nvrtc/lib/libnvrtc.so.12') or 'libnvrtc.so.12'
    exe = os.getenv('PTXAS') or wheel('cuda_nvcc/bin/ptxas') or shutil.which('ptxas')
    if not exe:
        raise RuntimeError("Set PTXAS to the path of NVIDIA ptxas")
    return str(nv),str(exe)

def compile_ptx(source, arch, flags):
    nv,exe = resolve()
    lib=c.CDLL(nv)
    V,S,I,Z=c.c_void_p,c.c_char_p,c.c_int,c.c_size_t
    P=c.POINTER
    def bind(name,*args,restype=I):
        f=getattr(lib,'nvrtc'+name)
        f.argtypes=list(args)
        f.restype=restype
        return f
    msg=bind('GetErrorString',I,restype=S)
    def check(code):
        if code!=0:
            raise RuntimeError(msg(code).decode())
    major,minor=I(),I()
    check(bind('Version',P(I),P(I))(c.byref(major),c.byref(minor)))
    version=f'{major.value}.{minor.value}'
    program=V()
    check(bind('CreateProgram',P(V),S,S,I,P(S),P(S))(c.byref(program),source.read_bytes(),source.name.encode(),0,None,None))
    try:
        options=['--std=c++17','--gpu-architecture=compute_'+arch,'--include-path='+str(source.resolve().parent),*flags]
        args=(S*len(options))(*(o.encode() for o in options))
        result=bind('CompileProgram',V,I,P(S))(program,len(args),args)
        def text(name):
            size=Z()
            check(bind('Get'+name+'Size',V,P(Z))(program,c.byref(size)))
            if size.value==0:return b''
            buf=c.create_string_buffer(size.value)
            check(bind('Get'+name,V,V)(program,buf))
            return buf.value
        log=text('ProgramLog').decode(errors='replace')
        if log:
            print(log,file=sys.stderr,end='')
        check(result)
        return text('PTX'),version,exe,log
    finally:
        check(bind('DestroyProgram',P(V))(c.byref(program)))

def build(src, dest, arch, flags=()):
    ptx,ver,exe,log=compile_ptx(src,arch,flags)
    names=re.findall(r'\.entry\s+([\w$]+)\s*\(',ptx.decode())
    if not names:raise ValueError('No device kernel entry points found')
    dest.mkdir(exist_ok=True,parents=True)
    name=f'{src.stem}.sm_{arch}'
    ptxpath=dest/(name+'.ptx')
    cubin=dest/(name+'.cubin')
    ptxpath.write_bytes(ptx)
    av=subprocess.check_output([exe,'--version'],text=True).splitlines()
    run=subprocess.run([exe,'--gpu-name=sm_'+arch,'-v','--warn-on-spills','-o',cubin,ptxpath],
             text=True,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
    if run.returncode!=0:raise RuntimeError(run.stdout)
    if cubin.read_bytes()[:4]!=b'\x7fELF':raise RuntimeError("ptxas produced an invalid ELF")
    meta=dict(source=src.name,source_sha256=sha(src.read_bytes()),target='sm_'+arch,nvrtc=ver,
              ptxas=av[-2:],entries=names,flags=['--std=c++17','--gpu-architecture=compute_'+arch,*flags],
              ptx_bytes=len(ptx),ptx_sha256=sha(ptx),cubin_bytes=cubin.stat().st_size,cubin_sha256=sha(cubin.read_bytes()),
              nvrtc_log=log.splitlines(),ptxas_log=run.stdout.splitlines(),gpu_executed=False)
    (dest/(name+'.json')).write_text(json.dumps(meta,indent=2)+'\n')
    print(f"{name}: {len(names)} CUDA entries, PTX {len(ptx)} bytes, cubin {cubin.stat().st_size} bytes. Compilation only.")
    return meta

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source',type=Path)
    parser.add_argument('dest',type=Path)
    parser.add_argument('--arch',default='86',choices=['80','86','89','90'])
    parser.add_argument('-D',dest='defines',action='append',default=[])
    parser.add_argument('-I',dest='includes',action='append',default=[])
    a=parser.parse_args()
    build(a.source,a.dest,a.arch,['-D'+d for d in a.defines]+['-I'+d for d in a.includes])
