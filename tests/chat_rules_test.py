from contextlib import closing
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from threading import Thread
import json
import os
import sqlite3
import subprocess
import sys
import tempfile
import time
import unittest


BINARY = Path(sys.argv.pop(1)).resolve()


class ChatRulesTest(unittest.TestCase):
    def setUp(self):
        profile = tempfile.TemporaryDirectory(prefix="cact-chat-rules-")
        self.addCleanup(profile.cleanup)
        self.profile = Path(profile.name)
        self.environment = dict(os.environ, QT_QPA_PLATFORM="offscreen", QT_QUICK_BACKEND="software",
                                DBUS_SESSION_BUS_ADDRESS=f"unix:path={self.profile / 'no-session-bus'}")
        self.environment.pop("OPENAI_API_KEY", None)
        for name in ("CONFIG_HOME", "DATA_HOME", "RUNTIME_DIR", "STATE_HOME", "CACHE_HOME"):
            directory = self.profile / name.lower()
            directory.mkdir(mode=0o700)
            self.environment[f"XDG_{name}"] = str(directory)
        self.config = self.profile / "config_home/CACT/chat-translation.json"
        self.archive = self.profile / "data_home/CACT/chat-history"
        self.log = self.profile / "process.log"

    def diagnostic_contains(self, event):
        return any(event in log.read_text() for log in (self.profile / "state_home").rglob("*.log")) or \
            event in self.log.read_text()

    def receive(self, cases, *options, log_event=None):
        messages = b"".join(json.dumps({
            "source": "packet", "channel": "world", "sender": "Synthetic", "message": original,
        }).encode() + b"\n" for original in cases)
        local = [] if "--no-ollama" in options or "--ollama-port" in options else ["--ollama-port", "1"]
        with self.log.open("w") as log, subprocess.Popen(
            [str(BINARY), "--receive-public-chat-stdin", "--chat-log", *local, *options],
            env=self.environment, stdin=subprocess.PIPE, stdout=log, stderr=log,
        ) as app:
            try:
                app.stdin.write(messages)
                app.stdin.close()
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and app.poll() is None:
                    found = {}
                    for date in sorted(self.archive.glob("chat-*.sqlite3")):
                        try:
                            with closing(sqlite3.connect(date.as_uri() + "?mode=ro", uri=True, timeout=0.1)) as db:
                                found.update(db.execute("SELECT message, translation FROM messages ORDER BY id"))
                        except sqlite3.OperationalError:
                            break
                    if (all(found.get(message) == translated for message, translated in cases.items()) and
                            (log_event is None or self.diagnostic_contains(log_event))):
                        return
                    time.sleep(0.04)
                self.fail(f"Expected translations were not written.\n{self.log.read_text()}")
            finally:
                if app.poll() is None:
                    app.terminate()
                    app.wait(timeout=3)

    def capture_model_requests(self, examples, local=None):
        received = {}
        translated = "モデルの回答です。"

        class Model(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass

            def do_POST(self):
                system, user = json.loads(self.rfile.read(int(self.headers["Content-Length"])))["messages"]
                received[user["content"]] = system["content"]
                response = json.dumps({"done": True, "message": {"role": "assistant", "content": translated}}).encode()
                self.send_response(200)
                self.send_header("Content-Length", str(len(response)))
                self.end_headers()
                self.wfile.write(response)

        with HTTPServer(("127.0.0.1", 0), Model) as server:
            worker = Thread(target=server.serve_forever, args=(0.02,), daemon=True)
            worker.start()
            try:
                self.receive({**dict.fromkeys(examples, translated), **(local or {})},
                             "--ollama-port", str(server.server_port))
            finally:
                server.shutdown()
                worker.join()
        self.assertEqual(set(received), set(examples))
        return received

    def check_model_hints(self, examples, local=None):
        received = self.capture_model_requests(examples, local)
        for original, expected in examples.items():
            payload, _, reminder = received[original].partition("Glossary: ")[2].partition("\n")
            self.assertEqual(reminder, "Translate the next message into Japanese. Output only the translated chat line.")
            glossary = json.loads(payload)
            self.assertTrue(set(expected) <= {term["target"] for term in glossary}, original)

    def test_mixed_recruitment_and_joined_slang_reach_the_model(self):
        self.check_model_hints({
            "LFM 얼처 필미 힐러 3/6": ["氷の軒", "フィールドミッション", "回復役"],
            "수정동굴 서쪽 LF healer": ["クリスタル洞窟", "回復役"],
            "수정 동굴 필드미션 가요": ["クリスタル洞窟", "フィールドミッション"],
        })

    def test_lake_garden_in_new_and_existing_profiles(self):
        self.check_model_hints({"LFM LG boss runs 2/6": ["湖庭園"], "호수공원 보스 갈분": ["湖庭園"],
                                "Lake Garden LF tank": ["湖庭園"]})
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        rules["dungeons"] = [row for row in rules["dungeons"] if row.get("code") != "LG"]
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.check_model_hints({"68+ lg boss run LF healer": ["湖庭園"], "호수정원 가실분": ["湖庭園"]})
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)
        rules["dungeons"].append({"en": "Synthetic Garden", "code": "LG", "ja": "合成庭園"})
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.check_model_hints({"LF tank LG 4/6": ["合成庭園"]})

    def test_slang_context_with_older_profile_and_no_word_boundaries(self):
        self.receive({"gracias": "ありがとう"}, "--no-ollama")
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        rules["ko_field_areas"].pop("얼처", None)
        rules["terms"]["ko"]["필미"] = "フィールド任務"
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        joined = "얼처필미같이갈사람?"
        invite = "LFM 필미 가실래요?"
        level = "업 ㅊㅊ 다음은 수정 가자"
        edit = "오타 수정 부탁해요"
        prompts = self.capture_model_requests([joined, invite, level, edit])
        for term in ("얼처", "氷の軒", "필미", "フィールドミッション"):
            self.assertIn(term, prompts[joined])
        self.assertIn("フィールド任務", prompts[invite].partition("Glossary: ")[2])
        self.assertIn("クリスタル洞窟", prompts[level])
        self.assertNotIn("クリスタル洞窟", prompts[edit].partition("Glossary: ")[2])
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_retired_stock_patterns_do_not_override_the_model(self):
        self.receive({"gracias": "ありがとう"})
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        self.assertEqual(rules["rules"], [])
        old = Path(__file__).resolve().parents[1] / "data/legacy-chat-patterns.json"
        rules["rules"] = json.loads(old.read_text(encoding="utf-8"))
        rules["rules"][1]["ja"] = "自分の招待訳"
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.receive({"add me to your party": "", "invite me": "自分の招待訳"}, "--no-ollama")
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_bundled_slang_and_per_profile_edits(self):
        self.receive({"GG": "GG（おつ！）", "ggs": "ggs（楽しかった！）", "gg EZ": "gg EZ（楽勝ｗ ※煽り）"},
                     "--no-ollama")
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        rules["slang"] = {"gg": "いい勝負！", "gg ez": False, "test gl": "テスト！"}
        rules["phrases"]["gl"] = "応援してるよ"
        tomb = next(entry for entry in rules["dungeons"] if entry["code"] == "TOEH")
        tomb.update({"code": "AFK", "short_ja": "合成の墓"})
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.receive({"Gg": "Gg（いい勝負！）", "gl!": "応援してるよ", "GG EZ": "", "test GL": "test GL（テスト！）",
                      "afk": ""}, "--no-ollama")
        self.check_model_hints({"afk 3/6": ["合成の墓"]})
        rules["slang"]["ＧＧ"] = "重複"
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.receive({"gg!": "gg!（おつ！）"}, "--no-ollama", log_event="Using bundled chat rules")
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_legacy_stock_slang_changes_without_replacing_user_edits(self):
        self.receive({"gracias": "ありがとう"})
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        del rules["slang"]
        rules["phrases"].update({"ty": "ありがとう", "thx": "助かったよ", "brb": "すぐ戻ります",
                                 "omw": "向かっています", "np": {"ja": "大丈夫", "exclamation": "大丈夫！"}})
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.receive({"ty": "ty（ありがと！）", "thx": "助かったよ", "brb": "brb（すぐ戻る！）",
                      "omw": "omw（今向かってる！）", "np!": "np!（大丈夫！）"}, "--no-ollama")
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_edit_rules_and_reload_with_the_same_binary(self):
        original_binary = BINARY.stat().st_mtime_ns
        self.receive({"gracias": "ありがとう"})
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        tomb = next(entry for entry in rules["dungeons"] if entry["code"] == "TOEH")
        tomb["en_aliases"].append("Example Vault")
        tomb["short_ja"] = "合成の墓"
        rules["roles"]["dps"]["en"].append("spark")
        rules["roles"]["dps"]["ja"] = "攻撃担当"
        rules["ko_field_areas"]["합성 초원"] = "合成草原"
        rules["phrases"]["gracias"] = "助かりました"
        rules["rules"].insert(0, {
            "pattern": r"Equipo de práctica ([0-9]+)/([0-9]+)",
            "ja": "練習PT（${1}/${2}人）",
        })
        self.config.write_text(json.dumps(rules, ensure_ascii=False), encoding="utf-8")

        self.check_model_hints({
            "Example Vault boss run spark 4/6": ["合成の墓", "攻撃担当"],
            "합성 초원 / 달오름 필미 하실분": ["合成草原", "月昇りの山", "フィールドミッション"],
        }, local={"gracias": "助かりました", "Equipo de práctica 2/6": "練習PT（2/6人）"})
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)
        self.assertEqual(BINARY.stat().st_mtime_ns, original_binary)

        broken = self.profile / "invalid.json"
        broken.write_text("{", encoding="utf-8")
        self.receive({"gracias": "ありがとう"}, "--chat-rules", str(broken))
        self.assertEqual(broken.read_text(encoding="utf-8"), "{")
        self.assertTrue(self.diagnostic_contains("Using bundled chat rules"))

    def test_legacy_terms_override_bundled_field_names_without_rewriting_the_profile(self):
        self.receive({"gracias": "ありがとう"})
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        del rules["ko_field_areas"]
        rules["terms"]["ko"]["달오름"] = "合成の山"
        self.config.write_text(json.dumps(rules, ensure_ascii=False), encoding="utf-8")
        self.check_model_hints({"달오름 해오름 칼바람 필미 하실분": ["合成の山", "日の出の山", "烈風の谷"]})
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_legacy_dungeon_runs_keep_custom_labels_without_rewriting_the_profile(self):
        self.receive({"gracias": "ありがとう"}, "--no-ollama")
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        mansion = next(entry for entry in rules["dungeons"] if entry["code"] == "VM")
        del mansion["ko_aliases"], rules["terms"]["ko"]["넷피"], rules["terms"]["ko"]["비셔스"]
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.check_model_hints({"넷피 벌러 비셔스 2판 가실분": ["Neffy", "ビシャス邸宅"]})
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)
        mansion.update(ko_aliases=["합성별칭"], short_ja="合成の館")
        rules["terms"]["ko"]["넷피"] = "合成通貨"
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.check_model_hints({"넷피 벌러 합성별칭 돌분": ["合成通貨", "合成の館"],
                                "넷피 벌러 비셔스 돌분": ["合成通貨", "ビシャス邸宅"]})
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_legacy_heroes_tomb_aliases_respect_custom_dungeons(self):
        self.receive({"gracias": "ありがとう"}, "--no-ollama")
        rules = json.loads(self.config.read_text(encoding="utf-8"))
        tomb = next(entry for entry in rules["dungeons"] if entry["code"] == "TOH")
        tomb.update(ko_aliases=["영던"], short_ja="合成の墓")
        rules["dungeons"].append({"en": "Synthetic Cave", "ja": "合成洞窟", "ko_aliases": ["영웅의 무덤"]})
        self.config.write_text(json.dumps(rules), encoding="utf-8")
        self.check_model_hints({"영웅의무덤 갈 아무나 [쉬움] 마지막 두분": ["合成の墓"],
                                "영웅의 무덤 아무나 마지막 한분": ["合成洞窟"]})
        self.assertEqual(json.loads(self.config.read_text(encoding="utf-8")), rules)

    def test_packet_mode_accepts_fallback_without_a_key(self):
        self.receive({"gracias": "ありがとう"}, "--openai-fallback", log_event="OpenAI fallback unavailable")

    def test_no_ollama_keeps_rules_without_implicit_cloud_access(self):
        self.receive({"gracias": "ありがとう", "Meet me at the old well.": ""}, "--no-ollama",
                     log_event="Showing original chat")
        self.assertFalse(self.diagnostic_contains("Ollama translation"))
        self.assertFalse(self.diagnostic_contains("Trying OpenAI fallback"))


if __name__ == "__main__":
    unittest.main()
