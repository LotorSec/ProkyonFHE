"""Synchronized clients. The denominator covers all concurrent requests."""
import csv
import hashlib
import json
import math
import os
import re
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from statistics import median
from bench import fixture
from smoke import settings
if not __debug__:
    raise RuntimeError("Keep Python assertions enabled for synchronized trials.")

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def pct(values, p):
    return sorted(values)[math.ceil(len(values) * p) - 1]

def group_tag(i, r):
    return f'round{r:02d}-lane{i}'

def fixture_set(folder, n, seeds):
    lanes = []
    for i, seed in enumerate(seeds):
        p = folder / f'client{i}'
        p.mkdir()
        fixture(p, n, 0, seed)
        lanes.append(dict(seed=seed, raw=sha(p / 'packed'), oracle=sha(p / 'oracle'), cpu=f'{3 * i}-{3 * i + 2}'))
    return lanes

def launch(root, n, reps, arm, clients=3):
    """Release ready clients on one signal, keeping setup outside the warm clock."""
    root.mkdir()
    assert clients in [1, 2, 3] and os.sched_getaffinity(0) >= set(range(3 * clients))
    env = settings()
    env['PROKYON_TEST_BARRIER'] = '1'
    captures = []
    with tempfile.TemporaryDirectory(dir=root) as folder:
        folder = Path(folder)
        cfg = fixture_set(folder, n, [934480 + 3 * int(root.name.split('_')[0]) + i for i in range(clients)])
        for r in range(reps):
            processes = []
            launch_ns = time.monotonic_ns()
            try:
                for i, row in enumerate(cfg):
                    p = folder / f'client{i}'
                    tag = root / group_tag(i, r)
                    with tag.with_suffix('.csv').open('xb') as out:
                        proc = subprocess.Popen(['taskset', '-c', row['cpu'], 'bin/' + arm, 'wide', str(n), '0', p / 'packed', p / 'out'], env=env, stdout=out, stdin=subprocess.PIPE, stderr=subprocess.PIPE, start_new_session=True, bufsize=0)
                        processes.append(proc)

                def wait_ready(signum, frame):
                    raise TimeoutError('setup')
                signal.signal(signal.SIGALRM, wait_ready)
                signal.alarm(30)
                beginnings = []
                for proc in processes:
                    logs = b''
                    while True:
                        line = proc.stderr.readline()
                        assert line, line
                        logs += line
                        if line == b'ready\n':
                            break
                    beginnings.append(logs)
                signal.alarm(0)
                go = time.monotonic_ns()
                for proc in processes:
                    if proc.stdin.write(b'G') != 1:
                        raise RuntimeError('Client release failed')
                for proc in processes:
                    if proc.wait(timeout=90) != 0:
                        raise RuntimeError('Selector worker failed')
                finish = time.monotonic_ns()
                trials = []
                for i, proc in enumerate(processes):
                    tag = root / group_tag(i, r)
                    log = tag.with_suffix('.log')
                    log.write_bytes(beginnings[i] + proc.stderr.read())
                    p = folder / f'client{i}'
                    assert (p / 'out').stat().st_size == n * 8192 and sha(p / 'out') == cfg[i]['oracle']
                    trials.append(dict(digest=sha(p / 'out'), csv=sha(tag.with_suffix('.csv')), log=sha(log)))
                    (p / 'out').unlink()
                captures.append(dict(begin=launch_ns, go=go, finish=finish, trials=trials))
                print(r, 'complete', round(n * 4096 * clients * 1000.0 / (finish - go), 3), 'M/s', flush=True, file=sys.stderr)
            finally:
                signal.alarm(0)
                for proc in processes:
                    if proc.poll() is None:
                        os.killpg(proc.pid, signal.SIGTERM)
                        proc.wait()
    result = dict(n=n, reps=reps, arm=arm, binary=sha(Path('bin') / arm), clients=clients, cfg=cfg, captures=captures)
    (root / 'checks.json').write_text(json.dumps(result, indent=2) + '\n')

def audit(root):
    """Recreate inputs and check timing boundaries and output digests."""
    x = json.loads((root / 'checks.json').read_text())
    n = x['n']
    reps = x['reps']
    clients = x['clients']
    cfg = x['cfg']
    assert n >= 100 and clients == len(cfg) and (len(x['captures']) == reps)
    assert len({z['oracle'] for z in cfg}) == clients
    with tempfile.TemporaryDirectory() as tmp:
        assert cfg == fixture_set(Path(tmp), n, [934480 + 3 * int(root.name.split('_')[0]) + i for i in range(clients)])
    rates = []
    latency = []
    for r, run in enumerate(x['captures']):
        assert len(run['trials']) == clients
        first = []
        last = []
        for i, trial in enumerate(run['trials']):
            tag = root / group_tag(i, r)
            data = tag.with_suffix('.csv')
            log = tag.with_suffix('.log')
            assert trial['csv'] == sha(data) and trial['log'] == sha(log) and (trial['digest'] == cfg[i]['oracle'])
            t = log.read_text()
            assert 'encryption_mode=public_key transport=shared_ciphertext direct_request=1' in t
            assert 'packing=parallel replay_schedule=inline_after_send' in t
            assert 'mismatched_reply=rejected_before_decryption\nready\nfirst_ns=' in t
            assert 'request_bytes=221377 response_bytes=110664 setup_bytes=130' in t
            assert 'pin_lanes=' + ','.join(map(str, range(3 * i, 3 * i + 3))) in t
            first.append(int(re.search('first_ns=(\\d+)', t)[1]))
            last.append(int(re.search('last_ns=(\\d+)', t)[1]))
            assert run['begin'] < run['go'] <= first[-1] < last[-1] <= run['finish']
            rows = list(csv.DictReader(data.open()))
            assert len(rows) == n and sum((int(s['total_ns']) for s in rows)) <= last[-1] - first[-1]
            for j, s in enumerate(rows):
                assert int(s['sample']) == j and 0 < int(s['arithmetic_ns']) <= int(s['total_ns']) <= int(s['checked_total_ns'])
                assert s['phase'] == 'warm' and int(s['setup_ns']) == 0
                assert int(s['total_ns']) >= sum((int(s[k]) for k in ['pack_encrypt_ns', 'join_ns', 'checked_decode_ns']))
                assert int(s['join_ns']) >= max(int(s['worker_ns']), int(s['verifier_ns']))
            latency.extend((int(s['total_ns']) for s in rows))
        k = 4096 * n * clients * 1000000000.0
        rates.append(dict(first_to_last=k / (max(last) - min(first)), warm_wall=k / (run['finish'] - run['go']), launch_wall=k / (run['finish'] - run['begin'])))
    return dict(arm=x['arm'], clients=clients, n=n, rounds=reps,
                outputs=4096 * n * clients * reps, latency_us=median(latency) / 1000.0,
                p95_us=pct(latency, 0.95) / 1000.0, p99_us=pct(latency, 0.99) / 1000.0,
                summary={k: dict(median=median((r[k] for r in rates)), min=min((r[k] for r in rates)), max=max((r[k] for r in rates)), reached=sum((r[k] >= 10000000.0 for r in rates))) for k in rates[0]}, rates=rates)

if __name__ == '__main__':
    root = Path(sys.argv[1])
    if len(sys.argv) > 2:
        launch(root, int(sys.argv[2]), int(sys.argv[3]), sys.argv[4], int(sys.argv[5]))
    print(json.dumps(audit(root), indent=2, allow_nan=False))
