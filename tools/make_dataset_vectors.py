"""Writes tests/vectors/dataset_basic.bin, the dataset the C tests validate.

Built by the Python tool, checked by codec/dataset.c: if both sides agree on
this file, they agree on format v1. The committed file is the source of
truth; rerun only on purpose.

Usage: python3 tools/make_dataset_vectors.py
"""
import datetime
import pathlib
import sys

REPO = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))

from vrclock import dataset  # noqa: E402
from vrclock.dataset import Alarm  # noqa: E402

chirp = (REPO / "tests/vectors/chirp.adpcm").read_bytes()
clips = [chirp[:512], chirp[:256]]
alarms = [
    Alarm(8, 0, "weekdays", 0),
    Alarm(20, 30, "days", 1, days=("sat", "sun")),
    Alarm(18, 0, "once", 1, enabled=False, date=datetime.date(2026, 12, 24)),
]
data = dataset.build(clips, alarms)
out = REPO / "tests/vectors/dataset_basic.bin"
out.write_bytes(data)
body_crc, total = dataset.header_crc_and_size(data)
print(f"{out.relative_to(REPO)}: total_size {total} body_crc32 0x{body_crc:08X}")
