#!/usr/bin/env bash
# Testes da lógica pura do app (sem PS5): rodam no Mac/Linux com clang.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
OUT="$(mktemp -d)"
trap 'rm -rf "$OUT"' EXIT
APP="$ROOT/src/app"

run() {
  local name=$1; shift
  echo "== $name"
  clang -Wall -Werror -I "$APP" -o "$OUT/$name" "$ROOT/tests/$name.c" "$@"
  "$OUT/$name"
}

run test_songinfo "$APP/songinfo.c"
run test_queue "$APP/queue.c" "$APP/songinfo.c"
run test_library "$APP/library.c" "$APP/songinfo.c"
run test_config "$APP/config.c" "$APP/i18n.c"
run test_jbuf "$APP/jbuf.c"
run test_applause "$APP/applause.c"
run test_ticker -DTICKER_PURE_ONLY "$APP/ticker.c" "$APP/config.c" "$APP/i18n.c" -lm
run test_youtube -DYT_PURE_ONLY -I "$ROOT/vendor/yyjson" "$APP/youtube.c" "$APP/library.c" "$APP/songinfo.c" "$ROOT/vendor/yyjson/yyjson.c"
