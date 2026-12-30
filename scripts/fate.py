"""Compare the build's selected targets to the reports, including hardware."""
from pathlib import Path
import json
import re
import os

root = Path(__file__).resolve().parents[1]
src = root / ".local/ffmpeg"
targets = set(re.findall(r"^fate-(\S+)$", (root / ".local/fate-list.txt").read_text(), re.M))
inventory = {n[5:] for n in (root / ".local/all-fate.txt").read_text().split() if n.startswith("fate-")}
if not targets <= inventory:
    raise SystemExit("inconsistent upstream target inventory")
reports = {}
for p in (src / "tests/data/fate").glob("*.rep"):
    name, code, *_ = p.read_text().split(":")
    reports[name] = int(code)
missing = sorted(targets - reports.keys())
failed = sorted(name for name in targets if reports.get(name, 0))
result = dict(commit="74e4393595cf2b5857f0da925c4e0dd74ea306e5",
              config=(src / "ffbuild/config.fate").read_text().strip(),
              sample_corpus=bool(os.environ.get("SAMPLES")), inventory=len(inventory),
              excluded=len(inventory - targets), enabled=len(targets), missing=missing, failed=failed,
              passed=sum(reports.get(n) == 0 for n in targets))
(root / "results/fate.json").write_text(json.dumps(result, indent=2) + "\n")
(root / "results/fate.tsv").write_text("target\tstatus\n" + "".join(
    f"fate-{n}\t{reports.get(n, 'missing') if n in targets else 'excluded'}\n" for n in sorted(inventory)))
print(result)
if not targets or missing or failed:
    raise SystemExit(1)
