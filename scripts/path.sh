#!/usr/bin/env bash
# Adds this repo to PATH in ~/.bashrc, once. Appended rather than prepended so
# nothing in the repo can shadow a system command; the path is shell-quoted.
set -euo pipefail

REPO_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
printf -v QUOTED_REPO '%q' "$REPO_DIR"
PATH_LINE="export PATH=\"\$PATH\":$QUOTED_REPO"

if grep -Fqx "$PATH_LINE" "$HOME/.bashrc" 2>/dev/null; then
  echo "[=] glitch is already on your PATH in ~/.bashrc"
else
  printf '%s\n' "$PATH_LINE" >> "$HOME/.bashrc"
  echo "[+] Added glitch to your PATH in ~/.bashrc"
fi
echo "Run: source ~/.bashrc"
