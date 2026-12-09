"""Write raw benchmark rows for five runs of each generated workload."""

import csv
from pathlib import Path
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parents[1]
    subprocess.run(["make", "all", "build/churn.itch", "build/deep.itch"],
                   cwd=root, stdout=sys.stderr, check=True)
    writer = csv.writer(sys.stdout, lineterminator="\n")
    for workload in ("churn", "deep"):
        for run in range(1, 6):
            result = subprocess.check_output(
                ["build/itch-replay", "bench", f"build/{workload}.itch", "DEMO", "8192"],
                cwd=root, text=True)
            header, *rows = csv.reader(result.splitlines())
            if workload == "churn" and run == 1:
                writer.writerow(["workload", "run", *header])
            writer.writerows([workload, run, *row] for row in rows)


if __name__ == "__main__":
    main()
