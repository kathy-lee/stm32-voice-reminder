"""The vrclock command line: build offline, clear errors for bad input and ports."""
import json
import pathlib

from vrclock import cli, dataset

CHIRP = pathlib.Path(__file__).resolve().parents[1] / "vectors/chirp.adpcm"


def write_spec(tmp_path, alarm):
    (tmp_path / "clip.adpcm").write_bytes(CHIRP.read_bytes()[:512])
    spec = tmp_path / "alarms.json"
    spec.write_text(json.dumps({"clips": ["clip.adpcm"], "alarms": [alarm]}))
    return spec


def test_build_writes_file(tmp_path, capsys):
    spec = write_spec(tmp_path, {"time": "07:30", "repeat": "weekdays", "clip": 0})
    out = tmp_path / "dataset.bin"
    assert cli.main(["build", str(spec), "-o", str(out)]) == 0
    clips, alarms = dataset.parse(out.read_bytes())
    assert len(clips[0]) == 512
    assert (alarms[0].hour, alarms[0].minute, alarms[0].repeat) == (7, 30, "weekdays")
    assert "1 clip" in capsys.readouterr().out


def test_build_rejects_invalid_json(tmp_path, capsys):
    spec = write_spec(tmp_path, {"time": "25:00", "repeat": "daily", "clip": 0})
    assert cli.main(["build", str(spec), "-o", str(tmp_path / "x.bin")]) == 2
    assert "hour" in capsys.readouterr().err


def test_build_reports_missing_clip_file(tmp_path, capsys):
    spec = tmp_path / "alarms.json"
    spec.write_text(json.dumps({"clips": ["missing.adpcm"], "alarms": []}))
    assert cli.main(["build", str(spec), "-o", str(tmp_path / "x.bin")]) == 2
    assert "missing.adpcm" in capsys.readouterr().err


def test_cli_reports_unopenable_port(capsys):
    assert cli.main(["status", "--port", "/dev/does-not-exist"]) == 2
    err = capsys.readouterr().err
    assert "/dev/does-not-exist" in err
    assert "Traceback" not in err


def test_cli_reports_port_error_during_transfer(monkeypatch, capsys):
    """Another program reading the same port (e.g. cat) makes pyserial raise
    mid-transfer: one clear line and exit 2, no traceback."""
    class StolenPort:
        def write(self, data):
            pass

        def read(self, n):
            raise OSError("device reports readiness to read but returned no data")

        def reset_input_buffer(self):
            pass

    monkeypatch.setattr(cli.protocol, "open_serial", lambda port, baud: StolenPort())
    assert cli.main(["status"]) == 2
    err = capsys.readouterr().err
    assert "/dev/ttyACM0" in err
    assert "Traceback" not in err
