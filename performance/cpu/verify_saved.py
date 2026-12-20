"""Verify archived CPU runs in private temporary folders, without changing the checkout."""
from pathlib import Path
import json
import shutil
import subprocess
import sys
import tarfile
import tempfile

ROOT = Path(__file__).resolve().parent
ARMS = ('release', 'candidate', 'clear')
RECORDS = ('0.csv', '1.csv', '2.csv', '0.log', '1.log', '2.log', 'checks.json')
ROUNDS = {'results': 12, 'pilot1': 3, 'pilot2': 4, 'pilot3': 4}


def unpack(source, dest, rounds):
    """Only copy expected ordinary files into a new directory."""
    if json.loads((source / 'manifest.json').read_text())['rounds'] != rounds:
        raise ValueError('Round count mismatch')
    dest.mkdir()
    for name in ('manifest.json', 'results.json'):
        shutil.copyfile(source / name, dest / name)
    expected = {f'{i:02}_{arm}/{file}' for i in range(rounds)
                for arm in ARMS for file in RECORDS}
    for path in sorted(source.glob('*.tar.xz')):
        with tarfile.open(path, 'r:xz') as archive:
            for entry in archive:
                if entry.name not in expected or not entry.isfile() or not 0 < entry.size <= 300000:
                    raise ValueError(f'Unexpected CPU evidence in {path.name}')
                expected.remove(entry.name)
                target = dest / entry.name
                target.parent.mkdir(exist_ok=True)
                with archive.extractfile(entry) as src, target.open('xb') as dst:
                    shutil.copyfileobj(src, dst)
    if expected:
        raise ValueError(f'Missing {len(expected)} CPU records')


def main():
    with tempfile.TemporaryDirectory() as tmp:
        for name, rounds in ROUNDS.items():
            print('Verifying CPU', name, flush=True)
            dest = Path(tmp) / name
            unpack(ROOT/name, dest, rounds)
            subprocess.run([sys.executable, '-B', str(ROOT/'run/paired_cpu.py'),
                            'verify', str(dest)], check=True)


if __name__ == '__main__':
    main()
