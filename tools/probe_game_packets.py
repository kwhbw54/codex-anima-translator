"""Inspect only a verified game connection and report synthetic marker counts."""

import argparse
import ipaddress
import json
import os
import pwd
import re
import resource
import stat
import subprocess
import sys

CAPTURE_SECONDS = 20
CAPTURE_PACKETS = 2048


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


def probe(checker, marker, server, client, device, sudo_tcpdump, forward):
    remote_host, remote_port = server
    local_host, local_port = client
    expression = (f"ip and tcp and src host {remote_host} and src port {remote_port}"
                  f" and dst host {local_host} and dst port {local_port}")
    if sudo_tcpdump:
        user = pwd.getpwuid(os.geteuid()).pw_name
        command = [
            "/usr/bin/sudo", "-n", "--", "/usr/bin/timeout", "--preserve-status", "-s", "INT", "-k", "2s",
            f"{CAPTURE_SECONDS}s", "/usr/bin/tcpdump", "-Z", user, "-U", "-n", "-p", "-i", device,
            "-s", "65535", "-B", "2048", "-c", str(CAPTURE_PACKETS), "-w", "-", expression,
        ]
    else:
        command = [
            "dumpcap", "-q", "-p", "-i", device, "-F", "pcap", "-s", "65535", "-B", "2",
            "-a", f"duration:{CAPTURE_SECONDS}", "-c", str(CAPTURE_PACKETS), "-f", expression, "-w", "-",
        ]
    print(f"Watching the verified inbound flow for up to {CAPTURE_SECONDS} seconds. "
          "Send the synthetic marker once in general chat.", file=sys.stderr, flush=True)
    with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as capture:
        try:
            checker_args = [checker, remote_host, str(remote_port), local_host, str(local_port), marker]
            if forward:
                checker_args.append("--forward-marker")
            result = subprocess.run(
                checker_args,
                stdin=capture.stdout, check=False, timeout=28,
            )
            capture.stdout.close()
            status = capture.wait(timeout=3)
            expected_timeout = sudo_tcpdump and result.returncode == 0 and status in (124, 130)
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
    parser.add_argument("--window", required=True, help="X11 window ID of Codex Anima.")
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
    if not 1 <= args.peer_port <= 65535:
        parser.error("Choose a valid candidate peer port.")
    if args.marker is not None and (not args.checker or not re.fullmatch(r"[ -~]{12,96}", args.marker)):
        parser.error("Set --checker and a 12- to 96-character ASCII synthetic marker.")
    if args.forward_marker and (args.marker is None or not stat.S_ISFIFO(os.fstat(sys.stdout.fileno()).st_mode)):
        parser.error("Forwarding requires a test marker and output directly to a local CACT pipe.")
    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        window = hex(int(args.window, 0))
        server, client = verified_flow(game_pid(window), args.peer_port)
        device = capture_interface(server[0], client[0])
        print("Verified one inbound IPv4 TCP flow for the game PID.",
              file=sys.stderr if args.forward_marker else sys.stdout, flush=True)
        if args.marker is not None:
            return probe(args.checker, args.marker, server, client, device, args.sudo_tcpdump, args.forward_marker)
    except RuntimeError as error:
        print(error, file=sys.stderr)
        return 1
    except (ValueError, OSError, subprocess.SubprocessError):
        print("Packet probe could not complete. Check the game window and the local commands.", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        return 130
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
