#!/usr/bin/env bash
# PlayKaraoke PS5 — build nativo FSELF (dist/PLKR00001/eboot.bin + PLKR00001.zip).
# Compila os objetos dentro da imagem Docker playkaraoke-ps5-sdk:pacbrew-v0.41.1
# e converte/assina o FSELF no host com ps5-native-tool.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
IMAGE="${PS5_SDK_IMAGE:-playkaraoke-ps5-sdk:pacbrew-v0.41.1}"
TOOL="$ROOT/build/host/ps5-native-tool"
NATIVE_DIR="$ROOT/ref/ProsperoTV/tooling/native"
APP_DIR="$ROOT/dist/PLKR00001"

echo "==> 1. Compilando objetos e llvm-pie.elf no Docker ($IMAGE)"
docker run --rm -v "$ROOT:/work" "$IMAGE" bash -euo pipefail -c '
cd /work
OUT=/work/build/native
rm -rf "$OUT"
mkdir -p "$OUT/obj" "$OUT/stubs"

"$PS5_PAYLOAD_SDK/bin/prospero-clang" -O2 -Wall -Werror \
  src/native/pk_helper.c -o "$OUT/pk_helper.elf" -lkernel_sys

PKGS=(sdl2 SDL2_gfx SDL2_ttf SDL2_image minizip libmicrohttpd libcurl libavformat libavcodec libswscale libswresample libavutil)
CFLAGS=($("$PS5_PAYLOAD_SDK/bin/prospero-pkg-config" --cflags "${PKGS[@]}"))
RAW_LIBS=($("$PS5_PAYLOAD_SDK/bin/prospero-pkg-config" --libs "${PKGS[@]}"))

LINK_LIBS=()
for tok in "${RAW_LIBS[@]}"; do
  case "$tok" in
    -D*|-pthread|-lpthread|-lSce*) continue ;;
    *) LINK_LIBS+=("$tok") ;;
  esac
done

CC_WRAP=(sh /work/ref/ProsperoTV/tooling/prospero-clang18)

"${CC_WRAP[@]}" -std=c++20 -O2 -Wall -Wextra -fno-exceptions -fno-rtti \
  -ffunction-sections -fdata-sections \
  -c ref/ProsperoTV/tooling/native/app_crt.cpp -o "$OUT/obj/app_crt.o"
"${CC_WRAP[@]}" -std=c++20 -O2 -Wall -Wextra -fno-exceptions -fno-rtti \
  -ffunction-sections -fdata-sections \
  -c ref/ProsperoTV/tooling/native/app_cpp_runtime.cpp -o "$OUT/obj/app_cpp_runtime.o"
"${CC_WRAP[@]}" -std=c11 -O2 -Wall -Wextra -ffunction-sections -fdata-sections \
  -DPK_HELPER_ELF="\"$OUT/pk_helper.elf\"" \
  -c src/native/compat.c -o "$OUT/obj/compat.o"

APP_SRCS=(
  src/app/main.c src/app/player.c src/app/cdg.c src/app/kzip.c src/app/osd.c src/app/pitch.c
  src/app/playback.c src/app/ui.c src/app/assets.c src/app/songinfo.c src/app/queue.c
  src/app/browser.c src/app/library.c src/app/queue_view.c src/app/server.c src/app/i18n.c
  src/app/config.c src/app/jbuf.c src/app/settings_view.c src/app/applause.c src/app/mixer.c
  src/app/ticker.c src/app/net_http.c src/app/youtube.c vendor/yyjson/yyjson.c vendor/qrcodegen/qrcodegen.c
)

APP_OBJS=()
for src in "${APP_SRCS[@]}"; do
  obj="$OUT/obj/${src//\//_}.o"
  "${CC_WRAP[@]}" -std=c11 -O2 -Wall -Werror -ffunction-sections -fdata-sections \
    -Ivendor/yyjson "${CFLAGS[@]}" -DASSET_DIR="\"/work/assets\"" -DWWW_DIR="\"/work/src/www\"" \
    -c "$src" -o "$obj"
  APP_OBJS+=("$obj")
