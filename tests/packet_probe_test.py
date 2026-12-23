import contextlib
import io
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import probe_game_packets as probe


CLIENT = bytes((192, 0, 2, 11))
SERVER = bytes((198, 51, 100, 21))
CLIENT_PORT = 51001
SERVER_PORT = 9637
MARKER = b"CACT synthetic lantern check"
SENDER = b"Synthetic sender"


def frame(opcode, payload):
    return struct.pack("<HI", opcode, len(payload)) + payload


def packet(payload, sequence, source=SERVER, destination=CLIENT,
           source_port=SERVER_PORT, destination_port=CLIENT_PORT):
    ethernet = bytes(12) + struct.pack("!H", 0x0800)
    ip = struct.pack("!BBHHHBBH4s4s", 0x45, 0, 40 + len(payload), 0, 0, 64, 6, 0,
                     source, destination)
    tcp = struct.pack("!HHIIBBHHH", source_port, destination_port, sequence, 0, 0x50, 0x18, 0, 0, 0)
    return ethernet + ip + tcp + payload


def capture(packets):
    header = struct.pack("<IHHIIII", 0xa1b2c3d4, 2, 4, 0, 0, 65535, 1)
    records = [struct.pack("<IIII", 1, 0, len(segment), len(segment)) + segment for segment in packets]
    return header + b"".join(records)


def inspect(checker, packets, forward=False, normal=False):
    command = [checker, "198.51.100.21", str(SERVER_PORT), "192.0.2.11", str(CLIENT_PORT), MARKER.decode()]
    if forward:
        command.append("--forward-marker")
    if normal:
        command.append("--normal-test")
    result = subprocess.run(
        command, input=capture(packets), capture_output=True, check=True, timeout=5,
    )
    assert MARKER not in result.stderr
    assert SENDER not in result.stdout and SENDER not in result.stderr
    if forward:
        return result.stdout
    assert MARKER not in result.stdout
    if normal:
        assert b"header_candidate" not in result.stdout + result.stderr
        return json.loads(result.stdout)
    return result.stdout.decode()


def normal_trial(checker, sudo_tcpdump, capture_status=0, truncated=False):
    """Run the actual checker against a synthetic stdin pipe with no access to a live interface."""
    token = "0a1b2c3d"
    marker = b"CACT normal " + token.encode()
    normal = frame(0x001f, b"ABCD" + struct.pack("<H", len(marker)) + marker)
    fixture = capture([packet(normal, 123)])
    if truncated:
        fixture += b"\x01\x02"
    popen = subprocess.Popen

    def synthetic_source(command, **kwargs):
        if command[0] == checker:
            return popen(command, **kwargs)
        if sudo_tcpdump:
            assert command[:4] == ["/usr/bin/sudo", "-n", "--", "/usr/bin/timeout"]
            assert "20s" in command and "/usr/bin/tcpdump" in command and "-Z" in command
            expression = command[-1]
        else:
            assert command[0] == "dumpcap" and "duration:20" in command
            expression = command[command.index("-f") + 1]
        assert command[command.index("-w") + 1] == "-" and command[command.index("-c") + 1] == "2048"
        assert expression == (
            "ip and tcp and src host 198.51.100.21 and src port 9637 and dst host 192.0.2.11 and dst port 51001"
        )
        script = f"import sys; sys.stdout.buffer.write({fixture!r}); sys.exit({capture_status})"
        return popen([sys.executable, "-c", script], **kwargs)

    args = ["probe", "--normal-test", "--checker", checker]
    if sudo_tcpdump:
        args.append("--sudo-tcpdump")
    stdout, stderr = io.StringIO(), io.StringIO()
    with (tempfile.TemporaryDirectory() as folder,
          mock.patch.object(probe, "BUILD", Path(folder)),
          mock.patch.object(sys, "argv", args),
          mock.patch.object(sys, "stdin", io.StringIO()),
          mock.patch.object(probe, "command_output", return_value="123\n"),
          mock.patch.object(probe, "game_pid", return_value=234),
          mock.patch.object(probe, "verified_flow", return_value=(("198.51.100.21", SERVER_PORT),
                                                                  ("192.0.2.11", CLIENT_PORT))),
          mock.patch.object(probe, "capture_interface", return_value="fake0"),
          mock.patch.object(probe.secrets, "token_hex", return_value=token),
          mock.patch.object(subprocess, "Popen", side_effect=synthetic_source),
          contextlib.redirect_stdout(stdout), contextlib.redirect_stderr(stderr)):
        interrupted = truncated or capture_status == 137
        assert probe.main() == int(interrupted)
        assert marker.decode() in stderr.getvalue() and token not in stdout.getvalue()
        report, = Path(folder).iterdir()
        assert report.stat().st_mode & 0o077 == 0 and report.read_text() == stdout.getvalue()
        expected = {
            "selected_packets": 1, "marker_occurrences": 1, "normal_candidates": 1,
            "opcode": "0x001f", "body_text_offset": 6, "trailer_bytes": 0, "sender_verified": False,
        }
        if interrupted:
            expected["capture_complete"] = False
        assert json.loads(report.read_text()) == expected
        try:
            probe.record_normal_test(json.dumps(dict(json.loads(report.read_text()), unexpected="data")))
        except RuntimeError:
            pass
        else:
            raise AssertionError("Unexpected diagnostic fields must not be stored")
        assert list(Path(folder).iterdir()) == [report]


