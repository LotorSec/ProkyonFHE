"""Run from the repository root with python3 -m examples.activations."""
from prokyonfhe import evaluate

rows = [[-1, 0, 0, 1], [1, 1, -1, -1]]
result = evaluate(rows)
for row, scores, normalized in zip(rows, result["softmax"], result["layernorm"]):
    print(row)
    print("  Softmax  ", [round(x, 6) for x in scores])
    print("  LayerNorm", [round(x, 6) for x in normalized])
print("Largest absolute error", result["max_abs_error"])
