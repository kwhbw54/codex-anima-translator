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


GENERAL_HEADER = re.compile(r"^\s*[\[［【]\s*一\s*般\s*[\]］】]\s*")
OTHER_HEADER = re.compile(r"^[\[［【]\s*\w+(?:\s+\w+)*\s*[\]］】]")
CHAT_FIELDS = re.compile(
    r"(?:(?:[\[［【]([^\[\]［］【】]{0,64})|([가-힣][가-힣0-9]{0,63}))[\]］】]\s*)?[:：]\s*(\S.*)"
)
HANGUL = re.compile(r"[\u1100-\u11ff\u3130-\u318f\uac00-\ud7a3]")
MAX_WIDTH = 1280
MAX_HEIGHT = 512
MAX_SELECTION_WIDTH = 4096
MAX_SELECTION_HEIGHT = 2304
MAX_SELECTION_TEXT_BYTES = 2048
MAX_ROWS = 32
MAX_NEW_ROWS = 4
MAX_RECORD_BYTES = 4096
PUBLIC_CHAT_LUMINANCE = 130
BLOCK_SCALE = 3


def valid_field(text, max_bytes):
    return len(text.encode("utf-8")) <= max_bytes and all(
        unicodedata.category(char) not in ("Cc", "Zl", "Zp") for char in text
    )


def chat_fields(text):
    match = CHAT_FIELDS.fullmatch(text)
    if match:
        sender = (match[1] or match[2] or "").strip()
        body = match[3].strip()
        if body and valid_field(sender, 256) and valid_field(body, 2048):
            return sender, body
    return None


def new_rows(previous, current):
    if not previous:
        return current[-MAX_NEW_ROWS:]
    for count in range(min(len(previous), len(current)), 0, -1):
        if previous[-count:] == current[:count]:
            return current[count:][-MAX_NEW_ROWS:]
    # A busy channel can scroll the entire previous block out between reads.
    # Don't replay older rows if an OCR correction changed only part of it.
    for i in reversed(range(len(current))):
        if current[i] in previous:
            return current[i + 1:][-MAX_NEW_ROWS:]
    return current[-MAX_NEW_ROWS:]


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


def tesseract_text(frame, command, environment, *, limit=16 * 1024):
    buffer = BytesIO()
    frame.save(buffer, format="PPM")
    result = subprocess.run(
        command, input=buffer.getvalue(), stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
        env=environment, timeout=4, check=False,
    )
    if result.returncode or len(result.stdout) > limit:
        raise RuntimeError("Local Tesseract failed. Check the Japanese, English and Korean language files.")
    return result.stdout.decode("utf-8", errors="strict")


def general_lines(output):
    # TSV and plain text come from the same recognition pass. Keep the original
    # spacing of the text and only use boxes whose words agree with that line.
    boxes, words, lines = [], [], []
    for line in output.splitlines():
        fields = line.split("\t", 11)
        if len(fields) != 12:
            if line.strip():
                lines.append(line.strip())
        elif fields[0] == "4":
            coords = fields[6:10]
            boxes.append(tuple(map(int, coords)) if all(re.fullmatch(r"[0-9]{1,5}", n) for n in coords) else None)
            words.append([])
        elif fields[0] == "5" and words:
            words[-1].append(fields[11])
    rows = []
    for i, line in enumerate(lines):
        header = GENERAL_HEADER.match(line)
        box = None
        if len(lines) == len(boxes) and "".join(line.split()) == "".join(words[i]):
            box = boxes[i]
        if header:
            rows.append((line[header.end():], box))
        elif box and line.startswith(("[", "［", "【", "(")) and not OTHER_HEADER.match(line):
            # An unreadable label is not evidence of a public channel. Recheck
            # just its pixels, without reusing any text from this first pass.
            rows.append((None, box))
    return rows[-MAX_ROWS:]


def read_strip(strip, command, language, environment):
    image = ImageOps.invert(strip.resize((strip.width * 4, strip.height * 4), Image.Resampling.BICUBIC))
    try:
        return tesseract_text(image, [*command, "-l", language, "--psm", "7"], environment).strip()
    except (RuntimeError, subprocess.TimeoutExpired):
        return ""


