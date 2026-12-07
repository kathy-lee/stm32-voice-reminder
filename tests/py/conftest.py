"""Makes the PC tool package (tools/vrclock) importable from the tests."""
import pathlib
import sys

REPO = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO / "tools"))
