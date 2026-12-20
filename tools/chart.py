"""Build the README chart from the two B300 studies. No plotting library required."""
import csv
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def chart():
    with (ROOT / "results/history/gpu-history.csv").open() as f:
        phase6 = {r["variant"]: float(r["value"]) for r in csv.DictReader(f)
                  if r["source_id"] == "P6" and r["input"] == "computed"}
    last = json.loads((ROOT / "results/summary.json").read_text())["refresh"]
    data = [("Cheddar control", phase6["Cheddar GPU"]),
            ("Earlier GPU tuning", phase6["Phase 5"]),
            ("Fused transforms", phase6["Phase 6"]),
            ("Parallel branches", last["combo/computed_box"]["refresh_ms"]),
            ("Final schedule", last["combined/computed_box"]["refresh_ms"])]
    lines = ['<svg xmlns="http://www.w3.org/2000/svg" width="1080" height="478" viewBox="0 0 1080 478" role="img" aria-labelledby="name detail">',
             '<title id="name">Single B300 refresh latency by implementation</title>',
             '<desc id="detail">Two separate comparison runs on 32,768 computed complex values. Lower is better.</desc>',
             '<rect width="1080" height="478" fill="#0e2033" rx="16"/>',
             '<g font-family="Segoe UI,Arial,sans-serif" fill="#ecf6ff">']
    def label(x, y, label, size=21, color="#ecf6ff", weight=500):
        lines.append(f'<text x="{x}" y="{y}" font-size="{size}" fill="{color}" font-weight="{weight}">{label}</text>')
    label(34, 48, "One ciphertext on the B300", 30, weight=700)
    label(34, 81, "Median refresh time in milliseconds   /   32,768 complex slots   /   Lower is better", 20, "#b7cfdf")
    for i, (name, val) in enumerate(data):
        if i == 0:
            label(34,129,"RUN 1     ·     96 CALLS PER BUILD",16,"#9cbfed",700)
        if i == 3:
            lines.append('<path d="M34 295H1040" stroke="#36536c"/>')
            label(34,329,"RUN 2     ·     256 CALLS PER BUILD",16,"#71e3c4",700)
        y = 152 + i * 46 + (65 if i >= 3 else 0)
        label(34, y+18, name)
        color = ["#7291b7","#80abe5","#a4cbff","#51b8a7","#66e7c3"][i]
        lines.append(f'<rect x="267" y="{y}" width="{val*53:.2f}" height="22" rx="4" fill="{color}"/>')
        label(914, y+19, f"{val:.3f} ms", 22, color, 700)
    label(34, 455, "Separate host sessions. Compare bars within each run. Both runs use computed inputs.", 18, "#b7cfdf")
    return "\n".join([*lines, "</g></svg>", ""])


if __name__ == "__main__":
    (ROOT / "docs/refresh.svg").write_text(chart(), encoding="utf-8")
