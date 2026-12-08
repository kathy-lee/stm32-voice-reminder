"""Command line for the voice reminder board.

  PYTHONPATH=tools python3 -m vrclock build alarms.json -o dataset.bin
  PYTHONPATH=tools python3 -m vrclock ping|status [--port P] [--baud B]
  PYTHONPATH=tools python3 -m vrclock upload alarms.json|dataset.bin [--port P] [--baud B]

Exit codes: 0 ok, 1 board or protocol failure, 2 bad input, file or port.
"""
import argparse
import sys
import time

from . import dataset, protocol

DEFAULT_PORT = "/dev/ttyACM0"
DEFAULT_BAUD = 921600   # USART2 baud rate set in CubeMX


class UsageError(Exception):
    """Bad input file or unusable port: exit code 2."""


def _load(path: str) -> bytes:
    """A built dataset from a JSON description or an existing .bin file."""
    try:
        if path.endswith(".json"):
            return dataset.build(*dataset.load_json(path))
        data = open(path, "rb").read()
        dataset.parse(data)
        return data
    except (OSError, ValueError, KeyError) as e:
        raise UsageError(f"{path}: {e}") from e


def _link(args) -> protocol.Link:
    try:
        return protocol.Link(protocol.open_serial(args.port, args.baud))
    except ImportError as e:
        raise UsageError("pyserial is missing: sudo apt install python3-serial") from e
    except OSError as e:
        raise UsageError(f"cannot open {args.port}: {e} "
                         "(is another program, e.g. the serial monitor, using it?)") from e


def _summary(data: bytes) -> str:
    clips, alarms = dataset.parse(data)
    body_crc, total = dataset.header_crc_and_size(data)
    return (f"{len(clips)} clip(s), {len(alarms)} alarm(s), "
            f"{total} bytes, body_crc32 0x{body_crc:08X}")


def cmd_build(args) -> int:
    data = _load(args.spec)
    try:
        with open(args.output, "wb") as f:
            f.write(data)
    except OSError as e:
        raise UsageError(f"{args.output}: {e}") from e
    print(f"{args.output}: {_summary(data)}")
    return 0


def cmd_ping(args) -> int:
    version, firmware = protocol.ping(_link(args))
    print(f"protocol {version}, {firmware}")
    return 0


def cmd_status(args) -> int:
    s = protocol.status(_link(args))
    line = f"state {s['state']}, dataset {s['dataset']}"
    if s["dataset"] == "VALID":
        line += f", body_crc32 0x{s['body_crc32']:08X}, {s['total_size']} bytes"
    print(line)
    return 0


def cmd_upload(args) -> int:
    data = _load(args.file)
    link = _link(args)
    print(f"uploading {_summary(data)}")
    shown = [-1]

    def progress(done, total):
        tenth = done * 10 // total
        if tenth != shown[0]:
            shown[0] = tenth
            print(f"  {done * 100 // total:3d} %  {done}/{total} bytes", flush=True)

    t0 = time.monotonic()
    protocol.upload(link, data, progress)
    body_crc, total = dataset.header_crc_and_size(data)
    print(f"verified: body_crc32 0x{body_crc:08X} total {total} bytes "
          f"in {time.monotonic() - t0:.1f} s")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(prog="vrclock", description="Voice reminder board tool")
    sub = parser.add_subparsers(dest="command", required=True)

    p = sub.add_parser("build", help="build a dataset file from a JSON description")
    p.add_argument("spec")
    p.add_argument("-o", "--output", required=True)
    p.set_defaults(func=cmd_build)

    for name, func, help_ in (("ping", cmd_ping, "check the firmware answers"),
                              ("status", cmd_status, "show board state and stored dataset"),
                              ("upload", cmd_upload, "upload a dataset (.json or .bin)")):
        p = sub.add_parser(name, help=help_)
        if name == "upload":
            p.add_argument("file")
        p.add_argument("--port", default=DEFAULT_PORT)
        p.add_argument("--baud", type=int, default=DEFAULT_BAUD)
        p.set_defaults(func=func)

    args = parser.parse_args(argv)
    try:
        return args.func(args)
    except UsageError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2
    except protocol.CommandError as e:
        print(f"{args.command} failed: {e}", file=sys.stderr)
        return 1
    except protocol.ProtocolError as e:
        print(f"{args.command} failed: {e} (is the M2 firmware running?)", file=sys.stderr)
        return 1
    except OSError as e:
        # pyserial's SerialException is an OSError: the port failed mid-transfer.
        print(f"error: {args.port}: {e} (is another program, e.g. the serial monitor, "
              "using it, or was the cable unplugged?)", file=sys.stderr)
        return 2
