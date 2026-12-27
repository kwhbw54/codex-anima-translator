#!/usr/bin/env bash
set -euo pipefail
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
tar -xzf "$1" -C "$stage"
app="$stage/CACT"
diff -u <(printf '%s\n' CACT/{LICENSE,PRIVACY.md,CODE_SIGNING.md,THIRD_PARTY.md,CACT,CACT-Local-LLM.sh,cact-openai-connection.py,cact-overlay,cact-window-region,doc/linux.html,screen_chat_ocr.py} | LC_ALL=C sort) \
        <(cd "$stage" && find . ! -type d -printf '%P\n' | LC_ALL=C sort)
test -z "$(find "$stage" -type l -print -quit)"
for program in CACT CACT-Local-LLM.sh cact-overlay cact-window-region; do
    test -x "$app/$program"
done
for notice in LICENSE PRIVACY.md CODE_SIGNING.md THIRD_PARTY.md; do cmp "$notice" "$app/$notice"; done
cmp doc/linux.html "$app/doc/linux.html"
"$app/CACT" --help >/dev/null
/usr/bin/python3 -IB - "$app/CACT" <<'PY'
import runpy, sys
from unittest.mock import patch

launcher = sys.argv[1]
main = runpy.run_path(launcher)["main"]
for options, expected in [([], "--no-ollama"), (["--ollama-model", "test:1b"], "--ollama-model=test:1b")]:
    with patch.object(sys, "argv", [launcher, "--setup", *options]), patch("subprocess.run") as run:
        main()
        assert run.call_args.args[0][1:] == ["--receive-ocr-stdin", expected]
PY
/usr/bin/python3 -IB "$app/screen_chat_ocr.py" --help >/dev/null
/usr/bin/python3 -IB tests/chat_rules_test.py "$app/cact-overlay"
