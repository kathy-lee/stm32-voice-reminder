"""UART protocol (M2 design §7) against a scripted fake board; no hardware, no real waiting."""
import pathlib
import struct

import pytest

from vrclock import crc, protocol
from vrclock.protocol import ABORT, DATA, FINISH, PING, START_UPLOAD, STATUS

VECTOR = (pathlib.Path(__file__).resolve().parents[1] / "vectors/dataset_basic.bin").read_bytes()


class FakeClock:
    def __init__(self):
        self.t = 0.0

    def __call__(self):
        return self.t


class FakeTransport:
    """A board that answers each request via `responder(cmd, payload)`.

    The responder returns a reply payload, (payload, delay_s), or None to drop
    the reply. read() advances the fake clock like a serial read timeout.
    """

    def __init__(self, responder, clock):
        self.responder, self.clock = responder, clock
        self.decoder = protocol.FrameDecoder()
        self.writes, self.requests = [], []
        self.pending = []           # (available_at, bytes)

    def write(self, data):
        self.writes.append(bytes(data))
        for cmd, seq, payload in self.decoder.feed(data):
            self.requests.append((cmd, payload))
            answer = self.responder(cmd, payload)
            if answer is None:
                continue
            payload_out, delay = answer if isinstance(answer, tuple) else (answer, 0.0)
            self.pending.append((self.clock.t + delay,
                                 protocol.encode_frame(cmd | 0x80, seq, payload_out)))

    def read(self, n):
        ready = [p for p in self.pending if p[0] <= self.clock.t]
        if ready:
            self.pending.remove(ready[0])
            return ready[0][1]
        self.clock.t += 0.05
        return b""

    def reset_input_buffer(self):
        pass


def ok_board(cmd, payload):
    return b"\x00\x00" if cmd == FINISH else b"\x00"


def make_link(responder):
    clock = FakeClock()
    transport = FakeTransport(responder, clock)
    return protocol.Link(transport, clock=clock), transport


def test_encode_known_frame():
    body = bytes([1, 0, 0, 0])
    assert protocol.encode_frame(1, 0) == b"\xA5" + body + crc.crc16_ccitt(body).to_bytes(2, "little")


def test_decoder_skips_text_prefix():
    frame = protocol.encode_frame(0x82, 5, b"\x00")
    assert protocol.FrameDecoder().feed(b"ready: press USER\r\n" + frame) == [(0x82, 5, b"\x00")]


def test_decoder_handles_split_and_a5_payload():
    frame = protocol.encode_frame(0x91, 0xA5, b"\xA5\xA5")
    d = protocol.FrameDecoder()
    assert d.feed(frame[:3]) == []
    assert d.feed(frame[3:]) == [(0x91, 0xA5, b"\xA5\xA5")]


def test_decoder_resyncs_after_false_start():
    real = protocol.encode_frame(0x82, 3, b"ab")
    stream = bytes([0xA5, 0x01, 0x00, 0x08, 0x00]) + real + b"\x00"
    assert protocol.FrameDecoder().feed(stream) == [(0x82, 3, b"ab")]


def test_request_resends_same_seq_after_lost_reply():
    calls = []

    def drop_first(cmd, payload):
        calls.append(cmd)
        return None if len(calls) == 1 else b"\x01vrclock-m2"

    link, t = make_link(drop_first)
    assert link.request(PING) == b"\x01vrclock-m2"
    assert len(t.writes) == 2 and t.writes[0] == t.writes[1]


def test_request_gives_up_after_three_resends():
    link, t = make_link(lambda cmd, payload: None)
    with pytest.raises(protocol.ProtocolError):
        link.request(PING)
    assert len(t.writes) == 4


def test_ping_and_status():
    def board(cmd, payload):
        if cmd == PING:
            return b"\x01vrclock-m2"
        return bytes([0, 1]) + struct.pack("<II", 0x1234ABCD, 868)

    link, _ = make_link(board)
    assert protocol.ping(link) == (1, "vrclock-m2")
    assert protocol.status(link) == {"state": "IDLE", "dataset": "VALID",
                                     "body_crc32": 0x1234ABCD, "total_size": 868}


