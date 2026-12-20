"""One full synthetic input file and an independent NumPy oracle per client."""
import numpy as np

N = 4096


def fixture(root, warm, cold, selected_seed=N):
    def random_case(rng):
        flags = rng.integers(0, 2, N, dtype=np.uint8)
        data = rng.bytes(4 * N)
        raw = data + np.packbits(flags, bitorder="little").tobytes()
        left, right = np.frombuffer(data, dtype="<u2").reshape(2, N)
        expected = np.where(flags, left, right).astype("<u2").tobytes()
        return raw, expected

    with (root / "packed").open("xb") as raw, (root / "oracle").open("xb") as oracle:
        for i in range(4):
            a = np.resize(
                np.array([0, 65535, 32767, 32768, 65534, 1, 1, 65535], dtype="<u2"), N
            )
            b = np.roll(a, i)
            f = np.full(N, i % 2, dtype=np.uint8)
            raw.write(
                a.tobytes() + b.tobytes() + np.packbits(f, bitorder="little").tobytes()
            )
        for count, seed in ((warm, selected_seed), (cold, selected_seed + 1)):
            rng = np.random.default_rng(seed)
            for _ in range(count):
                request, answer = random_case(rng)
                raw.write(request)
                oracle.write(answer)
