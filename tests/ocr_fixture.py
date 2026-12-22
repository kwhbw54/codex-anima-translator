#!/usr/bin/env python3
"""Synthetic inputs for the embedded OCR script. No display or model is used."""

import os
from pathlib import Path
import sys


tool = Path(sys.argv[0]).name
args = sys.argv[1:]
if tool == "xdotool":
    assert args[1] == "0x2a"
    print({"getwindowname": "Codex Anima", "getwindowpid": "1234"}[args[0]])
elif tool == "cact-window-region":
    assert args[:4] == ["0x2a", "1234", "11", "17"]
    width, height = map(int, args[4:])
    sys.stdout.buffer.write(f"P5\n{width} {height}\n255\n".encode() + bytes(width * height))
elif tool == "synthetic-tesseract":
    assert args[args.index("--tessdata-dir") + 1] == "synthetic data"
    if args[0] == "--list-langs":
        print("eng\njpn\nkor\nchi_tra")
    else:
        assert args[:2] == ["stdin", "stdout"]
        assert args[args.index("-l") + 1] == "jpn+eng+kor+chi_tra"
        assert args[args.index("--psm") + 1] == "11"
        assert sys.stdin.buffer.read().startswith(b"P5\n")
        print(os.environ["CACT_TEST_TEXT"])
else:
    raise SystemExit(1)
