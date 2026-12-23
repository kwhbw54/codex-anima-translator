#!/usr/bin/env bash
set -euo pipefail
build=${1:-build/linux}
out=${2:-build/CACT-Linux-x86_64.tgz}
[[ $(uname -m) == x86_64 && $(uname -s) == Linux ]] || exit 1
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
cmake --install "$build" --component LinuxApp --strip --prefix "$stage/CACT"
test -x "$stage/CACT/cact-overlay"
tar --sort=name --owner=0 --group=0 --numeric-owner -C "$stage" -czf "$out" CACT
