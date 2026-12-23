"""Inspect only a verified game connection and report synthetic marker counts."""

import argparse
import ipaddress
import json
import os
from pathlib import Path
import pwd
import re
import resource
import secrets
import stat
import subprocess
import sys
import tempfile

CAPTURE_SECONDS = 20
CAPTURE_PACKETS = 2048
BUILD = Path(__file__).resolve().parents[1] / "build" / "linux"


def command_output(command):
    return subprocess.check_output(command, text=True, stderr=subprocess.DEVNULL, timeout=3)


def game_pid(window):
    title = command_output(["xdotool", "getwindowname", window]).strip()
    pid = int(command_output(["xdotool", "getwindowpid", window]).strip())
    if title != "Codex Anima" or pid <= 0:
        raise RuntimeError("Select the Codex Anima game window.")
    try:
        owned = os.stat(f"/proc/{pid}").st_uid == os.geteuid()
    except FileNotFoundError:
        owned = False
    if not owned:
        raise RuntimeError("The game PID is unavailable. Run on the game host as the same user.")
    return pid


def split_address(address):
    host, port = address.rsplit(":", 1)
    return str(ipaddress.IPv4Address(host)), int(port)


def verified_flow(pid, peer_port):
    sockets = command_output(["ss", "-H4tnp", "state", "established", f"( dst :{peer_port} )"])
    peer_matches = []
    for row in sockets.splitlines():
        fields = row.split(maxsplit=4)
        if len(fields) != 5 or not re.search(rf",pid={pid},fd=", fields[4]):
            continue
        client = split_address(fields[2])
        server = split_address(fields[3])
        if server[1] == peer_port:
            peer_matches.append((server, client))
    if len(peer_matches) != 1:
        raise RuntimeError(f"Expected one TCP flow for the game PID and port; found {len(peer_matches)}.")
    return peer_matches[0]


def capture_interface(server, client):
    routes = json.loads(command_output(["ip", "-j", "-4", "route", "get", server, "from", client]))
    device = routes[0].get("dev", "") if len(routes) == 1 else ""
    if not device or device == "any":
        raise RuntimeError("No single interface is available for the verified game flow.")
    return device


def normal_test_window():
    try:
        windows = command_output(["xdotool", "search", "--onlyvisible", "--name", "^Codex Anima$"]).split()
    except subprocess.CalledProcessError:
        windows = []
    if len(windows) != 1:
        raise RuntimeError("ゲームを1つだけ表示し、ゲームと同じデスクトップの端末で実行してください。")
    return windows[0]


def record_normal_test(output, *, interrupted=False):
    # Persist only the diagnostic schema, never the checker's raw stdout or stderr.
    report = json.loads(output)
    counts = {"selected_packets": CAPTURE_PACKETS, "marker_occurrences": 16, "normal_candidates": 16}
    if not isinstance(report, dict) or any(
        type(report.get(key)) is not int or not 0 <= report[key] <= limit for key, limit in counts.items()
    ):
        raise RuntimeError("一般チャットの照合結果を確認できませんでした。")
    layout = {"opcode": "0x001f", "body_text_offset": 6, "trailer_bytes": 0, "sender_verified": False}
    values = {key: report[key] for key in counts}
    if report["marker_occurrences"] == report["normal_candidates"] == 1 and report == {**values, **layout}:
        values.update(layout)
        message = "一般チャット候補と本文が1件一致しました。発言者の種別は未確認です。"
    elif report != values:
        raise RuntimeError("一般チャットの照合結果が想定外の形式です。")
    elif not report["selected_packets"]:
        message = "対象の受信データがありませんでした。"
    elif not report["marker_occurrences"]:
        message = "受信データにテスト文が見つかりませんでした。"
    else:
        message = "テスト文は検出しましたが、一般チャット候補を1件に絞れませんでした。"
    if interrupted:
        values["capture_complete"] = False
        print("受信が途中で終了したため、終了前に読み取れた範囲の判定を示します。", file=sys.stderr)
    line = json.dumps(values, separators=(",", ":"))
    with tempfile.NamedTemporaryFile(mode="w", encoding="utf-8", dir=BUILD, prefix="normal-test-",
                                     suffix=".json", delete=False) as output_file:
        print(line, file=output_file)
    print(message, file=sys.stderr)
    print(Path(output_file.name).name, "に判定結果を保存しました。", file=sys.stderr)
    print(line)


