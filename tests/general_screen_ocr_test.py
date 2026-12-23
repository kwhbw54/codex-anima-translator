"""Synthetic general chat recognition and row alignment checks."""

from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import screen_chat_ocr as ocr


def block(lines):
    output = ["level\tpage_num\tblock_num\tpar_num\tline_num\tword_num\tleft\ttop\twidth\theight\tconf\ttext"]
    for i, text in enumerate(lines):
        bounds = f"3\t{6 + 54 * i}\t580\t39"
        output.append(f"4\t1\t1\t1\t{i+1}\t0\t{bounds}\t-1\t")
        output.append(f"5\t1\t1\t1\t{i+1}\t1\t{bounds}\t90\t{''.join(text.split())}")
    return "\n".join(output + list(lines))


class GeneralScreenOcrTest(unittest.TestCase):
    def recognize(self, lines, *retries, primary=None, languages=None):
        frame = Image.new("L", (248, 18 * len(lines)), 12)
        with patch.object(ocr, "tesseract_text", side_effect=[primary or block(lines), *retries]) as read:
            rows = ocr.recognize_general(frame, ["tesseract", "stdin", "stdout"], {})
        self.assertEqual(read.call_count, 1 + len(retries))
        self.assertIn("tessedit_create_tsv=1", read.call_args_list[0].args[1])
        for call, language in zip(read.call_args_list[1:], languages or ["kor+eng"] * len(retries), strict=True):
            self.assertEqual(call.args[1][-4:], ["-l", language, "--psm", "7"])
            self.assertEqual(call.args[0].height, 17 * 4)
        return rows

    def test_korean_name_and_message_stay_on_their_line(self):
        rows = self.recognize(
            ["[NPC][해]: 안녕", "[一般]River]: 739", "[一般][仮H]: 모임 말아요?",
             "［ 一 般 ］[Sky]：See you!", "[ささやき][해]: 안녕", "[全体][해]: 안녕",
             "[ギルド][해]: 안녕", "[アニマ][해]: 안녕"],
            "[River]: 좋아", "[하늘]: 모임 맞아요?")
        self.assertEqual(rows, [("River", "좋아"), ("하늘", "모임 맞아요?"), ("Sky", "See you!")])

    def test_reject_mismatched_or_missing_boxes(self):
        lines = ["[一般][Blue]: 안녕", "[NPC][Green]: 여기"]
        output = block(lines)
        for bad in (output.replace("[Blue]:안녕", "[Red]:안녕"),
                    output.replace("\t580\t", "\t9000\t"),
                    output.replace("\t580\t", "\t?\t"), "\n".join(lines)):
            self.assertEqual(self.recognize(lines, primary=bad), [("Blue", "안녕")])

    def test_retry_cannot_replace_a_different_player_or_splice_lines(self):
        rows = self.recognize(["[一般][Blue]: 안녕", "[一般][River]: 42",
                               "[一般]하늘3]: 잘 가", "[一般][Green]: 19"],
                              "[Cyan]: 다른 말", "[River]: 42", "[하늘3]: 잘 가\n[해]: 다른 말",
                              subprocess.TimeoutExpired("tesseract", 4))
        self.assertEqual(rows, [("Blue", "안녕"), ("River", "42"), ("하늘3", "잘 가"), ("Green", "19")])

    def test_only_strict_general_fields_are_accepted(self):
        lines = ["[一般]: Hello", "[一般]Other]: 101", "[一般]123]: hello",
                 "[一般]하늘: 안녕", "[一般][Sky]: bad\x01", "하늘]: 안녕"]
        self.assertEqual(self.recognize(lines, primary="\n".join(lines)), [("", "Hello")])

    def test_keep_established_names_and_numeric_chat(self):
        lines = ["[一般][そら]: 안녕", "[一般][空]: 42", "[一般][하늘]: Hello"]
        self.assertEqual(self.recognize(lines, "[하늘]: 안녕", "[별]: 좋아", "[별]: 반가워"),
                         [("そら", "안녕"), ("空", "42"), ("하늘", "Hello")])

    def test_uncertain_header_requires_an_exact_general_label(self):
        lines = ["[?][A]: 안녕", "[-!][B]: 안녕", "[?][C]: 안녕", "[?][D]: 안녕"]
        rows = self.recognize(lines, "[NPC]", "[一般] ほか", "[ささやき]", "[一般]", "[하늘]: 반가워",
                              languages=["jpn"] * 4 + ["kor+eng"])
        self.assertEqual(rows, [("하늘", "반가워")])

    def test_compensate_for_dimming_but_not_black_backgrounds(self):
        for white, expected in ((255, 130), (240, 122), (20, 104)):
            frame = Image.new("L", (120, 20), 0)
            frame.paste(white, (0, 0, 40, 20))
            frame.paste(125 if white > 125 else white, (60, 0, 120, 20))
            with patch.object(ocr, "tesseract_text", return_value="") as read:
                ocr.recognize_general(frame, [], {})
            mask = read.call_args.args[0]
            self.assertEqual(mask.getpixel((270, 30)), 0 if min(125, white) >= expected else 255)

    def test_limit_and_scroll(self):
        lines = [f"[一般][하늘]: {i}" for i in range(8)]
        rows = self.recognize(lines, *(f"[하늘]: {i}" for i in range(4, 8)))
        self.assertEqual(ocr.new_rows([], rows), rows[-4:])
        self.assertEqual(ocr.new_rows(rows, rows), [])
        self.assertEqual(ocr.new_rows(rows[:2], rows[1:4]), rows[2:4])
        self.assertEqual(ocr.new_rows(rows[:2], rows[4:]), rows[4:])
        self.assertEqual(ocr.new_rows(rows[1:3], rows[:4]), rows[3:4])


if __name__ == "__main__":
    unittest.main()
