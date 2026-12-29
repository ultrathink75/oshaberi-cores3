#!/bin/sh
# SPDX-FileCopyrightText: 2026 ultrathink75
# SPDX-License-Identifier: Apache-2.0
#
# 字幕のフォント（../app/main/noto_sans_jp.c）を作り直す。
# Noto Sans JP Medium から、JIS X 0208 の字、仮名、英数字など7,176字を取り出し、
# 22pxのLVGL用のフォントに変える。curl、python3、npx が必要。
#
#   sh make_font.sh           フォントをダウンロードして作る
#   sh make_font.sh 手元の.otf  ダウンロードせずに、手元のファイルから作る
set -eu
SIZE=22

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
OUT="$HERE/../app/main/noto_sans_jp.c"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

COMMIT=f8d157532fbfaeda587e826d4cd5b21a49186f7c
SHA256=f396a3b57256e4515be9cb41f7aac54766d654890082a9f1b5c2451b5c093d8a
if [ $# -ge 1 ]; then
    cp "$1" "$TMP/noto.otf"
else
    curl -fsSL -o "$TMP/noto.otf" \
        "https://github.com/notofonts/noto-cjk/raw/$COMMIT/Sans/SubsetOTF/JP/NotoSansJP-Medium.otf"
fi
if command -v sha256sum >/dev/null 2>&1; then
    echo "$SHA256  $TMP/noto.otf" | sha256sum -c - >/dev/null
else
    echo "$SHA256  $TMP/noto.otf" | shasum -a 256 -c - >/dev/null
fi

CODEPOINTS=$(python3 - <<'PY'
requested = set(range(0x3000, 0x3100)) | set(range(0x31F0, 0x3200)) | set(range(0xFF00, 0xFFF0))
for hi in range(0xA1, 0xFF):  # JIS X 0208 の全部の字
    for lo in range(0xA1, 0xFF):
        try:
            char = bytes([hi, lo]).decode("euc_jp")
        except UnicodeDecodeError:
            continue
        if len(char) == 1:
            requested.add(ord(char))
missing = {  # フォントにない字
    0x2252, 0x3040, 0x3097, 0x3098, 0xFF00, 0xFFA0, 0xFFBF, 0xFFC0,
    0xFFC1, 0xFFC8, 0xFFC9, 0xFFD0, 0xFFD1, 0xFFD8, 0xFFD9, 0xFFDD,
    0xFFDE, 0xFFDF, 0xFFE7, 0xFFEF,
}
print(",".join(hex(c) for c in sorted(requested - missing)))
PY
)

cd "$TMP"
npx -y lv_font_conv@1.5.3 --font noto.otf --size "$SIZE" --bpp 4 --format lvgl \
    --lv-font-name noto_sans_jp --no-compress --no-kerning \
    -r "0x20-0x7E,0xA5,$CODEPOINTS" -o font.c
{
    cat <<'NOTE'
/*
 * Noto Sans JP Medium 2.004 (https://github.com/notofonts/noto-cjk) の一部を、
 * make_font.sh で LVGL 用に変換したもの。
 * © 2014-2021 Adobe (http://www.adobe.com/).
 * SIL Open Font License 1.1（licenses/NotoSansJP-OFL.txt）
 */
NOTE
    sed -e 's|#include "lvgl/lvgl.h"|#include "lvgl.h"|' font.c
} > "$OUT"
echo "作りました：$OUT"
