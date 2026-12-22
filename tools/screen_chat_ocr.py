"""Read general chat or a single selected region from a local Codex Anima X11/XWayland window."""

import argparse
from io import BytesIO
import json
from math import sqrt
import os
import re
import resource
import select
import stat
import subprocess
import sys
import time
import unicodedata

from PIL import Image, ImageOps


GENERAL_CHAT_ROW = re.compile(
    r"^\s*[\[［【]\s*一\s*般\s*[\]］】]\s*"
    r"(?:[\[［【]([^\[\]［］【】]{0,64})[\]］】]\s*)?[:：]\s*(\S.*)$"
)
MAX_WIDTH = 1280
MAX_HEIGHT = 512
MAX_SELECTION_WIDTH = 4096
MAX_SELECTION_HEIGHT = 2304
MAX_SELECTION_TEXT_BYTES = 2048
MAX_ROWS = 32
MAX_NEW_ROWS = 4
MAX_RECORD_BYTES = 4096
MIN_PUBLIC_CHAT_LUMINANCE = 145


def valid_field(text, max_bytes):
    return len(text.encode("utf-8")) <= max_bytes and all(
        unicodedata.category(char) not in ("Cc", "Zl", "Zp") for char in text
    )


def general_rows(visible_text):
    rows = []
    for line in visible_text.split("\n"):
        match = GENERAL_CHAT_ROW.fullmatch(line)
        if match:
            sender, body = ((part or "").strip() for part in match.groups())
            if body and valid_field(sender, 256) and valid_field(body, 2048):
                rows.append((sender, body))
    return rows[-MAX_ROWS:]


def new_rows(previous, current):
    if not previous:
        return current[-MAX_NEW_ROWS:]
    for count in range(min(len(previous), len(current)), 0, -1):
        if previous[-count:] == current[:count]:
            return current[count:][-MAX_NEW_ROWS:]
    return []


def window_pid(window):
    name = subprocess.check_output(
        ["xdotool", "getwindowname", window], text=True, stderr=subprocess.DEVNULL, timeout=2
    ).strip()
    pid = subprocess.check_output(
        ["xdotool", "getwindowpid", window], text=True, stderr=subprocess.DEVNULL, timeout=2
    ).strip()
    if name != "Codex Anima" or not pid.isascii() or not pid.isdecimal() or int(pid) <= 0:
        raise RuntimeError("The selected X11 window is not Codex Anima.")
    return pid


def read_region(helper, window, pid, region):
    process = subprocess.run(
        [helper, window, pid, *(str(value) for value in region)],
        stdout=subprocess.PIPE, timeout=3, check=False,
    )
    if process.returncode == 2:
        return None
    if process.returncode or len(process.stdout) > region[2] * region[3] + 64:
        raise RuntimeError("The selected game window region is unavailable.")
    with Image.open(BytesIO(process.stdout), formats=["PPM"]) as frame:
        if frame.size != tuple(region[2:]):
            raise RuntimeError("The selected region changed.")
        return frame.convert("L")


def tesseract_text(frame, command, environment):
    buffer = BytesIO()
    frame.save(buffer, format="PPM")
    result = subprocess.run(
        command, input=buffer.getvalue(), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        env=environment, timeout=4, check=False,
    )
    if result.returncode or len(result.stdout) > 16 * 1024:
        raise RuntimeError("Local Tesseract failed. Check the Japanese, English and Korean language files.")
    return result.stdout.decode("utf-8", errors="strict")


def recognize(frame, command, environment):
    enlarged = frame.resize((frame.width * 3, frame.height * 3), Image.Resampling.BICUBIC)
    text_mask = enlarged.point(lambda gray: 0 if gray >= MIN_PUBLIC_CHAT_LUMINANCE else 255)
    return tesseract_text(text_mask, command, environment)


