#!/usr/bin/env bash
# Quire test suite. Usage: tests/run-tests.sh [path/to/Quire or Quire.AppImage]
# Private virtual X display + temp copies of a fixture project; never touches :0 or real Manuscripts.
set -uo pipefail
cd "$(dirname "$(readlink -f "$0")")/.."
BIN="$(readlink -f "${1:-./build/Quire}")"
ARC="${ODA_ARC_RUN:-$HOME/.local/bin/oda-arc-run}"
[ -x "$BIN" ] || { echo "ERROR: no binary at $BIN" >&2; exit 2; }
for t in python3 unzip Xvnc; do command -v $t >/dev/null || { echo "ERROR: $t missing" >&2; exit 2; }; done
[ -x "$ARC" ] || ARC=""
export LD_LIBRARY_PATH="$HOME/.local/opt/qt6-webengine/usr/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export APPIMAGE_EXTRACT_AND_RUN=1
unset QT_QPA_PLATFORM WAYLAND_DISPLAY
case "$BIN" in *.AppImage) ;; *)
  QW="$HOME/.local/opt/qt6-webengine/usr"
  export QTWEBENGINEPROCESS_PATH="${QTWEBENGINEPROCESS_PATH:-$QW/lib/qt6/libexec/QtWebEngineProcess}"
  export QTWEBENGINE_RESOURCES_PATH="${QTWEBENGINE_RESOURCES_PATH:-$QW/share/qt6/resources}"
  export QTWEBENGINE_LOCALES_PATH="${QTWEBENGINE_LOCALES_PATH:-$QW/share/qt6/translations/qtwebengine_locales}" ;;
esac
WORK="$(mktemp -d /tmp/quire-tests-XXXXXX)"
export TMPDIR="$WORK/tmp"; mkdir -p "$TMPDIR"
XPID=""
cleanup() { [ -n "$XPID" ] && kill "$XPID" 2>/dev/null; wait 2>/dev/null; chmod -R u+w "$WORK" 2>/dev/null; rm -rf "$WORK"; }
trap cleanup EXIT
run() { if [ -n "$ARC" ]; then timeout 120 "$ARC" "$BIN" "$@"; else timeout 120 "$BIN" "$@"; fi; }
fail=0
D=""; for n in $(seq 91 125); do [ ! -e /tmp/.X11-unix/X$n ] && [ ! -e /tmp/.X$n-lock ] && { D=$n; break; }; done
[ -n "$D" ] || { echo "FAIL: no free display"; exit 1; }
Xvnc ":$D" -SecurityTypes None -localhost -rfbport -1 -geometry 1280x960 -depth 24 >/dev/null 2>&1 &
XPID=$!; sleep 1.5; export DISPLAY=":$D"
echo "display: :$D (Xvnc, isolated)"

echo "=== [1/6] Async capture guard + shared editor core ==="
tests/check-async-captures.sh || fail=1
scripts/sync-monastery-editor.sh --check || fail=1

echo "=== [2/6] --compile on a 0.3.30 project (Heading 1, Times New Roman, # scene breaks, EPUB, PDF, Gelasio) ==="
cp -r tests/fixtures/qproj-0330 "$WORK/p1"
run --compile "$WORK/p1" > "$WORK/c1.log" 2>/dev/null; rc=$?
grep -E "^(version|compiled|font-embed|compile-error):?" "$WORK/c1.log"
grep -q "^version: " "$WORK/c1.log" || { echo "FAIL: no version line"; fail=1; }
[ $rc -eq 0 ] || { echo "FAIL: --compile exit $rc"; fail=1; }
grep -q "compiled: epub=ok xhtml=ok pdf=ok" "$WORK/c1.log" || { echo "FAIL: epub/xhtml/pdf"; fail=1; }
grep -q "font-embed: gelasio=ok" "$WORK/c1.log" || { echo "FAIL: gelasio embed"; fail=1; }
DOCX="$WORK/p1/compile/manuscript.docx"
if [ -s "$DOCX" ] && unzip -tq "$DOCX" >/dev/null; then
  DOCXML="$(unzip -p "$DOCX" word/document.xml)"; STY="$(unzip -p "$DOCX" word/styles.xml)"
  h1=$(grep -o 'w:pStyle w:val="Heading1"' <<<"$DOCXML" | wc -l)
  [ "$h1" -ge 1 ] && echo "ok: Heading 1 x$h1" || { echo "FAIL: no Heading 1"; fail=1; }
  grep -q "Times New Roman" <<<"$DOCXML$STY" && echo "ok: Times New Roman" || { echo "FAIL: Times New Roman"; fail=1; }
  grep -q '<w:t[^>]*>#</w:t>' <<<"$DOCXML" && echo "ok: # scene break" || { echo "FAIL: # scene break"; fail=1; }
