"""Dataset format v1: the bytes uploaded to Flash sectors 6–7.

Layout (all little-endian, see the M2 design §6):
  header (32 B) | clip directory (16 B each) | alarm records (12 B each) | audio

build() packs clips and alarms and enforces the V1 limits; parse() applies
the same validation as the board (codec/dataset.c) and unpacks again.
"""
import dataclasses
import datetime
import json
import pathlib
import struct

from . import crc

MAGIC = b"VRDS"
FORMAT_VERSION = 1
HEADER_SIZE = 32
DIR_ENTRY_SIZE = 16
ALARM_SIZE = 12
MAX_SIZE = 262144
MAX_CLIPS = 6
MAX_ALARMS = 6
BLOCK_BYTES = 256
MAX_CLIP_BLOCKS = 126          # 126 × 505 samples = 7.95 s at 8 kHz; 127 blocks exceed 8 s
AUDIO_FORMAT_IMA_ADPCM = 1
SAMPLE_RATE = 8000

REPEATS = ("once", "daily", "weekdays", "days")
DAY_NAMES = ("mon", "tue", "wed", "thu", "fri", "sat", "sun")

_HEADER = struct.Struct("<4sHHIBBHI8x")      # everything before header_crc32 (28 B)
_DIR = struct.Struct("<BBHII4x")
_ALARM = struct.Struct("<BBBBHBBBBBx")


@dataclasses.dataclass(frozen=True)
class Alarm:
    """One alarm record. `days` is used only for repeat "days", `date` only for "once"."""
    hour: int
    minute: int
    repeat: str
    clip: int
    enabled: bool = True
    days: tuple = ()
    date: datetime.date | None = None


def _check_clip(i: int, data: bytes) -> None:
    if not data or len(data) % BLOCK_BYTES:
        raise ValueError(f"clip {i}: length {len(data)} is not a non-zero multiple of {BLOCK_BYTES}")
    if len(data) // BLOCK_BYTES > MAX_CLIP_BLOCKS:
        raise ValueError(f"clip {i}: longer than 8 s ({len(data) // BLOCK_BYTES} blocks, max {MAX_CLIP_BLOCKS})")


def _alarm_record(i: int, a: Alarm, clip_count: int) -> bytes:
    if a.repeat not in REPEATS:
        raise ValueError(f"alarm {i}: unknown repeat {a.repeat!r}")
    if not 0 <= a.hour <= 23:
        raise ValueError(f"alarm {i}: hour {a.hour} out of range 0..23")
    if not 0 <= a.minute <= 59:
        raise ValueError(f"alarm {i}: minute {a.minute} out of range 0..59")
    if not 0 <= a.clip < clip_count:
        raise ValueError(f"alarm {i}: clip {a.clip} does not exist")
    days = 0
    if a.repeat == "days":
        if not a.days:
            raise ValueError(f"alarm {i}: repeat 'days' needs at least one day")
        for name in a.days:
            if name not in DAY_NAMES:
                raise ValueError(f"alarm {i}: unknown day {name!r}")
            days |= 1 << DAY_NAMES.index(name)
    year = month = day = 0
    if a.repeat == "once":
        if a.date is None:
            raise ValueError(f"alarm {i}: repeat 'once' needs a date")
        year, month, day = a.date.year, a.date.month, a.date.day
    return _ALARM.pack(i, 1 if a.enabled else 0, REPEATS.index(a.repeat), days,
                       year, month, day, a.hour, a.minute, a.clip)


def build(clips: list, alarms: list) -> bytes:
    """Packs `clips` (raw ADPCM bytes) and `alarms` into one dataset; raises ValueError."""
    if len(clips) > MAX_CLIPS:
        raise ValueError(f"{len(clips)} clips, max {MAX_CLIPS}")
    if len(alarms) > MAX_ALARMS:
        raise ValueError(f"{len(alarms)} alarms, max {MAX_ALARMS}")
    for i, data in enumerate(clips):
        _check_clip(i, data)
    records = b"".join(_alarm_record(i, a, len(clips)) for i, a in enumerate(alarms))

    payload_start = HEADER_SIZE + DIR_ENTRY_SIZE * len(clips) + ALARM_SIZE * len(alarms)
    offset = (payload_start + 3) & ~3
    directory, audio = b"", bytearray(offset - payload_start)
    for i, data in enumerate(clips):
        directory += _DIR.pack(i, AUDIO_FORMAT_IMA_ADPCM, SAMPLE_RATE, offset, len(data))
        audio += data
        offset += len(data)
        pad = -offset % 4
        audio += bytes(pad)
        offset += pad
    body = directory + records + bytes(audio)
    total = HEADER_SIZE + len(body)
    if total > MAX_SIZE:
        raise ValueError(f"dataset is {total} bytes, max {MAX_SIZE}")
    head = _HEADER.pack(MAGIC, FORMAT_VERSION, HEADER_SIZE, total,
                        len(clips), len(alarms), 0, crc.crc32(body))
    return head + struct.pack("<I", crc.crc32(head)) + body


