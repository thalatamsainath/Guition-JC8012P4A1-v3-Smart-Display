#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0
# Copy the companion into Home Assistant OS as a local add-on ("app" in newer releases).
# The folder is /local_apps on current Home Assistant OS and /addons on older ones; whichever exists is used.
# Needs the Terminal & SSH add-on with your key. Usage: tools/deploy_ha_addon.sh HOST [SSH options...]
# Example: tools/deploy_ha_addon.sh 192.168.1.10 -i ~/.ssh/id_ed25519
set -euo pipefail

host="${1:?usage: $0 HOST [ssh options]}"
shift
user="${HA_SSH_USER:-root}"
src="$(cd "$(dirname "$0")/../companion" && pwd)"

# Never ship the Docker .env (secrets live in the add-on's options) or local caches.
COPYFILE_DISABLE=1 tar --no-xattrs -C "$src" \
  --exclude='__pycache__' --exclude='.DS_Store' --exclude='.env' --exclude='tests' \
  -cf - . |
  ssh "$@" "$user@$host" "set -e; root=/local_apps; [ -d \$root ] || root=/addons; dest=\$root/guition_companion; mkdir -p \$dest && find \$dest -mindepth 1 -delete && tar xf - -C \$dest && echo \"Copied to \$dest\""

echo "In Home Assistant: Apps (Add-ons) store > Check for updates, then install or Rebuild Guition Companion."
