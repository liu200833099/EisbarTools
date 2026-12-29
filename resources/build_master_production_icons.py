"""Compatibility entry for the Windows build and existing developer commands."""
from pathlib import Path
import subprocess
import sys

if __name__ == "__main__":
    root = Path(__file__).resolve().parents[1]
    options = ["--check"] if "--check" in sys.argv else []
    subprocess.run(["node", "ui/scripts/export-brand.mjs", *options], cwd=root, check=True)