def header_crc_and_size(data: bytes) -> tuple:
    """(body_crc32, total_size) from a dataset's header, as START_UPLOAD sends them."""
    _, _, _, total, _, _, _, body_crc = _HEADER.unpack_from(data)
    return body_crc, total


def parse(data: bytes) -> tuple:
    """Validates like the board (M2 design §6.5) and returns (clips, alarms); raises ValueError."""
    if len(data) < HEADER_SIZE:
        raise ValueError("shorter than the header")
    magic, version, hsize, total, nclips, nalarms, _, body_crc = _HEADER.unpack_from(data)
    if magic != MAGIC or version != FORMAT_VERSION or hsize != HEADER_SIZE:
        raise ValueError("not a format v1 dataset")
    if struct.unpack_from("<I", data, 28)[0] != crc.crc32(data[:28]):
        raise ValueError("header CRC mismatch")
    if not HEADER_SIZE <= total <= MAX_SIZE or total > len(data):
        raise ValueError(f"total_size {total} invalid")
    if nclips > MAX_CLIPS or nalarms > MAX_ALARMS:
        raise ValueError("too many clips or alarms")
    payload_start = HEADER_SIZE + DIR_ENTRY_SIZE * nclips + ALARM_SIZE * nalarms
    if payload_start > total:
        raise ValueError("tables do not fit inside total_size")
    if crc.crc32(data[HEADER_SIZE:total]) != body_crc:
        raise ValueError("body CRC mismatch")

    clips, end = [], (payload_start + 3) & ~3
    for i in range(nclips):
        cid, fmt, rate, offset, length = _DIR.unpack_from(data, HEADER_SIZE + DIR_ENTRY_SIZE * i)
        if cid != i or fmt != AUDIO_FORMAT_IMA_ADPCM or rate != SAMPLE_RATE:
            raise ValueError(f"clip {i}: bad directory entry")
        if offset % 4 or not length or length % BLOCK_BYTES:
            raise ValueError(f"clip {i}: bad offset or length")
        if offset < end or offset + length > total:
            raise ValueError(f"clip {i}: outside the payload area or overlapping")
        clips.append(bytes(data[offset:offset + length]))
        end = offset + length

    alarms, base = [], HEADER_SIZE + DIR_ENTRY_SIZE * nclips
    for i in range(nalarms):
        (aid, flags, repeat, days, year, month, day,
         hour, minute, cid) = _ALARM.unpack_from(data, base + ALARM_SIZE * i)
        if aid != i or flags & ~1 or repeat >= len(REPEATS) or days > 0x7F:
            raise ValueError(f"alarm {i}: bad record")
        if hour > 23 or minute > 59 or cid >= nclips:
            raise ValueError(f"alarm {i}: field out of range")
        name = REPEATS[repeat]
        if name == "days" and not days:
            raise ValueError(f"alarm {i}: no days selected")
        date = None
        if name == "once":
            try:
                date = datetime.date(year, month, day)
            except ValueError as e:
                raise ValueError(f"alarm {i}: bad date") from e
        alarms.append(Alarm(hour, minute, name, cid, bool(flags & 1),
                            tuple(n for b, n in enumerate(DAY_NAMES) if days >> b & 1)
                            if name == "days" else (), date))
    return clips, alarms


def load_json(path: str) -> tuple:
    """Reads a dataset description (M2 design §9); clip paths are relative to the JSON file."""
    path = pathlib.Path(path)
    spec = json.loads(path.read_text())
    clips = [(path.parent / p).read_bytes() for p in spec.get("clips", [])]
    alarms = []
    for i, a in enumerate(spec.get("alarms", [])):
        try:
            hour, minute = (int(x) for x in a["time"].split(":"))
        except (KeyError, ValueError) as e:
            raise ValueError(f"alarm {i}: time must be 'HH:MM'") from e
        date = datetime.date.fromisoformat(a["date"]) if "date" in a else None
        alarms.append(Alarm(hour, minute, a.get("repeat", "daily"), a.get("clip", 0),
                            a.get("enabled", True), tuple(a.get("days", ())), date))
    return clips, alarms
