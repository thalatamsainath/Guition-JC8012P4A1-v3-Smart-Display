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

# Never ship local env files, tests, or Python caches into the add-on bundle.
target="$host"
[[ "$target" == *@* ]] || target="$user@$host"

COPYFILE_DISABLE=1 tar --no-xattrs -C "$src" \
  --exclude='__pycache__' --exclude='*.pyc' --exclude='.DS_Store' \
  --exclude='.env' --exclude='.env.*' --exclude='.pytest_cache' --exclude='.venv' --exclude='tests' \
  -cf - . |
  ssh "$@" "$target" 'set -e
    if [ -d /local_apps ]; then root=/local_apps
    elif [ -d /addons ]; then root=/addons
    else echo "Neither /local_apps nor /addons exists on target host" >&2; exit 1
    fi
    dest="$root/guition_companion"
    rm -rf "$dest.new" "$dest.old"
    mkdir -p "$dest.new"
    if ! tar xf - -C "$dest.new"; then
      rm -rf "$dest.new"
      exit 1
    fi
    [ ! -e "$dest" ] || mv "$dest" "$dest.old"
    mv "$dest.new" "$dest"
    rm -rf "$dest.old"
    echo "Copied to $dest"'

echo "In Home Assistant: Apps (Add-ons) store > Check for updates, then install or Rebuild Guition Companion."
