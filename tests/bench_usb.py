"""Bench only. Disconnect both AIOC jacks from the radio before starting."""
from pathlib import Path
import sys
sys.path.insert(0,str(Path(__file__).resolve().parents[1]))
from configure import connect, run_bench

if sys.argv[1:]!=["--both-jacks-disconnected"]:
    raise SystemExit("Unplug both AIOC jacks from the radio. Confirm with --both-jacks-disconnected.")
with connect() as s:
    run_bench(s)
