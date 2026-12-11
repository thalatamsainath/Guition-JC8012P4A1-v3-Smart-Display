#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Sainath Thalatam
# SPDX-License-Identifier: Apache-2.0
# One version number for the panel firmware and the companion add-on. VERSION (repo root) is the source;
# this script copies it into every place that carries it.
#
#   tools/version.sh            check that everything matches VERSION (exit 1 if not)
#   tools/version.sh set X.Y.Z  write a new version everywhere
#
# Format: X.Y.Z on main (releases), X.Y.Z-betaN on any other branch.
set -euo pipefail
root="$(cd "$(dirname "$0")/.." && pwd)"
cd "$root"

panel_file=esphome/guition-hub.yaml
addon_file=companion/config.yaml
app_file=companion/app/version.py

cleanup() { rm -f "$panel_file.bak" "$addon_file.bak"; }
trap cleanup EXIT

usage() {
  echo "Usage: $0 [set X.Y.Z[-betaN]]" >&2
  exit 2
}

valid() { [[ "$1" =~ ^[0-9]+\.[0-9]+\.[0-9]+(-beta[0-9]+)?$ ]]; }

write_all() {
  local v="$1"
  printf '%s\n' "$v" > VERSION
  sed -i.bak -E "s/^(  app_version: )\"[^\"]*\"/\1\"$v\"/" "$panel_file"
  sed -i.bak -E "s/^version: \"[^\"]*\"/version: \"$v\"/" "$addon_file"
  printf '# SPDX-FileCopyrightText: 2026 Sainath Thalatam\n# SPDX-License-Identifier: Apache-2.0\n\n# Written by tools/version.sh from VERSION; do not edit by hand.\n__version__ = "%s"\n' "$v" > "$app_file"
}

case "${1:-}" in
  "")
    [ $# -eq 0 ] || usage
    ;;
  set)
    [ $# -eq 2 ] || usage
    v="$2"
    valid "$v" || { echo "Not X.Y.Z or X.Y.Z-betaN: $v" >&2; exit 2; }
    write_all "$v"
    echo "Version set to $v"
    ;;
  *)
    usage
    ;;
esac

v="$(tr -d '[:space:]' < VERSION)"
valid "$v" || { echo "VERSION is not X.Y.Z or X.Y.Z-betaN: $v" >&2; exit 1; }
panel="$(sed -nE 's/^  app_version: "([^"]*)".*/\1/p' "$panel_file")"
addon="$(sed -nE 's/^version: "([^"]*)".*/\1/p' "$addon_file")"
app="$(sed -nE 's/^__version__ = "([^"]*)".*/\1/p' "$app_file" 2>/dev/null || true)"
bad=0
for pair in "panel:$panel" "add-on:$addon" "companion app:$app"; do
  [[ "${pair#*:}" == "$v" ]] || { echo "Mismatch: ${pair%%:*} has '${pair#*:}', VERSION is '$v'" >&2; bad=1; }
done
branch="$(git rev-parse --abbrev-ref HEAD 2>/dev/null || echo "")"
if [[ "$branch" == "main" && "$v" == *-beta* ]]; then echo "Warning: beta version $v on main" >&2; fi
if [[ -n "$branch" && "$branch" != "main" && "$branch" != "HEAD" && "$v" != *-beta* ]]; then
  echo "Warning: release version $v on branch $branch (branches use X.Y.Z-betaN)" >&2
fi
[[ $bad -eq 0 ]] && echo "Version $v (panel, add-on and companion match)"
exit $bad