def test_upload_order():
    link, t = make_link(ok_board)
    protocol.upload(link, VECTOR)
    cmds = [c for c, _ in t.requests]
    assert cmds == [START_UPLOAD, DATA, DATA, DATA, DATA, DATA, FINISH]
    assert t.requests[0][1] == struct.pack("<II", 868, struct.unpack_from("<I", VECTOR, 16)[0])
    offsets = [struct.unpack_from("<I", p)[0] for c, p in t.requests if c == DATA]
    assert offsets == [32, 288, 544, 800, 0]
    header = [p for c, p in t.requests if c == DATA][-1]
    assert header[4:] == VECTOR[:32]
    assert b"".join(p[4:] for c, p in t.requests[1:5]) == VECTOR[32:]


def test_upload_reports_progress():
    seen = []
    link, _ = make_link(ok_board)
    protocol.upload(link, VECTOR, progress=lambda done, total: seen.append((done, total)))
    assert seen[-1] == (868, 868)


def test_upload_uses_long_timeout_for_start():
    def slow_erase(cmd, payload):
        return (b"\x00", 3.0) if cmd == START_UPLOAD else ok_board(cmd, payload)

    link, t = make_link(slow_erase)
    protocol.upload(link, VECTOR)
    assert [c for c, _ in t.requests].count(START_UPLOAD) == 1


def test_upload_failure_raises_with_detail():
    def bad_finish(cmd, payload):
        return b"\x06\x0b" if cmd == FINISH else b"\x00"

    link, _ = make_link(bad_finish)
    with pytest.raises(protocol.CommandError) as e:
        protocol.upload(link, VECTOR)
    assert (e.value.status, e.value.detail) == (6, 11)


def test_upload_aborts_after_bad_arg():
    def bad_data(cmd, payload):
        return b"\x03" if cmd == DATA else b"\x00"

    link, t = make_link(bad_data)
    with pytest.raises(protocol.CommandError) as e:
        protocol.upload(link, VECTOR)
    assert e.value.status == 3
    assert t.requests[-1][0] == ABORT


def test_upload_busy_is_reported_without_abort():
    link, t = make_link(lambda cmd, payload: b"\x01")
    with pytest.raises(protocol.CommandError) as e:
        protocol.upload(link, VECTOR)
    assert e.value.status == 1
    assert [c for c, _ in t.requests] == [START_UPLOAD]


def test_upload_confirms_with_status_after_lost_finish():
    """§7.3: no FINISH reply (e.g. board reset) -> STATUS decides."""
    crc_ = struct.unpack_from("<I", VECTOR, 16)[0]

    def board(cmd, payload):
        if cmd == FINISH:
            return None
        if cmd == STATUS:
            return bytes([0, 1]) + struct.pack("<II", crc_, 868)
        return b"\x00"

    link, _ = make_link(board)
    protocol.upload(link, VECTOR)        # no exception: STATUS shows the uploaded dataset


class SerialLikeTransport(FakeTransport):
    """Like pyserial with timeout=0.05: read(n) returns at once only when n
    bytes are waiting; otherwise it waits for the whole timeout."""

    @property
    def in_waiting(self):
        return sum(len(b) for t, b in self.pending if t <= self.clock.t)

    def read(self, n):
        if self.in_waiting < n:
            self.clock.t += 0.05
        return super().read(n)


def test_request_does_not_wait_for_read_timeout():
    clock = FakeClock()
    link = protocol.Link(SerialLikeTransport(ok_board, clock), clock=clock)
    link.request(DATA, struct.pack("<I", 32) + bytes(256))
    assert clock.t < 0.05


def test_upload_cancelled_by_user_sends_abort():
    """§7.2: cancelling in the tool sends ABORT, so a new upload can start at once."""
    calls = {"data": 0}

    def board(cmd, payload):
        if cmd == DATA:
            calls["data"] += 1
            if calls["data"] == 2:
                raise KeyboardInterrupt
        return b"\x00"

    link, t = make_link(board)
    with pytest.raises(KeyboardInterrupt):
        protocol.upload(link, VECTOR)
    assert t.requests[-1][0] == ABORT
