"""ProkyonFHE. Checked local computation with BGV and CKKS."""
__version__ = "0.1.0a0"
__all__ = ["evaluate", "select_rows"]


def evaluate(rows):
    """Run encrypted Softmax and LayerNorm on one to 32,768 four-value rows."""
    from .nonlinear import evaluate as run
    return run(rows)


def select_rows(rows, *, build):
    """Select left for a flag of 1 and right for 0 using the local BGV build."""
    from .selector.selector import select_rows as run
    return run(rows, build=build)
