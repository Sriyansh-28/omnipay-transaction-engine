"""Runs the benchmark program and puts the results into README.md.

  run_benchmarks.py REPORT --measure PROGRAM  run the benchmark, write REPORT and print its table
  run_benchmarks.py REPORT                    check REPORT and print its table
  run_benchmarks.py REPORT --publish          copy REPORT to benchmark_reports/ and update README.md
  run_benchmarks.py --check-readme            fail if README.md does not match benchmark_reports/

"cmake --build build --config Release --target benchmark" does the first one for you.
"""

import argparse
import csv
import shutil
import subprocess
import sys
import time
from pathlib import Path
from statistics import median

ROOT = Path(__file__).resolve().parent.parent
START = "<!-- benchmark:start (written by scripts/run_benchmarks.py, do not edit by hand) -->"
END = "<!-- benchmark:end -->"

# The names the benchmark program prints
MACHINE_FIELDS = ("CPU", "Logical cores", "RAM (GB)", "System", "Compiler", "Build", "Payments per batch")
RUN_FIELDS = (
    "Workers", "Run", "Payments", "Approved", "Seconds", "Payments per second",
    "p50 (us)", "p95 (us)", "p99 (us)", "Slowest (us)", "Peak memory (MB)",
)  # fmt: skip

WORKER_COUNTS = (1, 2, 4, 8, 16)
MIN_RUNS = 5
MIN_SECONDS_TO_PUBLISH = 1.0


class ReportError(Exception):
    """The report is missing something, or must not be published."""


def measure(program, report, runs, seconds, batch):
    """Run the benchmark program many times and write every result to the report."""
    rows = []
    for run in range(1, runs + 1):
        # One run of every worker count, then the next round. If the machine slows down for a
        # while, that affects every row of the table and not just the last one.
        for workers in WORKER_COUNTS:
            command = [str(program), "--workers", str(workers), "--seconds", str(seconds), "--batch", str(batch)]
            try:
                output = subprocess.run(command, check=True, stdout=subprocess.PIPE, text=True).stdout
            except (OSError, subprocess.CalledProcessError) as error:
                raise ReportError(f"the benchmark program failed: {error}") from error
            row = {"Run": run, **dict(csv.reader(output.splitlines()))}
            rows.append(row)
            print(f"Run {run} of {runs}, workers {workers}: {row['Payments per second']} per second", flush=True)

    with open(report, "w", newline="", encoding="utf-8") as file:
        writer = csv.writer(file, lineterminator="\n")
        writer.writerow(["OmniPay benchmark report"])
        writer.writerow(["Generated (UTC)", time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())])
        writer.writerows([field, rows[0][field]] for field in MACHINE_FIELDS)
        writer.writerow([])
        writer.writerow(RUN_FIELDS)
        writer.writerows([row[field] for field in RUN_FIELDS] for row in rows)
    print()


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
    missing = [field for field in ("Generated (UTC)", *MACHINE_FIELDS) if not machine.get(field)]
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