def read_selection(args, window, pid, data_options, environment):
    frame = read_region(args.capture, window, pid, args.region)
    if frame is None:
        return 2
    # Enlarge small text without tripling the dimensions of a full-screen selection.
    scale = min(3, sqrt(5 * 1024 * 1024 / (frame.width * frame.height)))
    size = (max(1, int(frame.width * scale)), max(1, int(frame.height * scale)))
    contrast = ImageOps.autocontrast(frame).resize(size, Image.Resampling.BICUBIC)
    languages = "jpn+eng+kor"
    try:
        installed = subprocess.run([args.tesseract, "--list-langs", *data_options], env=environment,
                                   stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, timeout=2, check=False)
    except subprocess.TimeoutExpired:
        pass  # A slow optional language check should not block the default languages.
    else:
        if installed.returncode == 0 and b"chi_tra" in installed.stdout.splitlines():
            languages += "+chi_tra"
    command = [args.tesseract, "stdin", "stdout", "-l", languages, "--psm", "11",
               "-c", "debug_file=/dev/null", *data_options]
    result = tesseract_text(contrast, command, environment)
    text = "\n".join(line.strip() for line in result.splitlines() if line.strip()).encode("utf-8")
    if len(text) > MAX_SELECTION_TEXT_BYTES:
        return 3
    sys.stdout.buffer.write(text)
    return 0


def run(args):
    window = hex(int(args.window, 0))
    pid = window_pid(window)
    environment = os.environ.copy()
    environment["OMP_THREAD_LIMIT"] = "2"
    data_options = ["--tessdata-dir", args.tessdata_dir] if args.tessdata_dir else []
    if args.selection:
        return read_selection(args, window, pid, data_options, environment)
    command = [args.tesseract, "stdin", "stdout", "-l", "jpn+eng+kor",
               "--psm", "6", "-c", "debug_file=/dev/null", *data_options]
    output = sys.stdout.fileno()
    poll = select.poll()
    poll.register(output, select.POLLERR | select.POLLHUP)
    os.set_blocking(output, False)

    previous = []
    baseline = []
    while not poll.poll(0):
        frame = read_region(args.capture, window, pid, args.region)
        current = general_rows(recognize(frame, command, environment)) if frame and frame.getextrema()[1] else []
        if current and current == previous and current != baseline:
            for sender, body in new_rows(baseline, current):
                record = json.dumps({"channel": "normal", "sender": sender, "message": body},
                                    ensure_ascii=False, separators=(",", ":")).encode("utf-8") + b"\n"
                if len(record) <= MAX_RECORD_BYTES:
                    os.write(output, record)
            baseline = current
        previous = current
        time.sleep(1)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--capture", required=True, help="Path to cact-window-region.")
    parser.add_argument("--window", required=True, help="X11 window ID of Codex Anima.")
    parser.add_argument("--region", required=True, type=int, nargs=4, metavar=("X", "Y", "W", "H"))
    parser.add_argument("--selection", action="store_true", help="Read one chosen region and return its text.")
    parser.add_argument("--tesseract", default=os.environ.get("CACT_OCR_TESSERACT", "tesseract"))
    parser.add_argument("--tessdata-dir", default=os.environ.get("CACT_OCR_TESSDATA"))
    args = parser.parse_args()
    x, y, width, height = args.region
    width_limit, height_limit = (MAX_SELECTION_WIDTH, MAX_SELECTION_HEIGHT) if args.selection else (MAX_WIDTH, MAX_HEIGHT)
    if not (0 <= x <= 30000 and 0 <= y <= 30000 and 0 < width <= width_limit and 0 < height <= height_limit):
        parser.error(f"Select a window-relative region no larger than {width_limit} by {height_limit}.")
    if os.geteuid() == 0 or not stat.S_ISFIFO(os.fstat(sys.stdout.fileno()).st_mode):
        parser.error("Run unprivileged and pipe output directly to the CACT overlay.")
    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
        return run(args)
    except (BrokenPipeError, KeyboardInterrupt):
        return 0
    except RuntimeError as error:
        print(error, file=sys.stderr)
        return 1
    except (OSError, ValueError, subprocess.SubprocessError):
        print("Screen OCR stopped. Check the local OCR tools and the game window ID.", file=sys.stderr)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
