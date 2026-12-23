"""Merge the benchmark TSVs (7 rounds per variant, median time kept) and print the comparison.

Columns: ns/op for the original SapiDroid kernels at the flags it shipped with (-O2) and at this
repository's flags (-O3 -fno-math-errno), then this repository, the speed-up against each, and
whether all three produced identical output (bit-exact).

Each figure is the median of the runs. The median, not the best: the machine's clock moves between
two states about 10% apart, so a best-of-N picks whichever build happened to catch the fast state,
which is noise rather than code. Every run of every variant must produce the same digest for a
kernel; a mismatch is an error, not a number to print.
"""
import sys


def load(path):
    samples = {}
    with open(path, encoding="utf-8") as f:
        for lineno, line in enumerate(f, 1):
            line = line.strip()
            if not line:
                continue
            parts = line.split()
            if len(parts) != 4:
                raise ValueError(f"{path}:{lineno}: expected 4 columns, got {len(parts)}")
            name, secs, ops, dig = parts
            try:
                secs_f = float(secs)
                ops_f = float(ops)
                dig_i = int(dig, 16)
            except ValueError as exc:
                raise ValueError(f"{path}:{lineno}: bad number: {exc}") from exc
            if ops_f <= 0 or secs_f < 0:
                raise ValueError(f"{path}:{lineno}: invalid timing for {name}")
            samples.setdefault(name, []).append((secs_f / ops_f * 1e9, dig_i))
    out = {}
    for name, runs in samples.items():
        digests = {dig for _, dig in runs}
        if len(digests) != 1:
            raise ValueError(f"{path}: kernel {name} produced different digests across runs: "
                             + ", ".join(f"{d:016x}" for d in sorted(digests)))
        runs.sort()
        out[name] = (runs[len(runs) // 2][0], runs[0][1])
    return out


def main():
    if len(sys.argv) != 4:
        print(f"usage: {sys.argv[0]} OURS_TSV SAME_FLAGS_TSV SHIPPED_TSV", file=sys.stderr)
        return 2
    try:
        ours, same_flags, shipped = (load(p) for p in sys.argv[1:4])
    except (OSError, ValueError) as exc:
        print(f"report: {exc}", file=sys.stderr)
        return 1
    if not ours:
        print("report: no benchmark kernels found", file=sys.stderr)
        return 1
    names = set(ours)
    for label, table in (("orig -O3", same_flags), ("orig -O2", shipped)):
        if set(table) != names:
            missing = sorted(names - set(table))
            extra = sorted(set(table) - names)
            print(f"report: kernel set differs for {label}; missing={missing} extra={extra}", file=sys.stderr)
            return 1
    print(f"{'kernel':<28}{'orig -O2':>11}{'orig -O3':>11}{'ours':>10}"
          f"{'vs -O2':>9}{'vs -O3':>9}{'bit-exact':>11}")
    ok = True
    for name in ours:
        so, do = ours[name]
        sk, dk = same_flags[name]
        sp, dp = shipped[name]
        same = do == dk == dp
        ok = ok and same
        print(f"{name:<28}{sp:>10.2f}{sk:>11.2f}{so:>10.2f}{sp / so:>8.2f}x{sk / so:>8.2f}x"
              f"{'yes' if same else 'NO':>11}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
