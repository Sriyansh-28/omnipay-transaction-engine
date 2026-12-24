#!/usr/bin/env python3
"""Checks a benchmark report and turns it into the results table in README.md.

First run the benchmark program, which writes benchmark_report.csv. Then:

  python scripts/run_benchmarks.py                  check the report and print the table
  python scripts/run_benchmarks.py --update-readme  also put the table into README.md
  python scripts/run_benchmarks.py --check-readme   fail if README.md and the report differ
"""

import argparse
import csv
import sys
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parent.parent
START = "<!-- benchmark:start (written by scripts/run_benchmarks.py, do not edit by hand) -->"
END = "<!-- benchmark:end -->"

MACHINE_FIELDS = ("Generated (UTC)", "CPU", "Logical cores", "RAM (GB)", "System", "Compiler", "Build")
MIN_RUNS = 5
MIN_SECONDS_TO_PUBLISH = 1.0


class ReportError(Exception):
    """The report is missing something, or must not be published."""


def load(path):
    """Return (machine, rows): the lines at the top as a dict, and one dict per run."""
    try:
        with open(path, newline="", encoding="utf-8") as file:
            lines = list(csv.reader(file))
    except OSError as error:
        raise ReportError(f"cannot read {path}: {error}") from error

    if [] not in lines:
        raise ReportError("there is no blank line between the machine details and the results")
    blank = lines.index([])
    machine = {line[0]: line[1].strip() for line in lines[:blank] if len(line) == 2}
    rows = [dict(zip(lines[blank + 1], line)) for line in lines[blank + 2 :]]
    return machine, rows


def group_by_workers(machine, rows):
    """Check the report and return {workers: [row, ...]} in the order of the file."""
    missing = [field for field in MACHINE_FIELDS if not machine.get(field)]
    if missing:
        raise ReportError("missing machine details: " + ", ".join(missing))
    if not rows:
        raise ReportError("there are no results")

    groups = {}
    for row in rows:
        groups.setdefault(int(row["Workers"]), []).append(row)
    for workers, runs in groups.items():
        if len(runs) < MIN_RUNS:
            raise ReportError(f"{workers} workers: {len(runs)} runs, but at least {MIN_RUNS} are needed")
        for row in runs:
            if not 0 <= int(row["Approved"]) <= int(row["Payments"]) or float(row["Payments per second"]) <= 0:
                raise ReportError(f"{workers} workers, run {row['Run']}: the counts do not make sense")
    return groups


def make_table(machine, groups):
    """Return the results as Markdown."""

    def column(runs, name):
        return [float(row[name]) for row in runs]

    def speed(value):
        # The runs differ by far more than 100, so more digits would only look precise.
        return f"{round(value, -2):,.0f}"

    lines = [
        "| Workers | Payments per second (median) | Slowest to fastest run | p50 | p95 | p99 | p99, best to worst run | Memory |",
        "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for workers, runs in groups.items():
        speeds = column(runs, "Payments per second")
        p99 = column(runs, "p99 (us)")
        measured = all(row["Memory (MB)"] for row in runs)
        memory = f"{median(column(runs, 'Memory (MB)')):.0f} MB" if measured else "not measured"
        lines.append(
            f"| {workers} | **{speed(median(speeds))}** | {speed(min(speeds))} to {speed(max(speeds))} "
            f"| {median(column(runs, 'p50 (us)')):g} µs | {median(column(runs, 'p95 (us)')):g} µs "
            f"| {median(p99):g} µs | {min(p99):g} to {max(p99):g} µs | {memory} |"
        )

    all_runs = [row for runs in groups.values() for row in runs]
    approved = sum(int(row["Approved"]) for row in all_runs) / sum(int(row["Payments"]) for row in all_runs)
    summary = (
        f"Measured on {machine['Generated (UTC)'][:10]}: {machine['CPU']}, {machine['Logical cores']} logical cores, "
        f"{machine['RAM (GB)']} GB RAM, {machine['System']}, {machine['Compiler']}, {machine['Build']} build. "
        f"Each row is {min(len(runs) for runs in groups.values())} runs of at least "
        f"{min(float(row['Seconds']) for row in all_runs):.1f} seconds. "
        f"{approved:.2%} of the payments were approved."
    )
    return "\n".join([*lines, "", summary])


def check_publishable(machine, rows):
    """Quick test runs and debug builds are fine to look at, but not to quote."""
    if machine["Build"] != "Release":
        raise ReportError(f"this is a {machine['Build']} build, only a Release build may go into the README")
    shortest = min(float(row["Seconds"]) for row in rows)
    if shortest < MIN_SECONDS_TO_PUBLISH:
        raise ReportError(f"a run lasted {shortest:.2f} seconds, the README needs at least {MIN_SECONDS_TO_PUBLISH}")


def split_readme(text):
    """Return the README as (before, results, after)."""
    if text.count(START) != 1 or text.count(END) != 1:
        raise ReportError("README.md must contain the two benchmark markers exactly once")
    before, rest = text.split(START)
    results, after = rest.split(END)
    return before, results.strip(), after


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("report", nargs="?", type=Path, default=ROOT / "benchmark_report.csv")
    parser.add_argument("--readme", type=Path, default=ROOT / "README.md", help=argparse.SUPPRESS)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--update-readme", action="store_true")
    action.add_argument("--check-readme", action="store_true")
    options = parser.parse_args(arguments)

    try:
        machine, rows = load(options.report)
        table = make_table(machine, group_by_workers(machine, rows))

        if options.update_readme or options.check_readme:
            check_publishable(machine, rows)
            before, published, after = split_readme(options.readme.read_text(encoding="utf-8"))
            if options.update_readme:
                options.readme.write_text(f"{before}{START}\n{table}\n{END}{after}", encoding="utf-8")
            elif published != table:
                raise ReportError(
                    "the results in README.md do not match the report. Run: python scripts/run_benchmarks.py --update-readme"
                )
    except ReportError as error:
        print(f"[FAIL] {error}", file=sys.stderr)
        return 1

    print(table)
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
