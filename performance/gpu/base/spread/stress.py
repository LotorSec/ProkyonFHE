"""Additional accuracy-only fixture. No times from these rows enter the comparison."""
import os,sys,run
import numpy as np
from pathlib import Path
def edge_rows(seed,n):
    # Include *every* eligible point on a 13×13×13×13 Cartesian grid.
    grid=np.linspace(-1,1,13)
    rows=np.stack(np.meshgrid(*([grid]*4),indexing="ij"),axis=-1).reshape(-1,4)
    rows=rows[rows.var(axis=1)>=.25]
    rng=np.random.default_rng(seed)
    keep=[rows]
    count=len(rows)
    # Add continuously distributed directions concentrated near the variance floor.
    while count<n:
        v=rng.standard_normal((n,4));v-=v.mean(axis=1,keepdims=True)
        v*=rng.uniform(.50000001,.501,(n,1))/np.sqrt((v*v).mean(axis=1,keepdims=True))
        left=-1-v.min(axis=1);right=1-v.max(axis=1)
        keepers=right>left
        valid=v[keepers]+rng.uniform(left[keepers],right[keepers])[:,None]
        keep.append(valid);count+=len(valid)
    result=np.vstack(keep)[:n].copy()
    run.p.check_fixture(result)
    return result
if __name__=='__main__':
    run.batch=edge_rows
    run.main(str(Path(__file__).with_name('act')),sys.argv[1],32768,800031)
