import json
import struct
import subprocess
import sys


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


def inspect(checker, packets, forward=False):
    command = [checker, "198.51.100.21", str(SERVER_PORT), "192.0.2.11", str(CLIENT_PORT), MARKER.decode()]
    if forward:
        command.append("--forward-marker")
    result = subprocess.run(
        command, input=capture(packets), capture_output=True, check=True, timeout=5,
    )
    assert MARKER not in result.stderr
    assert SENDER not in result.stdout and SENDER not in result.stderr
    if forward:
        return result.stdout
    assert MARKER not in result.stdout
    return result.stdout.decode()


def main():
    checker = sys.argv[1]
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

    output = inspect(checker, [packet(candidate[:18], 3000), packet(candidate[26:], 3026)])
    assert "marker_occurrences=0 chat_candidates=0" in output
    assert inspect(checker, [packet(candidate + candidate, 4000)], forward=True) == b""
    assert inspect(checker, [packet(candidate, 5000, source_port=SERVER_PORT - 1)], forward=True) == b""


if __name__ == "__main__":
    main()
