"""Dataset format v1 (spec §6): building, parsing and limits."""
import datetime
import struct

import pytest

from vrclock import crc, dataset
from vrclock.dataset import Alarm


def clip(blocks, seed):
    """A fake ADPCM clip: `blocks` × 256 bytes of a recognisable pattern."""
    return bytes((seed + i) & 0xFF for i in range(blocks * 256))


def test_crc_known_answers():
    assert crc.crc32(b"123456789") == 0xCBF43926
    assert crc.crc16_ccitt(b"123456789") == 0x29B1


def test_build_empty():
    d = dataset.build([], [])
    assert len(d) == 32
    assert d[:4] == b"VRDS"
    assert dataset.parse(d) == ([], [])


def test_round_trip():
    clips = [clip(1, 1), clip(2, 7)]
    alarms = [
        Alarm(8, 0, "weekdays", 0),
        Alarm(20, 30, "days", 1, days=("sat", "sun")),
        Alarm(18, 0, "once", 1, enabled=False, date=datetime.date(2026, 12, 24)),
    ]
    assert dataset.parse(dataset.build(clips, alarms)) == (clips, alarms)


def test_layout():
    d = dataset.build([clip(1, 3)], [Alarm(7, 15, "daily", 0)])
    total_size = struct.unpack_from("<I", d, 8)[0]
    offset, length = struct.unpack_from("<II", d, 32 + 4)
    assert (offset, length) == (32 + 16 + 12, 256)
    assert total_size == len(d) == 60 + 256
    # alarm record directly after the directory: id 0, enabled, daily, hour 7, minute 15, clip 0
    rec = d[48:60]
    assert (rec[0], rec[1], rec[2], rec[8], rec[9], rec[10]) == (0, 1, 1, 7, 15, 0)


def test_header_crcs():
    d = dataset.build([clip(1, 5)], [Alarm(6, 45, "daily", 0)])
    body_crc, header_crc = struct.unpack_from("<I", d, 16)[0], struct.unpack_from("<I", d, 28)[0]
    assert header_crc == crc.crc32(d[:28])
    assert body_crc == crc.crc32(d[32:])
    assert dataset.header_crc_and_size(d) == (body_crc, len(d))


def test_weekday_bits_start_at_monday():
    d = dataset.build([clip(1, 0)], [Alarm(9, 0, "days", 0, days=("mon", "sun"))])
    assert d[48 + 3] == 0b1000001


@pytest.mark.parametrize("clips, alarms", [
    ([clip(1, i) for i in range(7)], []),                        # 7 clips
    ([clip(1, 0)], [Alarm(8, 0, "daily", 0)] * 7),               # 7 alarms
    ([clip(127, 0)], []),                                        # clip longer than 8 s
    ([b"\x00" * 300], []),                                       # not a whole number of blocks
    ([b""], []),                                                 # empty clip
    ([clip(1, 0)], [Alarm(8, 0, "daily", 1)]),                   # alarm refers to a missing clip
    ([clip(1, 0)], [Alarm(24, 0, "daily", 0)]),                  # hour out of range
    ([clip(1, 0)], [Alarm(8, 60, "daily", 0)]),                  # minute out of range
    ([clip(1, 0)], [Alarm(8, 0, "once", 0)]),                    # once without a date
    ([clip(1, 0)], [Alarm(8, 0, "days", 0)]),                    # selected days but none given
    ([clip(1, 0)], [Alarm(8, 0, "days", 0, days=("xyz",))]),     # unknown day name
    ([clip(1, 0)], [Alarm(8, 0, "hourly", 0)]),                  # unknown repeat rule
])
def test_rejects_limits(clips, alarms):
    # The 256 KiB total cannot be exceeded within these limits (6 × 126 blocks
    # is 193 536 bytes); the board-side check is tested in C (Task 3).
    with pytest.raises(ValueError):
        dataset.build(clips, alarms)


def test_parse_rejects_corruption():
    d = bytearray(dataset.build([clip(1, 9)], [Alarm(8, 0, "daily", 0)]))
    body = bytearray(d)
    body[100] ^= 0x01
    with pytest.raises(ValueError):
        dataset.parse(bytes(body))
    head = bytearray(d)
    head[12] ^= 0x01
    with pytest.raises(ValueError):
        dataset.parse(bytes(head))
