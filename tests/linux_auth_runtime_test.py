"""Check the staged helper in a temporary home, session bus and GNOME keyring."""

import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def exercise(helper, home):
    # Never run the helper against the developer's default session.
    if home != Path.home() or not (home / "isolated-test").is_file() or not os.environ.get("DBUS_SESSION_BUS_ADDRESS"):
        raise RuntimeError("The test requires an isolated session")

    def run(command, profile="first", value=b""):
        result = subprocess.run([sys.executable, "-IB", helper, command, home / profile],
                                input=value, capture_output=True, timeout=10)
        reply = json.loads(result.stdout)
        if result.returncode and not (command == "load-gemini-key" and reply.get("error") == "no_key"):
            raise RuntimeError(f"Credential helper failed: {command}")
        return reply

    run("save-gemini-key", value=b"synthetic-gemini")
    run("save-key", value=b"synthetic-openai")
    run("save-gemini-key", "second", b"synthetic-second")
    assert run("load-gemini-key")["token"] == "synthetic-gemini"
    assert run("remove-gemini-key")["provider"] == "gemini-removed"
    assert run("load-gemini-key")["error"] == "no_key"
    assert run("load-key")["token"] == "synthetic-openai"
    assert run("load-gemini-key", "second")["token"] == "synthetic-second"
    print("PASS: Gemini key storage, retrieval, deletion and isolation by provider and profile")


def isolated_session(helper):
    with TemporaryDirectory(prefix="cact-keyring-") as directory:
        home = Path(directory)
        (home / "isolated-test").touch()
        env = {"HOME": directory, "PATH": "/usr/bin:/bin", "LANG": "C.UTF-8"}
        for name in ("XDG_RUNTIME_DIR", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"):
            (home / name).mkdir(mode=0o700)
            env[name] = str(home / name)
        subprocess.run(["dbus-run-session", "--", "/bin/sh", "-ec", """
            printf '%s' 'synthetic-test-only' | gnome-keyring-daemon --unlock --foreground --components=secrets &
            daemon=$!
            trap 'kill "$daemon" 2>/dev/null || true; wait "$daemon" || true' EXIT
            gdbus wait --session --timeout=10 org.freedesktop.secrets
            /usr/bin/python3 -IB "$1" "$2" "$HOME"
        """, "cact-keyring-test", Path(__file__).resolve(), helper.resolve()],
                       env=env, check=True, timeout=90)


if __name__ == "__main__":
    if len(sys.argv) == 2:
        isolated_session(Path(sys.argv[1]))
    else:
        exercise(Path(sys.argv[1]), Path(sys.argv[2]))
