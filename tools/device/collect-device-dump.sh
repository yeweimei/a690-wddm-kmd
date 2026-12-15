#!/usr/bin/env bash
# Collect a read-only device backup from the MateBook test machine over SSH.
# Usage: tools/device/collect-device-dump.sh [ssh-alias] [remote-base-dir]
set -euo pipefail

ALIAS="${1:-matebook}"
REMOTE_BASE="${2:-C:/Users/huawei/a690-device-backup}"
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
LOCAL_DUMP="$REPO_ROOT/device-dump"
SCRIPT="$REPO_ROOT/tools/device/backup-device.ps1"

mkdir -p "$LOCAL_DUMP"

echo "[*] Uploading backup-device.ps1 to $ALIAS"
scp -o BatchMode=yes "$SCRIPT" "$ALIAS:backup-device.ps1" >/dev/null

echo "[*] Running backup on $ALIAS -> $REMOTE_BASE"
ssh -o BatchMode=yes "$ALIAS" \
  "powershell -NoProfile -ExecutionPolicy Bypass -File C:\\Users\\huawei\\backup-device.ps1 -OutputDir \"$REMOTE_BASE\"" \
  | tee "$LOCAL_DUMP/last-run.log"

LATEST="$(ssh -o BatchMode=yes "$ALIAS" \
  "powershell -NoProfile -Command \"(Get-ChildItem -Directory '$REMOTE_BASE' | Sort-Object Name | Select-Object -Last 1).Name\"" \
  | tr -d '\r\n')"

if [[ -z "$LATEST" ]]; then
  echo "[!] Could not determine remote backup directory" >&2
  exit 1
fi

echo "[*] Pulling $LATEST from $ALIAS into $LOCAL_DUMP/"
ssh -o BatchMode=yes "$ALIAS" "tar -cf - -C \"C:/Users/huawei/a690-device-backup\" \"$LATEST\"" \
  | tar -xf - -C "$LOCAL_DUMP"

echo "[+] Backup pulled: $LOCAL_DUMP/$LATEST"
