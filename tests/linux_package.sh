#!/usr/bin/env bash
set -euo pipefail
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
tar -xzf "$1" -C "$stage"
app="$stage/CACT"
diff -u <(printf '%s\n' CACT/{CACT,CACT-Local-LLM.sh,cact-openai-connection.py,cact-overlay,cact-window-region,doc/linux.html,screen_chat_ocr.py} | LC_ALL=C sort) \
        <(cd "$stage" && find . ! -type d -printf '%P\n' | LC_ALL=C sort)
test -z "$(find "$stage" -type l -print -quit)"
for program in CACT CACT-Local-LLM.sh cact-overlay cact-window-region; do
    test -x "$app/$program"
done
cmp doc/linux.html "$app/doc/linux.html"
"$app/CACT" --help >/dev/null
/usr/bin/python3 -IB "$app/screen_chat_ocr.py" --help >/dev/null
/usr/bin/python3 -IB tests/chat_rules_test.py "$app/cact-overlay"