def make_table(machine, rows):
    """Check a report and return it as Markdown: one line about the machine, then the results."""
    groups = group_by_workers(machine, rows)

    def column(runs, name):
        return [float(row[name]) for row in runs]

    def speed(value):
        # The runs differ by far more than 100, so more digits would only look precise.
        return f"{round(value, -2):,.0f}"

    payments = sum(int(row["Payments"]) for row in rows)
    declined = payments - sum(int(row["Approved"]) for row in rows)
    caption = (
        f"**{machine['System']}:** {machine['CPU']}, {machine['Logical cores']} logical cores, "
        f"{machine['RAM (GB)']} GB RAM, {machine['Compiler']}, {machine['Build']} build, "
        f"{machine['Generated (UTC)'][:10]}. Each row is {min(len(runs) for runs in groups.values())} runs of at least "
        f"{min(float(row['Seconds']) for row in rows):.1f} seconds. "
        f"The risk rules declined {declined:,} of {payments:,} payments."
    )
    lines = [
        caption,
        "",
        "| Workers | Payments per second (median) | Slowest to fastest run | p50 | p95 | p99 | p99, all runs | Peak memory |",
        "| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for workers, runs in groups.items():
        speeds = column(runs, "Payments per second")
        p99 = column(runs, "p99 (us)")
        measured = all(row["Peak memory (MB)"] for row in runs)
        memory = f"{median(column(runs, 'Peak memory (MB)')):.0f} MB" if measured else "not measured"
        lines.append(
            f"| {workers} | **{speed(median(speeds))}** | {speed(min(speeds))} to {speed(max(speeds))} "
            f"| {median(column(runs, 'p50 (us)')):g} µs | {median(column(runs, 'p95 (us)')):g} µs "
            f"| {median(p99):g} µs | {min(p99):g} to {max(p99):g} µs | {memory} |"
        )

    return "\n".join(lines)


def check_publishable(machine, rows):
    """Quick test runs and debug builds are fine to look at, but not to quote."""
    if machine["Build"] != "Release":
        raise ReportError(f"this is a {machine['Build']} build, only a Release build may go into the README")
    shortest = min(float(row["Seconds"]) for row in rows)
    if shortest < MIN_SECONDS_TO_PUBLISH:
        raise ReportError(f"a run lasted {shortest:.2f} seconds, the README needs at least {MIN_SECONDS_TO_PUBLISH}")


def published_tables(folder):
    """Return the tables for every report in the folder, as they should appear in the README."""
    tables = []
    for path in sorted(folder.glob("*.csv")):
        machine, rows = load(path)
        tables.append(make_table(machine, rows))
        check_publishable(machine, rows)
    if not tables:
        raise ReportError(f"there are no reports in {folder}")
    return "\n\n".join(tables)


def split_readme(readme):
    """Return the README as (before, results, after)."""
    text = readme.read_text(encoding="utf-8")
    if text.count(START) != 1 or text.count(END) != 1:
        raise ReportError("README.md must contain the two benchmark markers exactly once")
    before, rest = text.split(START)
    results, after = rest.split(END)
    return before, results.strip(), after


def publish(report, root):
    """Copy the report into the repository, replacing the one for the same system, and update the README."""
    machine, rows = load(report)
    check_publishable(machine, rows)
    folder = root / "benchmark_reports"
    folder.mkdir(exist_ok=True)
    shutil.copyfile(report, folder / (machine["System"].lower().replace(" ", "-") + ".csv"))

    readme = root / "README.md"
    before, _, after = split_readme(readme)
    readme.write_text(f"{before}{START}\n{published_tables(folder)}\n{END}{after}", encoding="utf-8")


def check_readme(root):
    if split_readme(root / "README.md")[1] != published_tables(root / "benchmark_reports"):
        raise ReportError("the results in README.md do not match the reports in benchmark_reports/")


def main(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("report", nargs="?", type=Path)
    parser.add_argument("--root", type=Path, default=ROOT, help=argparse.SUPPRESS)
    parser.add_argument("--runs", type=int, default=MIN_RUNS, help="with --measure: runs for each number of workers")
    parser.add_argument("--seconds", type=float, default=2.0, help="with --measure: least time for one run")
    parser.add_argument("--batch", type=int, default=10000, help="with --measure: payments handed over at a time")
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--measure", type=Path, metavar="PROGRAM")
    action.add_argument("--publish", action="store_true")
    action.add_argument("--check-readme", action="store_true")
    options = parser.parse_args(arguments)
    if not options.report and not options.check_readme:
        parser.error("REPORT is missing")

    try:
        if options.check_readme:
            check_readme(options.root)
            print("README.md matches the reports.")
            return 0
        if options.measure:
            measure(options.measure, options.report, options.runs, options.seconds, options.batch)
        print(make_table(*load(options.report)))
        if options.publish:
            publish(options.report, options.root)
    except ReportError as error:
        print(f"[FAIL] {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(main())
