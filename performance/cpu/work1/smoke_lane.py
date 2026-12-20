"""Run the release fixture and one fresh key session on each wire profile."""
import csv, io, os, subprocess, tempfile
from pathlib import Path
from smoke import settings
from bench import fixture

def main():
    if not __debug__:
        raise RuntimeError("Run Python without -O")
    for profile in ("wide", "compact"):
        with tempfile.TemporaryDirectory() as d:
            p=Path(d)
            warm=20
            cold=1
            fixture(p,warm,cold,544832)
            cmd=[Path(os.getenv("CHECK_BINARY",Path(__file__).resolve().parent/"bin"/"packed_lane")),profile,str(warm),str(cold),p/"packed",p/"reply"]
            run=subprocess.run(cmd,env=settings(),capture_output=True,text=True,timeout=30)
            if run.returncode:
                print(run.stderr)
                run.check_returncode()
            assert 'mismatched_reply=rejected_before_decryption' in run.stderr
            assert 'encryption_mode=public_key' in run.stderr
            assert (p/"reply").read_bytes()==(p/"oracle").read_bytes()
            rows=list(csv.DictReader(io.StringIO(run.stdout)))
            assert [r["phase"] for r in rows]==["warm"]*warm+["cold"]*cold
            for r in rows:
                assert int(r["total_ns"])>=sum(int(r[k]) for k in ("pack_encrypt_ns","join_ns","checked_decode_ns"))
            print(profile,"PASS",warm,"warm",cold,"cold, public encryption, rejection and oracle")
if __name__=="__main__":
    main()