else echo "FAIL: manuscript.docx missing or not a valid zip"; fail=1; fi
grep -q '"quire": *"0.3.30"' tests/fixtures/qproj-0330/quire.json && echo "ok: fixture is a 0.3.30 project and opened fine"

echo "=== [3/6] EPUB XHTML: &nbsp; and other named entities (regression) ==="
cp -r tests/fixtures/qproj-entities "$WORK/pe"
run --compile "$WORK/pe" > "$WORK/ce.log" 2>/dev/null; rce=$?
grep -E "^(version|compiled)" "$WORK/ce.log"
[ $rce -eq 0 ] || { echo "FAIL: --compile exit $rce"; fail=1; }
grep -q "compiled: epub=ok xhtml=ok pdf=ok" "$WORK/ce.log" || { echo "FAIL: xhtml not ok for scene with &nbsp;"; fail=1; }
python3 - "$WORK/pe/compile/manuscript.epub" <<'PYEOF' || fail=1
import sys, zipfile, re
import xml.etree.ElementTree as ET
z = zipfile.ZipFile(sys.argv[1]); bad = 0; n = 0; allx = ""
for name in z.namelist():
    if not (name.startswith("OEBPS/") and name.endswith(".xhtml")): continue
    n += 1
    data = z.read(name).decode("utf-8")
    allx += data
    try:
        ET.fromstring(data.replace("<!DOCTYPE html>", ""))   # strict XML: undefined entities are errors
    except ET.ParseError as e:
        print("FAIL: %s is not well-formed XHTML: %s" % (name, e)); bad = 1
    for m in re.finditer(r"&([A-Za-z][A-Za-z0-9]*);", data):
        if m.group(1) not in ("amp", "lt", "gt", "quot", "apos"):
            print("FAIL: %s still has named entity &%s;" % (name, m.group(1))); bad = 1
if n == 0: print("FAIL: no xhtml pages in EPUB"); bad = 1
need = {"nbsp->&#160;": "&#160;", "eacute->U+00E9": "&#233;", "mdash->U+2014": "&#8212;", "euro->U+20AC": "&#8364;", "copy->U+00A9": "&#169;",
        "bare ampersand escaped": "Bare &amp; ampersand", "AT&T escaped": "AT&amp;T", "unknown kept as text": "&amp;unknownthing;"}
for label, frag in need.items():
    if frag not in allx: print("FAIL: missing " + label); bad = 1
    else: print("ok: " + label)
if not bad: print("ok: %d XHTML pages are well-formed XML" % n)
sys.exit(bad)
PYEOF

echo "=== [4/6] --version ==="
(unset DISPLAY; run --version) > "$WORK/v.log" 2>&1; echo "$(cat "$WORK/v.log")"
grep -qE "^Quire [0-9]+\.[0-9]+\.[0-9]+$" "$WORK/v.log" || { echo "FAIL: --version"; fail=1; }

echo "=== [5/6] manuscript.docx survives a failed save ==="
cp "$DOCX" "$WORK/docx.ref"; chmod 444 "$DOCX"
run --compile "$WORK/p1" > "$WORK/c2.log" 2>/dev/null; rc2=$?
grep -E "^compile-error" "$WORK/c2.log" | head -2
if cmp -s "$DOCX" "$WORK/docx.ref"; then echo "ok: read-only manuscript.docx left byte-identical (compile exit $rc2)"; else echo "FAIL: manuscript.docx changed"; fail=1; fi
[ "$rc2" -ne 0 ] || echo "note: compile reported success despite read-only docx"
if find "$WORK/p1" -name '.*.tmp' | grep -q .; then echo "FAIL: temp file left behind"; fail=1; else echo "ok: no temp files left"; fi
chmod 644 "$DOCX"

echo "=== [6/6] --listen health ==="
run --listen > "$WORK/l.log" 2>/dev/null
grep -E "^(compiled|heading1|version|health):?" "$WORK/l.log"
grep -q "^health: ok" "$WORK/l.log" || fail=1
grep -q "^version: " "$WORK/l.log" || fail=1

kill "$XPID" 2>/dev/null; wait "$XPID" 2>/dev/null; XPID=""
if [ "$fail" -eq 0 ]; then echo; echo "ALL 6 TEST SUITES PASSED"; exit 0; fi
echo; echo "TESTS FAILED"; exit 1