def read_korean_row(frame, box, command, environment, *, verify_header=False):
    left, top, width, height = box
    # The game renders the two Japanese glyphs plus brackets in about 2.5
    # line heights. Cut in the gap between ][, independent of window size.
    x = round(left / BLOCK_SCALE) + (5 * round(height / BLOCK_SCALE) + 1) // 2
    y = round(top / BLOCK_SCALE)
    bottom = round((top + height) / BLOCK_SCALE)
    if not (6 <= bottom - y <= 64 and top + height <= frame.height * BLOCK_SCALE and
            0 <= left < x * BLOCK_SCALE < left + width <= frame.width * BLOCK_SCALE):
        return None
    y, bottom = max(0, y - 2), min(frame.height, bottom + 2)
    if verify_header:
        header = frame.crop((max(0, round(left / BLOCK_SCALE) - 1), y, x, bottom))
        if not GENERAL_HEADER.fullmatch(read_strip(header, command, "jpn", environment)):
            return None
    right = min(frame.width, round((left + width) / BLOCK_SCALE) + 4)
    strip = frame.crop((x, y, right, bottom))
    # An isolated edge of the chat window can look like one more character.
    if right == frame.width:
        ink, _ = strip.point(lambda g: 255 if g >= PUBLIC_CHAT_LUMINANCE else 0).getprojection()
        gap = re.search(rb"\x00{32,}[\x00\x01]{1,12}\Z", bytes(ink))
        if gap and gap.start() > 0:
            strip = strip.crop((0, 0, gap.start() + 4, strip.height))
    result = read_strip(strip, command, "kor+eng", environment)
    return chat_fields(result) if len(result.splitlines()) == 1 else None


def reconcile_row(fields, retry):
    if not retry or not retry[0] or not any(HANGUL.search(part) for part in retry):
        return fields
    if not fields or not fields[0]:
        return retry
    sender, body = fields
    # Japanese-first OCR can turn a short Korean name into kanji. Require
    # Korean body text in both passes before changing an existing name.
    if (HANGUL.search(retry[0]) and HANGUL.search(body) and HANGUL.search(retry[1])
            and not sender.isascii() and re.fullmatch(r"[\u4e00-\u9fffA-Za-z0-9]+", sender)):
        sender = retry[0]
    if sender == retry[0] and HANGUL.search(retry[1]) and (HANGUL.search(body) or body.isdecimal()):
        body = retry[1]
    return sender, body


def recognize_general(frame, command, environment):
    enlarged = frame.resize((frame.width * BLOCK_SCALE, frame.height * BLOCK_SCALE), Image.Resampling.BICUBIC)
    # Follow the white chat text when the display dims. Cap compensation at
    # 20% so a dark background alone cannot become the new white level.
    white = max(204, frame.getextrema()[1])
    threshold = round(PUBLIC_CHAT_LUMINANCE * white / 255)
    text_mask = enlarged.point(lambda gray: 0 if gray >= threshold else 255)
    primary = [*command, "-l", "jpn+eng+kor", "--psm", "6",
               "-c", "tessedit_create_tsv=1", "-c", "tessedit_create_txt=1"]
    output = tesseract_text(text_mask, primary, environment, limit=256 * 1024)
    rows = general_lines(output)
    result = []
    for i, (text, box) in enumerate(rows):
        fields = chat_fields(text) if text is not None else None
        if box and i >= len(rows) - MAX_NEW_ROWS and (not fields or HANGUL.search(text) or fields[1].isdecimal()):
            # Re-read only this general row, never an adjacent line or another channel.
            retry = read_korean_row(frame, box, command, environment, verify_header=text is None)
            fields = reconcile_row(fields, retry)
        if fields:
            result.append(fields)
    return result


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
    command = [args.tesseract, "stdin", "stdout", *data_options, "-c", "debug_file=/dev/null"]
    output = sys.stdout.fileno()
    poll = select.poll()
    poll.register(output, select.POLLERR | select.POLLHUP)
    os.set_blocking(output, False)

    previous = []
    baseline = []
    while not poll.poll(0):
        frame = read_region(args.capture, window, pid, args.region)
        current = recognize_general(frame, command, environment) if frame and frame.getextrema()[1] else []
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