def main():
    checker = sys.argv[1]
    normal_trial(checker, False)
    normal_trial(checker, True)
    normal_trial(checker, True, capture_status=124)
    normal_trial(checker, True, capture_status=137)
    normal_trial(checker, True, capture_status=137, truncated=True)
    forbidden = subprocess.run(
        [checker, "198.51.100.21", str(SERVER_PORT), "192.0.2.11", str(CLIENT_PORT), MARKER.decode(),
         "--normal-test", "--forward-marker"], input=capture([]), capture_output=True, timeout=5,
    )
    assert forbidden.returncode != 0 and not forbidden.stdout and MARKER not in forbidden.stderr
    candidate = frame(0x0277, struct.pack("<H", len(SENDER)) + SENDER
                      + struct.pack("<H", len(MARKER)) + MARKER)
    packets = [
        packet(candidate, 10, source_port=SERVER_PORT - 1),
        packet(candidate, 100, source=CLIENT, destination=SERVER,
               source_port=CLIENT_PORT, destination_port=SERVER_PORT),
        packet(candidate[:10], 1000),
        packet(candidate[20:], 1020),
        packet(candidate[20:], 1020),
        packet(candidate[10:20], 1010),
    ]
    output = inspect(checker, packets)
    assert "selected_packets=4 marker_occurrences=1 chat_candidates=1 candidates_with_sender=1" in output
    assert json.loads(inspect(checker, packets, forward=True)) == {
        "channel": "normal", "sender": "", "message": MARKER.decode(),
    }

    other_format = frame(0x001f, bytes(4) + struct.pack("<H", len(MARKER)) + MARKER)
    output = inspect(checker, [packet(other_format, 2000)])
    assert "opcode=0x001f" in output and "marker_size_prefix=1" in output
    assert "marker_occurrences=1 chat_candidates=0 candidates_with_sender=0" in output

    # A complete normal message, split across TCP segments with retransmission.
    trial = inspect(checker, [
        packet(other_format[:17], 2000), packet(other_format[:17], 2000),
        packet(other_format[17:], 2017),
    ], normal=True)
    assert trial == {"selected_packets": 3, "marker_occurrences": 1, "normal_candidates": 1,
                     "opcode": "0x001f", "body_text_offset": 6, "trailer_bytes": 0, "sender_verified": False}
    with tempfile.TemporaryDirectory() as folder, mock.patch.dict(os.environ, {"CACT_001F_LOG_DIR": folder}):
        path = Path(folder) / "normal-001f.jsonl"
        inspect(checker, [packet(candidate, 2000)], normal=True)
        inspect(checker, [packet(other_format * 2, 2000)], normal=True)
        assert not path.exists()
        inspect(checker, [packet(other_format, 2000)], normal=True)
        raw = path.read_bytes()
        assert MARKER not in raw and SENDER not in raw
        assert path.stat().st_mode & 0o077 == 0
        entry = json.loads(raw)
        assert entry["opcode"] == "0x001F" and entry["layout_valid"] and entry["text_bytes"] == len(MARKER)
        assert entry["speaker"] == "unknown" and not entry["test_format"]
    for payload in (
        candidate, MARKER, other_format[:-1],
        frame(0x001f, bytes(4) + struct.pack("<H", len(MARKER) + 1) + b"!" + MARKER),
        frame(0x001f, bytes(4) + struct.pack("<H", len(MARKER)) + MARKER + b"!"),
        frame(0x001f, bytes(4) + struct.pack("<H", len(MARKER) - 1) + MARKER),
        frame(0x00b1, bytes(5) + struct.pack("<H", len(MARKER)) + MARKER + b"\0"),
    ):
        rejected = inspect(checker, [packet(payload, 2000)], normal=True)
        assert rejected["normal_candidates"] == 0 and "opcode" not in rejected
        if payload != candidate:
            assert not inspect(checker, [packet(payload, 2000)], forward=True)
    repeated = inspect(checker, [packet(other_format * 2, 2000)], normal=True)
    assert repeated == {"selected_packets": 1, "marker_occurrences": 2, "normal_candidates": 2}
    assert inspect(checker, [packet(other_format, 2000, source_port=SERVER_PORT + 1)], normal=True) == {
        "selected_packets": 0, "marker_occurrences": 0, "normal_candidates": 0,
    }
    assert json.loads(inspect(checker, [packet(other_format, 2000)], forward=True))["message"] == MARKER.decode()

    output = inspect(checker, [packet(candidate[:18], 3000), packet(candidate[26:], 3026)])
    assert "marker_occurrences=0 chat_candidates=0" in output
    assert inspect(checker, [packet(candidate + candidate, 4000)], forward=True) == b""
    assert inspect(checker, [packet(candidate, 5000, source_port=SERVER_PORT - 1)], forward=True) == b""


if __name__ == "__main__":
    main()
