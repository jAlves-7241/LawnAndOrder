#!/usr/bin/env python3
"""Aggregate gcov line, branch, and function coverage across PlatformIO native unit tests.

Usage:
    # Linux / macOS:
    rm -rf .pio/build/native
    PLATFORMIO_BUILD_FLAGS="--coverage -O0 -lgcov" pio test -e native
    python3 test/coverage.py --min-line-pct 85 --allow-uncompiled src/main.cpp

    # Windows PowerShell:
    Remove-Item -Recurse -Force .pio\\build\\native -ErrorAction SilentlyContinue
    $env:PLATFORMIO_BUILD_FLAGS="--coverage -O0 -lgcov"; pio test -e native
    python test/coverage.py --min-line-pct 85 --allow-uncompiled src/main.cpp
"""
import argparse
import glob
import json
import os
import subprocess
import sys
from collections import defaultdict


def main() -> int:
    parser = argparse.ArgumentParser(description="Aggregate gcov coverage across native unit tests.")
    parser.add_argument(
        "--min-line-pct",
        type=float,
        default=None,
        help="Fail with exit code 2 if compiled src/ line coverage falls below this percentage.",
    )
    parser.add_argument(
        "--min-branch-pct",
        type=float,
        default=None,
        help="Fail with exit code 2 if compiled src/ branch coverage falls below this percentage.",
    )
    parser.add_argument(
        "--allow-uncompiled",
        nargs="*",
        default=["src/main.cpp"],
        help="Relative paths permitted to have 0 compiled lines (default: src/main.cpp).",
    )
    args = parser.parse_args()
    allowed_uncompiled = {p.replace("\\", "/") for p in (args.allow_uncompiled or [])}

    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    prod_cpp = sorted(
        os.path.relpath(p, repo_root).replace("\\", "/")
        for p in (
            glob.glob(os.path.join(repo_root, "src", "**", "*.cpp"), recursive=True)
            + glob.glob(os.path.join(repo_root, "lib", "**", "*.cpp"), recursive=True)
        )
    )

    gcda_files = sorted(
        glob.glob(
            os.path.join(repo_root, ".pio", "build", "native", "test", "**", "*.gcda"),
            recursive=True,
        )
    )
    if not gcda_files:
        sys.stderr.write(
            "No .gcda files found under .pio/build/native/test/.\n"
            "Run: rm -rf .pio/build/native && PLATFORMIO_BUILD_FLAGS=\"--coverage -O0 -lgcov\" pio test -e native\n"
        )
        return 1

    line_counts = defaultdict(dict)
    branch_counts = defaultdict(dict)
    fn_counts = defaultdict(dict)

    for gcda in gcda_files:
        try:
            out = subprocess.check_output(
                ["gcov", "-b", "--json-format", "--stdout", gcda],
                cwd=repo_root,
                text=True,
            )
            data = json.loads(out)
        except (FileNotFoundError, subprocess.CalledProcessError, json.JSONDecodeError) as exc:
            sys.stderr.write(f"Failed to run gcov on {gcda}: {exc}\n")
            return 1
        for fobj in data.get("files", []):
            norm = os.path.normpath(os.path.join(repo_root, fobj["file"]))
            try:
                rel = os.path.relpath(norm, repo_root).replace("\\", "/")
            except ValueError:
                continue
            if not (rel.endswith(".cpp") or rel.endswith(".h")):
                continue
            if not (rel.startswith("src/") or rel.startswith("lib/")):
                continue
            for ln in fobj.get("lines", []):
                num = ln["line_number"]
                line_counts[rel][num] = max(line_counts[rel].get(num, 0), ln["count"])
                br_idx = 0
                for br in ln.get("branches", []):
                    if br.get("throw", False):
                        continue
                    key = (num, br_idx)
                    branch_counts[rel][key] = max(
                        branch_counts[rel].get(key, 0), br.get("count", 0)
                    )
                    br_idx += 1
            for fn in fobj.get("functions", []):
                name = fn["demangled_name"]
                fn_counts[rel][name] = max(
                    fn_counts[rel].get(name, 0), fn["execution_count"]
                )

    compiled_headers = sorted(
        rel for rel, lmap in line_counts.items()
        if rel.endswith(".h") and len(lmap) > 0
    )
    prod_files = sorted(set(prod_cpp) | set(compiled_headers))

    print(f"Aggregated {len(gcda_files)} native test suites\n")
    print("| File | Lines | Line % | Branches | Branch % | Functions | Func % |")
    print("|---|---:|---:|---:|---:|---:|---:|")

    tot_exec = tot_lines = tot_br_exec = tot_brs = tot_fn_exec = tot_fns = 0
    src_exec = src_lines = src_br_exec = src_brs = src_fn_exec = src_fns = 0
    unexpected_uncompiled = []

    for rel in prod_files:
        lmap = line_counts.get(rel, {})
        bmap = branch_counts.get(rel, {})
        fmap = fn_counts.get(rel, {})
        n_lines = len(lmap)
        n_exec = sum(1 for c in lmap.values() if c > 0)
        n_brs = len(bmap)
        n_br_exec = sum(1 for c in bmap.values() if c > 0)
        n_fns = len(fmap)
        n_fn_exec = sum(1 for c in fmap.values() if c > 0)

        tot_exec += n_exec
        tot_lines += n_lines
        tot_br_exec += n_br_exec
        tot_brs += n_brs
        tot_fn_exec += n_fn_exec
        tot_fns += n_fns
        if rel.startswith("src/"):
            src_exec += n_exec
            src_lines += n_lines
            src_br_exec += n_br_exec
            src_brs += n_brs
            src_fn_exec += n_fn_exec
            src_fns += n_fns

        if n_lines == 0:
            if rel not in allowed_uncompiled:
                unexpected_uncompiled.append(rel)
            print(f"| `{rel}` | 0 / 0 | 0.0% (not compiled) | 0 / 0 | 0.0% | 0 / 0 | 0.0% |")
        else:
            lpct = 100.0 * n_exec / n_lines
            bpct = (100.0 * n_br_exec / n_brs) if n_brs else 100.0
            fpct = (100.0 * n_fn_exec / n_fns) if n_fns else 100.0
            print(
                f"| `{rel}` | {n_exec} / {n_lines} | {lpct:.1f}% | "
                f"{n_br_exec} / {n_brs} | {bpct:.1f}% | "
                f"{n_fn_exec} / {n_fns} | {fpct:.1f}% |"
            )

    src_lpct = (100.0 * src_exec / src_lines) if src_lines else 0.0
    src_bpct = (100.0 * src_br_exec / src_brs) if src_brs else 100.0
    if src_lines:
        src_fpct = (100.0 * src_fn_exec / src_fns) if src_fns else 100.0
        print(
            f"| **Total `src/` (compiled)** | **{src_exec} / {src_lines}** | "
            f"**{src_lpct:.1f}%** | "
            f"**{src_br_exec} / {src_brs}** | **{src_bpct:.1f}%** | "
            f"**{src_fn_exec} / {src_fns}** | **{src_fpct:.1f}%** |"
        )
    if tot_lines:
        tot_bpct = (100.0 * tot_br_exec / tot_brs) if tot_brs else 100.0
        tot_fpct = (100.0 * tot_fn_exec / tot_fns) if tot_fns else 100.0
        print(
            f"| **Total `src/` + `lib/` (compiled)** | **{tot_exec} / {tot_lines}** | "
            f"**{100.0 * tot_exec / tot_lines:.1f}%** | "
            f"**{tot_br_exec} / {tot_brs}** | **{tot_bpct:.1f}%** | "
            f"**{tot_fn_exec} / {tot_fns}** | **{tot_fpct:.1f}%** |"
        )
    if unexpected_uncompiled:
        sys.stderr.write(
            "ERROR: unexpected uncompiled production source files (0 lines): "
            + ", ".join(unexpected_uncompiled)
            + "\n"
        )
        return 3
    if args.min_line_pct is not None and src_lpct < args.min_line_pct:
        sys.stderr.write(
            f"ERROR: compiled src/ line coverage {src_lpct:.1f}% is below threshold {args.min_line_pct:.1f}%\n"
        )
        return 2
    if args.min_branch_pct is not None and src_bpct < args.min_branch_pct:
        sys.stderr.write(
            f"ERROR: compiled src/ branch coverage {src_bpct:.1f}% is below threshold {args.min_branch_pct:.1f}%\n"
        )
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