def probe(checker, marker, server, client, device, sudo_tcpdump, forward, normal_test=False):
    remote_host, remote_port = server
    local_host, local_port = client
    expression = (f"ip and tcp and src host {remote_host} and src port {remote_port}"
                  f" and dst host {local_host} and dst port {local_port}")
    if sudo_tcpdump:
        user = pwd.getpwuid(os.geteuid()).pw_name
        command = [
            "/usr/bin/sudo", "-n", "--", "/usr/bin/timeout", "--foreground", "-s", "TERM", "-k", "2s",
            f"{CAPTURE_SECONDS}s", "/usr/bin/tcpdump", "-Z", user, "-U", "-n", "-p", "-i", device,
            "-s", "65535", "-B", "2048", "-c", str(CAPTURE_PACKETS), "-w", "-", expression,
        ]
    else:
        command = [
            "dumpcap", "-q", "-p", "-i", device, "-F", "pcap", "-s", "65535", "-B", "2",
            "-a", f"duration:{CAPTURE_SECONDS}", "-c", str(CAPTURE_PACKETS), "-f", expression, "-w", "-",
        ]
    if not normal_test:
        print(f"Watching the verified inbound flow for up to {CAPTURE_SECONDS} seconds. "
              "Send the synthetic marker once in general chat.", file=sys.stderr, flush=True)
    with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as capture:
        try:
            checker_args = [checker, remote_host, str(remote_port), local_host, str(local_port), marker]
            if forward:
                checker_args.append("--forward-marker")
            if normal_test:
                checker_args.append("--normal-test")
            result = subprocess.run(
                checker_args,
                stdin=capture.stdout, stdout=subprocess.PIPE if normal_test else None, check=False, timeout=28,
            )
            capture.stdout.close()
            status = capture.wait(timeout=CAPTURE_SECONDS + 3 if normal_test else 3)
            expected_timeout = sudo_tcpdump and status == 124
            if normal_test and result.returncode in (0, 2) and result.stdout:
                # A forced shutdown can still leave a complete, decoded test frame in the pipe.
                interrupted = result.returncode != 0 or (status != 0 and not expected_timeout)
                record_normal_test(result.stdout, interrupted=interrupted)
                if interrupted:
                    print(f"受信終了コード {status}、解析終了コード {result.returncode}", file=sys.stderr)
                    return 1
                return 0
            if status != 0 and not expected_timeout:
                errors = capture.stderr.read(4096).lower()
                if b"password" in errors or b"not allowed to execute" in errors:
                    raise RuntimeError("The host did not authorize sudo for the dedicated capture command.")
                if b"permission" in errors or b"not permitted" in errors:
                    raise RuntimeError("The game host denied the capture process access to the interface.")
                raise RuntimeError(f"The capture command exited with status {status}.")
            return result.returncode
        finally:
            if capture.poll() is None:
                capture.terminate()
                try:
                    capture.wait(timeout=1)
                except subprocess.TimeoutExpired:
                    capture.kill()
                    capture.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--window", help="X11 window ID of Codex Anima. Auto-selected for --normal-test.")
    parser.add_argument("--normal-test", action="store_true",
                        help="Check one generated general chat message without forwarding or saving chat.")
    parser.add_argument("--peer-port", type=int, default=9637, help="Candidate remote TCP port.")
    parser.add_argument("--checker", help="Path to the built cact-packet-probe.")
    parser.add_argument("--marker", help="Exact synthetic general-chat sentence. Omit for metadata only.")
    parser.add_argument("--sudo-tcpdump", action="store_true",
                        help="Use host-authorized tcpdump and drop its privileges after opening the interface.")
    parser.add_argument("--forward-marker", action="store_true",
                        help="Pipe one confirmed synthetic general-chat marker to CACT for a translation trial.")
    args = parser.parse_args()
    if os.geteuid() == 0:
        parser.error("Run the probe as the unprivileged game user.")
    if args.normal_test:
        if args.marker is not None or args.forward_marker:
            parser.error("--normal-test generates its own marker and cannot forward chat.")
        args.checker = args.checker or str(BUILD / "cact-packet-probe")
        args.marker = "CACT normal " + secrets.token_hex(4)
    elif not args.window:
        parser.error("Specify --window or use --normal-test.")
    if not 1 <= args.peer_port <= 65535:
        parser.error("Choose a valid candidate peer port.")
    if args.marker is not None and (not args.checker or not re.fullmatch(r"[ -~]{12,96}", args.marker)):
        parser.error("Set --checker and a 12- to 96-character ASCII synthetic marker.")
    if args.forward_marker and (args.marker is None or not stat.S_ISFIFO(os.fstat(sys.stdout.fileno()).st_mode)):
        parser.error("Forwarding requires a test marker and output directly to a local CACT pipe.")
    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        window = hex(int(args.window or normal_test_window(), 0))
        if args.normal_test:
            if not os.access(args.checker, os.X_OK):
                raise RuntimeError("一般チャットの照合ツールがありません。cact-packet-probe をビルドしてください。")
            BUILD.mkdir(parents=True, exist_ok=True)
            print("一般チャット用のテスト文をコピーしてください。まだ送信しないでください。", file=sys.stderr)
            print(args.marker, file=sys.stderr, flush=True)
            if sys.stdin.isatty():
                print(f"この端末で Enter を押すと最長{CAPTURE_SECONDS}秒間、受信を確認します。", file=sys.stderr)
                input()
        server, client = verified_flow(game_pid(window), args.peer_port)
        device = capture_interface(server[0], client[0])
        print("Verified one inbound IPv4 TCP flow for the game PID.",
              file=sys.stderr if args.forward_marker or args.normal_test else sys.stdout, flush=True)
        if args.marker is not None:
            return probe(args.checker, args.marker, server, client, device, args.sudo_tcpdump, args.forward_marker,
                         args.normal_test)
    except RuntimeError as error:
        print(error, file=sys.stderr)
        return 1
    except (ValueError, OSError, subprocess.SubprocessError):
        print("Packet probe could not complete. Check the game window and the local commands.", file=sys.stderr)
        return 1
    except (EOFError, KeyboardInterrupt):
        return 130
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
