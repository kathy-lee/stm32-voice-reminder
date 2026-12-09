"""UART protocol v1 (M2 design §7): frames, retries and the upload sequence.

Frame: 0xA5 | cmd | seq | len (u16 LE) | payload | crc16 (u16 LE), CRC-16/
CCITT-FALSE over cmd..payload. The PC sends one request and waits for the
reply (cmd | 0x80, same seq) before sending the next; on timeout it resends
the same frame. Reused by the M4 GUI, so nothing here prints.
"""
import struct
import time

from . import crc, dataset

PING, STATUS, START_UPLOAD, DATA, FINISH, ABORT = 0x01, 0x02, 0x10, 0x11, 0x12, 0x13
SOF = 0xA5
MAX_PAYLOAD = 512
CHUNK = 256
START_TIMEOUT = 15.0

STATUS_NAMES = {0: "OK", 1: "BUSY", 2: "BAD_STATE", 3: "BAD_ARG",
                5: "FLASH_ERROR", 6: "VERIFY_FAILED", 7: "UNKNOWN_CMD"}
STATE_NAMES = {0: "IDLE", 1: "PLAYING", 2: "UPDATING", 3: "ERROR"}
DATASET_NAMES = {0: "EMPTY", 1: "VALID", 2: "CORRUPT"}
COMMAND_NAMES = {PING: "PING", STATUS: "STATUS", START_UPLOAD: "START_UPLOAD",
                 DATA: "DATA", FINISH: "FINISH", ABORT: "ABORT"}


class ProtocolError(Exception):
    """No valid reply after all resends (board absent, wrong port, wrong firmware)."""


class CommandError(Exception):
    """The board answered with a status other than OK."""

    def __init__(self, command, status, detail=0):
        self.command, self.status, self.detail = command, status, detail
        name = STATUS_NAMES.get(status, f"status {status}")
        super().__init__(f"{COMMAND_NAMES.get(command, hex(command))}: {name} (detail {detail})")


def encode_frame(cmd: int, seq: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("payload too long")
    body = struct.pack("<BBH", cmd, seq & 0xFF, len(payload)) + payload
    return bytes([SOF]) + body + struct.pack("<H", crc.crc16_ccitt(body))


class FrameDecoder:
    """Turns a byte stream into frames, with the board's resync rule (§7.1):
    a rejected candidate is cut at its start byte only, and the search for
    0xA5 restarts at the next byte. Non-frame bytes are skipped."""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data: bytes) -> list:
        self.buf += data
        frames = []
        while True:
            start = self.buf.find(SOF)
            if start < 0:
                self.buf.clear()
                return frames
            del self.buf[:start]
            if len(self.buf) < 5:
                return frames
            cmd, seq, length = struct.unpack_from("<BBH", self.buf, 1)
            if length > MAX_PAYLOAD:
                del self.buf[:1]
                continue
            need = 5 + length + 2
            if len(self.buf) < need:
                return frames
            if struct.unpack_from("<H", self.buf, 5 + length)[0] != crc.crc16_ccitt(self.buf[1:5 + length]):
                del self.buf[:1]
                continue
            frames.append((cmd, seq, bytes(self.buf[5:5 + length])))
            del self.buf[:need]


class Link:
    """Stop-and-wait requests over `transport` (.write(bytes), .read(n) with a
    short timeout, .reset_input_buffer())."""

    def __init__(self, transport, timeout: float = 1.0, retries: int = 3, clock=time.monotonic):
        self.transport, self.timeout, self.retries, self.clock = transport, timeout, retries, clock
        self.decoder = FrameDecoder()
        self.seq = 0

    def request(self, cmd: int, payload: bytes = b"", timeout: float | None = None) -> bytes:
        """Sends `cmd` and returns the reply payload; resends the same frame on timeout."""
        self.seq = (self.seq + 1) & 0xFF
        frame = encode_frame(cmd, self.seq, payload)
        for _ in range(self.retries + 1):
            self.transport.write(frame)     # send one frame
            deadline = self.clock() + (timeout or self.timeout)
            while self.clock() < deadline:      # wait...
                # Ask only for what is waiting: pyserial's read(n) otherwise
                # blocks for the whole port timeout until n bytes arrive.
                waiting = getattr(self.transport, "in_waiting", 0)
                for rcmd, rseq, rpayload in self.decoder.feed(self.transport.read(waiting or 1)):
                    if rcmd == cmd | 0x80 and rseq == self.seq:     # ...for THIS frame's reply
                        return rpayload     # only now return
        raise ProtocolError(f"no reply to {COMMAND_NAMES.get(cmd, hex(cmd))}")


def open_serial(port: str, baud: int):
    """Opens the ST-LINK virtual COM port; raises OSError (serial.SerialException) on failure."""
    import serial  # imported here so the tests and `build` work without pyserial
    return serial.Serial(port, baud, timeout=0.05)


def _check(cmd: int, reply: bytes) -> bytes:
    if not reply or reply[0] != 0:
        raise CommandError(cmd, reply[0] if reply else -1, reply[1] if len(reply) > 1 else 0)
    return reply


def ping(link) -> tuple:
    reply = link.request(PING)
    return reply[0], reply[1:].decode("ascii", "replace")


def status(link) -> dict:
    state, ds, body_crc, total = struct.unpack("<BBII", link.request(STATUS)[:10])
    return {"state": STATE_NAMES.get(state, str(state)), "dataset": DATASET_NAMES.get(ds, str(ds)),
            "body_crc32": body_crc, "total_size": total}


def _abort(link) -> None:
    """Best-effort ABORT; the board may be gone, which is fine here."""
    try:
        link.request(ABORT, timeout=0.2)
    except (ProtocolError, OSError):
        pass


def upload(link, data: bytes, progress=None) -> None:
    """Uploads a built dataset in the §7.3 order: body from offset 32, header
    last, then FINISH. Raises CommandError or ProtocolError on failure."""
    body_crc, total = dataset.header_crc_and_size(data)
    try:
        reply = link.request(START_UPLOAD, struct.pack("<II", total, body_crc),
                             timeout=START_TIMEOUT)
    except KeyboardInterrupt:
        _abort(link)
        raise
    _check(START_UPLOAD, reply)     # BUSY etc.: nothing started, so no ABORT
    try:
        for offset in range(dataset.HEADER_SIZE, total, CHUNK):
            chunk = data[offset:offset + CHUNK]
            _check(DATA, link.request(DATA, struct.pack("<I", offset) + chunk))
            if progress:
                progress(offset + len(chunk), total)
        _check(DATA, link.request(DATA, struct.pack("<I", 0) + data[:dataset.HEADER_SIZE]))
    except (CommandError, ProtocolError, OSError, KeyboardInterrupt):
        # Rejected, link lost or cancelled by the user (§7.2): end the upload on
        # the board, so a new one can start at once instead of getting BUSY.
        _abort(link)
        raise

    try:
        reply = link.request(FINISH)
    except ProtocolError:
        # Lost FINISH reply after a board reset: the stored dataset decides (§7.3).
        s = status(link)
        if s["dataset"] == "VALID" and s["body_crc32"] == body_crc and s["total_size"] == total:
            reply = b"\x00\x00"
        else:
            raise
    _check(FINISH, reply)
    if progress:
        progress(total, total)
