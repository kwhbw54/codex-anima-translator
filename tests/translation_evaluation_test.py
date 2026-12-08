"""Exercise the evaluation CLI with synthetic local fixtures and replies."""

from contextlib import closing
from http.server import BaseHTTPRequestHandler, HTTPServer
import json
from pathlib import Path
import sqlite3
from subprocess import run
import sys
from tempfile import TemporaryDirectory
from threading import Thread


EN_CASE = {
    "id": "synthetic-english-case",
    "lang": "en",
    "source": "Bring two of Amberroot.",
    "reference": "琥珀草を二個持ってきて。",
    "known_errors": ["練習用の草を二個持ってきて。"],
    "checks": {"synthetic-terminology-check": "琥珀草"},
}
KO_CASE = {
    **EN_CASE,
    "id": "synthetic-korean-case",
    "lang": "ko",
    "source": "호박뿌리 두 개 가져오세요.",
}
SEMANTIC_CASE = {
    "id": "synthetic-polarity-mismatch",
    "lang": "en",
    "source": "Do not open the Amberroot crate.",
    "reference": "琥珀草の箱を開けないで。",
    "known_errors": [{"text": "琥珀草の箱を開けて。", "misses": "polarity"}],
    "checks": {"polarity": "開けないで", "action": "開け", "target": "琥珀草の箱"},
}
CASES = [EN_CASE, KO_CASE, {**KO_CASE, "id": "synthetic-mixed-output"}, SEMANTIC_CASE,
         {**SEMANTIC_CASE, "id": "synthetic-http-failure"}]
REPLIES = [(200, EN_CASE["reference"]), (200, "琥珀草を十二個持ってきて。"),
           (200, "琥珀草 두 개"), (200, "琥珀草の箱を開けて。"), (503, "")]


def check_cli(evaluator, directory):
    fixture = directory / "local-cases.json"
    encoded = json.dumps(CASES, ensure_ascii=False).encode("utf-8")
    fixture.write_bytes(encoded)
    base = [evaluator, "--cases", str(fixture)]
    result = run(base, capture_output=True, text=True, timeout=5)
    assert result.returncode == 0, result.stderr
    assert result.stdout == "Validated 5 synthetic quality cases.\n"

    # JSON with trailing whitespace is still valid, so this tests the size limit itself.
    fixture.write_bytes(encoded + b" " * (256 * 1024))
    result = run(base, capture_output=True, text=True, timeout=5)
    assert result.returncode == 2
    assert not result.stdout

    wrong_label = {**SEMANTIC_CASE, "known_errors": [{"text": "琥珀草の箱を開けて。", "misses": "action"}]}
    fixture.write_text(json.dumps([wrong_label], ensure_ascii=False), encoding="utf-8")
    result = run(base, capture_output=True, text=True, timeout=5)
    assert result.returncode == 2
    assert not result.stdout
    fixture.write_bytes(encoded)

    dictionary = directory / "terms.sqlite"
    with closing(sqlite3.connect(dictionary)) as db, db:
        db.execute("PRAGMA user_version = 1")
        db.execute("CREATE TABLE cact_terms (id INTEGER PRIMARY KEY, en TEXT, ko TEXT, ja TEXT)")
        db.execute("INSERT INTO cact_terms(en, ko, ja) VALUES (?, ?, ?)", ("Amberroot", "호박뿌리", "琥珀草"))

    requests = []

    class Stub(BaseHTTPRequestHandler):
        def log_message(self, *_):
            pass

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            status, translation = REPLIES[len(requests)]
            requests.append((self.path, body))
            data = json.dumps({"done": True, "message": {"role": "assistant", "content": translation}}).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

    with HTTPServer(("127.0.0.1", 0), Stub) as server:
        worker = Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            result = run(base + ["--ollama-model", "synthetic", "--ollama-port", str(server.server_port),
                                 "--dictionary", str(dictionary)], capture_output=True, text=True, timeout=10)
        finally:
            server.shutdown()
            worker.join()

    assert result.returncode == 2, result.stderr
    assert len(requests) == len(CASES)
    for (path, body), case in zip(requests, CASES):
        assert path == "/api/chat"
        assert body["messages"][1]["content"] == case["source"]
        assert "琥珀草" in body["messages"][0]["content"]
    rows = [json.loads(line) for line in result.stdout.splitlines()]
    assert len(rows) == len(CASES)
    expected = [
        ("en", True, True, True, "preserved", {}),
        ("ko", True, True, False, "mismatch", {}),
        ("ko", True, True, False, "unverifiable", {}),
        ("en", True, False, False, "preserved", {"polarity": False, "action": True, "target": True}),
        ("en", False, False, False, "not_checked", {"polarity": None, "action": None, "target": None}),
    ]
    for row, values in zip(rows, expected):
        lang, completed, checks_passed, passed, quantity_guard, semantic = values
        elapsed = row["elapsed_ms"]
        assert isinstance(elapsed, int) and elapsed >= 0
        expected_row = {
            "lang": lang, "completed": completed, "checks_passed": checks_passed, "passed": passed,
            "elapsed_ms": elapsed, "quantity_guard": quantity_guard, "hints": 1,
        }
        if semantic:
            expected_row["semantic"] = semantic
        assert row == expected_row
    assert not result.stderr


with TemporaryDirectory(prefix="cact-evaluation-test-") as temporary:
    check_cli(sys.argv[1], Path(temporary))
