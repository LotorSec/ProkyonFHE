"""Apply the recorded client, scratch-space and FFT changes in sequence."""
import hashlib
import shutil
from pathlib import Path
import fft9, patch7, slab, vector11

def require(ok,msg):
    if not ok:raise ValueError(msg)

def source(src):
    out=patch7.modify(src)
    require(patch7.modify(out,True)==src,'unexpected original client')
    # In the separate verification process only, expose which ranges returned early.
    out=patch7.once(out,'stop,out5.data(),scale)) return;', '''stop,out5.data(),scale)){
        if(check5) std::fprintf(stderr,"VR8_RANGE %d %d\\n",start7,stop);
        return;
      }''')
    out=patch7.once(out,'  if(!host7_encoded) {','''  if (const char *m=std::getenv("CHEDDAR_DECODE"); m && !std::strcmp(m,"check"))
    std::fprintf(stderr,"VR8_ENC %d\\n",int(host7_encoded));
  if(!host7_encoded) {''')
    return out

def checked(text, digest):
    actual = hashlib.sha256(text.encode()).hexdigest()
    if actual != digest:
        raise ValueError(f"Unexpected source digest {actual} (expected {digest})")
    return text

if __name__ == '__main__':
    root = Path("cheddar")
    slab.run(root)
    f = root / "src/core/Encode.cpp"
    header = f.with_name("VRHost7.h")
    if header.exists():
        raise FileExistsError(header)
    shutil.copyfile(Path(__file__).with_name(header.name), header)
    first = checked(source(f.read_text()), "02286d7888da0e11d73f6cfecb32f71b95e466dfce7940740febb9f18a340776")
    cached = checked(fft9.change(first), "62621137cc68b66f3675b7289ad14c47474e0202c2740415d8647b80435a2e0b")
    final = checked(vector11.patch(cached), "b0df5d74f12f8630e56c16c333af0c9bf241b802e04feabc5109102b56f908fd")
    f.write_text(final)
