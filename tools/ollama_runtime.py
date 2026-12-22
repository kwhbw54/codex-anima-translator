"""Start a named local CACT Ollama container if necessary and report its published port."""

import argparse
import json
import re
import subprocess


def _docker(*arguments):
    try:
        return subprocess.check_output(
            ["docker", "--host", "unix:///var/run/docker.sock", "container", *arguments],
            stderr=subprocess.DEVNULL, text=True, timeout=15,
        ).strip()
    except (OSError, subprocess.SubprocessError) as error:
        raise RuntimeError("ローカルのOllamaコンテナを確認または起動できませんでした。") from error


def _port(bindings, *, allow_dynamic=False):
    if not isinstance(bindings, dict) or set(bindings) != {"11434/tcp"}:
        raise RuntimeError("Ollamaの11434/tcpだけを公開してください。")
    entries = bindings["11434/tcp"]
    if (not isinstance(entries, list) or len(entries) != 1 or not isinstance(entries[0], dict)
            or entries[0].get("HostIp") != "127.0.0.1"):
        raise RuntimeError("Ollamaのポートを127.0.0.1の単一ポートに限定してください。")
    value = entries[0].get("HostPort")
    if allow_dynamic and value == "":
        return None
    if not isinstance(value, str) or not re.fullmatch(r"[1-9][0-9]{0,4}", value) or int(value) > 65535:
        raise RuntimeError("Ollamaのポート番号を確認できませんでした。")
    return int(value)


def ensure_ollama_port(name):
    if not re.fullmatch(r"cact-[A-Za-z0-9][A-Za-z0-9_.-]*", name):
        raise RuntimeError("CACT用の既存コンテナ名を指定してください。")
    fields = ('{{.Id}}\t{{.Name}}\t{{.Path}}\t{{json .Args}}\t{{.State.Running}}\t'
              '{{json .HostConfig.PortBindings}}')
    try:
        identifier, actual, path, args, running, config = _docker(
            "inspect", "--format", fields, name).split("\t")
        if (not re.fullmatch(r"[0-9a-f]{64}", identifier) or actual != "/" + name
                or path.rsplit("/", 1)[-1] != "ollama" or json.loads(args) != ["serve"]
                or running not in ("true", "false")):
            raise RuntimeError("指定されたコンテナはOllamaサーバーではありません。")
        fixed = _port(json.loads(config), allow_dynamic=True)
        if running == "false":
            _docker("start", identifier)
        # Docker assigns a new dynamic port on start. Never use a previous port from the profile.
        state, ports = _docker("inspect", "--format", "{{.State.Running}}\t{{json .NetworkSettings.Ports}}",
                               identifier).split("\t")
        port = _port(json.loads(ports))
        if state != "true" or (fixed is not None and fixed != port):
            raise RuntimeError("起動後のOllamaのポートを確認できませんでした。")
        return port
    except (ValueError, RecursionError) as error:
        raise RuntimeError("Dockerのポート設定を読み取れませんでした。") from error


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("container")
    try:
        print(ensure_ollama_port(parser.parse_args().container))
    except RuntimeError as error:
        parser.error(str(error))
