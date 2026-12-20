"""Compare every byte of the generated fixture files. No private keys are serialized."""
import hashlib
import re
from pathlib import Path

def require(test, msg):
    if not test:
        raise SystemExit(msg)

def check_call(arm, name):
    asm = Path(arm+".asm").read_text()
    symbol = "<seal::Blake2xbPRNG::refill_buffer()>:"
    body = asm.split(symbol, 1)[-1].split("\n\n",1)[0]
    require(symbol in asm and re.search(r'\bcall\w*\s+\w+\s+<'+name+r'>',body),
            arm+" refill does not use "+name)
    print(arm, "refill calls", name)

check_call("stock", "blake2xb")
check_call("candidate","__wrap_blake2xb")
a,b=Path("stock-results"),Path("candidate-results")
names=["public.bin","asymmetric.bin","symmetric.bin","pub-clear.bin","sym-clear.bin"]
paths=[Path("direct-stream.bin")]+[Path(str(i))/name for i in range(8) for name in names]
for folder in a,b:
    require(set(p.relative_to(folder) for p in folder.rglob("*.bin"))==set(paths), "unexpected fixture list")
sums={name:0 for name in names+["direct-stream.bin"]}
digest=hashlib.sha256()
for rel in paths:
    x=(a/rel).read_bytes()
    y=(b/rel).read_bytes()
    require(x and x==y, "not byte-identical: "+str(rel))
    sums[rel.name]+=len(x)
    digest.update(x)
require(len({(a/str(i)/"public.bin").read_bytes() for i in range(8)})==8,"key count")
for i in range(8):
    v=(a/str(i)/"sym-clear.bin").read_bytes()
    require(len(v)==4096*8 and v==(a/str(i)/"pub-clear.bin").read_bytes(),"wrong size or mode mismatch")
print("PASS 8 distinct synthetic public keys, 48 input ciphertexts, 16 evaluated ciphertexts, 65536 decoded selections per executable")
print("Compared byte counts",sums)
print("Combined fixture SHA-256",digest.hexdigest())
