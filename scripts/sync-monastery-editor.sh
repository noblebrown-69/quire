#!/usr/bin/env bash
# Keep Quire's copy of the shared Monastery editor core in sync.
#
# The shared files are vendored verbatim from Monastery, plus this fork's own
# hooks, which live in scripts/monastery-editor/patches/<file>.patch and are
# fenced in the source with FORK:<name> markers.
#
#   scripts/sync-monastery-editor.sh --check            verify files == upstream@UPSTREAM + patches, markers present (default)
#   scripts/sync-monastery-editor.sh --sync [REV]       pull Monastery REV (default: main), re-apply patches, check markers
#   scripts/sync-monastery-editor.sh --record           regenerate patches from the current files vs upstream@UPSTREAM
#
# MONASTERY_DIR overrides the Monastery checkout (default: ../Monastery).
set -euo pipefail
ROOT="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
META="$ROOT/scripts/monastery-editor"
UP_DIR="${MONASTERY_DIR:-$ROOT/../Monastery}"
FILES=(editor.html MonasteryEditor.cpp MonasteryEditor.h DocumentIo.cpp DocumentIo.h Theme.cpp Theme.h)
MODE="${1:---check}"
[ -d "$UP_DIR/.git" ] || { echo "ERROR: Monastery checkout not found at $UP_DIR" >&2; exit 2; }
command -v patch >/dev/null || { echo "ERROR: patch(1) is required" >&2; exit 2; }
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

upstream_file() { git -C "$UP_DIR" show "$1:$2"; }

build_expected() {   # $1 = upstream rev, writes $TMP/out/<file>
  mkdir -p "$TMP/out"
  for f in "${FILES[@]}"; do
    upstream_file "$1" "$f" > "$TMP/out/$f"
    if [ -s "$META/patches/$f.patch" ]; then
      if ! patch --quiet --no-backup-if-mismatch -r "$TMP/$f.rej" "$TMP/out/$f" < "$META/patches/$f.patch"; then
        echo "CONFLICT: fork patch for $f does not apply to Monastery $1; see $TMP/$f.rej" >&2
        cat "$TMP/$f.rej" >&2 2>/dev/null || true
        return 1
      fi
    fi
  done
}

check_markers() {    # $1 = dir holding the files
  local bad=0 f m
  if grep -nE '^(<<<<<<<|=======$|>>>>>>>)' "${FILES[@]/#/$1/}" >/dev/null 2>&1; then
    echo "FAIL: merge-conflict markers present" >&2; bad=1
  fi
  while IFS=$'\t' read -r f m; do
    [ -z "${f:-}" ] || [ "${f:0:1}" = "#" ] && continue
    if ! grep -qF -- "$m" "$1/$f"; then echo "FAIL: marker missing in $f: $m" >&2; bad=1; fi
  done < "$META/markers.txt"
  return $bad
}

case "$MODE" in
  --check)
    REV="$(cat "$META/UPSTREAM")"
    build_expected "$REV"
    rc=0
    for f in "${FILES[@]}"; do
      cmp -s "$TMP/out/$f" "$ROOT/$f" || { echo "DRIFT: $f differs from Monastery $REV + fork patch (run --record if intended)"; rc=1; }
    done
    check_markers "$ROOT" || rc=1
    [ $rc -eq 0 ] && echo "ok: shared editor core matches Monastery ${REV:0:12} + fork patches; markers present"
    exit $rc ;;
  --sync)
    REV="$(git -C "$UP_DIR" rev-parse "${2:-main}")"
    build_expected "$REV"
    check_markers "$TMP/out"
    for f in "${FILES[@]}"; do
      cp "$TMP/out/$f" "$ROOT/.$f.sync.tmp" && mv -f "$ROOT/.$f.sync.tmp" "$ROOT/$f"
    done
    echo "$REV" > "$META/UPSTREAM"
    echo "synced shared editor core to Monastery ${REV:0:12}; rebuild and run tests/run-tests.sh" ;;
  --record)
    REV="$(cat "$META/UPSTREAM")"
    for f in "${FILES[@]}"; do
      upstream_file "$REV" "$f" > "$TMP/$f.up"
      diff -u --label "a/$f" --label "b/$f" "$TMP/$f.up" "$ROOT/$f" > "$META/patches/$f.patch" || true
      [ -s "$META/patches/$f.patch" ] || rm -f "$META/patches/$f.patch"
    done
    check_markers "$ROOT"
    echo "recorded fork patches against Monastery ${REV:0:12}" ;;
  *) echo "usage: $0 [--check|--sync [REV]|--record]" >&2; exit 2 ;;
esac
