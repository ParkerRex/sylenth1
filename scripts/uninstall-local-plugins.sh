#!/usr/bin/env bash
set -euo pipefail

usage() {
  printf 'usage: scripts/uninstall-local-plugins.sh [--dry-run | --help]\n'
  printf 'With no arguments, remove local Synthia and legacy Synth AU/VST3 bundles.\n'
}

dry_run=0
if [[ $# -gt 1 ]]; then
  usage >&2
  exit 2
elif [[ $# -eq 1 ]]; then
  case "$1" in
    --dry-run) dry_run=1 ;;
    -h|--help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
  esac
fi

remove_bundle() {
  local label="$1"
  local path="$2"

  if [[ ! -e "$path" ]]; then
    printf '%s not installed: %s\n' "$label" "$path"
    return
  fi

  if [[ "$dry_run" == "1" ]]; then
    printf 'would remove %s: %s\n' "$label" "$path"
    return
  fi

  rm -rf "$path"
  printf 'removed %s: %s\n' "$label" "$path"
}

remove_bundle "AU" "$HOME/Library/Audio/Plug-Ins/Components/Synthia.component"
remove_bundle "VST3" "$HOME/Library/Audio/Plug-Ins/VST3/Synthia.vst3"
remove_bundle "legacy AU" "$HOME/Library/Audio/Plug-Ins/Components/Synth.component"
remove_bundle "legacy VST3" "$HOME/Library/Audio/Plug-Ins/VST3/Synth.vst3"

if [[ "$dry_run" == "1" ]]; then
  printf 'dry run only; no files removed.\n'
else
  printf 'rescan plug-ins in Ableton after uninstalling.\n'
fi