done

STUBS=(
  libSceAudioOut.so libSceImeDialog.so libSceLibcInternal.so libSceNet.so
  libScePad.so libSceSysmodule.so libSceSystemService.so libSceUserService.so
  libSceVideoOut.so libkernel.so
)
STUB_PATHS=()
for s in "${STUBS[@]}"; do
  cp "$PS5_PAYLOAD_SDK/target/lib/$s" "$OUT/stubs/$s"
  STUB_PATHS+=("$PS5_PAYLOAD_SDK/target/lib/$s")
done

"$PS5_PAYLOAD_SDK/bin/prospero-lld" \
  -T ref/ProsperoTV/tooling/native/ps5-pie.ld \
  --eh-frame-hdr \
  --version-script ref/ProsperoTV/tooling/native/app-symbols.map \
  --wrap=fcntl \
  --exclude-libs=ALL \
  --gc-sections \
  -L "$PS5_PAYLOAD_SDK/target/user/homebrew/lib" \
  -L "$PS5_PAYLOAD_SDK/target/lib" \
  -e _start \
  -o "$OUT/llvm-pie.elf" \
  "$OUT/obj/app_crt.o" \
  "$OUT/obj/app_cpp_runtime.o" \
  "$OUT/obj/compat.o" \
  "${APP_OBJS[@]}" \
  --start-group "${LINK_LIBS[@]}" --end-group \
  --as-needed "${STUB_PATHS[@]}"

for sym in malloc calloc realloc free posix_memalign strdup strndup; do
  if llvm-readelf-18 --symbols --wide "$OUT/llvm-pie.elf" | grep -Eq "UND[[:space:]]+${sym}$"; then
    echo "ERROR: symbol remained unresolved: $sym" >&2
    exit 1
  fi
done
echo "OK: malloc/calloc/realloc/free/posix_memalign/strdup/strndup are all local!"
'

if [[ ! -x "$TOOL" ]]; then
  echo "==> 2. Compilando ps5-native-tool no host"
  mkdir -p "$(dirname "$TOOL")"
  clang++ -std=c++20 -O2 -Wall -Wextra -Werror \
    "$NATIVE_DIR/native_app_builder.cpp" "$NATIVE_DIR/self_container.cpp" \
    "$NATIVE_DIR/elf_object.cpp" "$NATIVE_DIR/sce_module_writer.cpp" \
    -lz -o "$TOOL"
fi

echo "==> 3. Gerando e assinando dist/PLKR00001/eboot.bin"
mkdir -p "$APP_DIR/sce_sys" "$APP_DIR/sce_module"
"$TOOL" link \
  --in "$ROOT/build/native/llvm-pie.elf" \
  --out "$ROOT/build/native/eboot.elf" \
  --stub-dir "$ROOT/build/native/stubs" \
  --module-sdk 0x02000009 \
  --companion-sdk 0x08050001 \
  --file-name eboot.elf

"$TOOL" self --sign \
  --in "$ROOT/build/native/eboot.elf" \
  --out "$APP_DIR/eboot.bin" \
  --magic 0x1D3D154F

"$TOOL" self --inspect --file "$APP_DIR/eboot.bin"

echo "==> 4. Atualizando artes da dashboard PS5 (icon0.png, pic0.dds, pic1.dds)"
cp "$ROOT/assets/icon0.png" "$APP_DIR/sce_sys/icon0.png"
cp "$ROOT/assets/dashboard/pic0.dds" "$APP_DIR/sce_sys/pic0.dds"
cp "$ROOT/assets/dashboard/pic0.dds" "$APP_DIR/sce_sys/pic1.dds"

echo "==> 5. Empacotando dist/PLKR00001.zip"
(cd "$ROOT/dist" && rm -f PLKR00001.zip && zip -rq PLKR00001.zip PLKR00001)
ls -lh "$APP_DIR/eboot.bin" "$APP_DIR/sce_sys/pic0.dds" "$APP_DIR/sce_sys/pic1.dds" "$ROOT/dist/PLKR00001.zip"
