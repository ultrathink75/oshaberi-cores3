#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 ultrathink75
# SPDX-License-Identifier: Apache-2.0
#
# アプリをビルドして、本体に書き込む3つのファイルを firmware フォルダに入れる。
# ESP-IDF 5.5.6 を有効にした、Linux、macOS、WindowsのWSLのターミナルで実行する。
#
#   bash build.sh
#
# OpenAIのサンプルと、ビルドの途中のファイルは ~/.cache/oshaberi-cores3 に置く。
# 別の場所にするときは、「WORK=場所 bash build.sh」のように実行する。
set -euo pipefail

SDK_URL=https://github.com/openai/openai-live-esp32
SDK_COMMIT=451481a016879d8263a62089fc7bbc002baef852
IDF_VERSION=v5.5.6

HERE=$(cd "$(dirname "$0")" && pwd)
WORK=${WORK:-$HOME/.cache/oshaberi-cores3}
SDK=$WORK/sdk
APP=$SDK/examples/oshaberi_cores3

stop() {
    printf '\n%s\n' "$1" >&2
    exit 1
}

case $(uname -s) in
MINGW* | MSYS*) stop "Git Bashでは動きません。WSLのターミナルで実行してください。" ;;
esac
command -v git >/dev/null || stop "gitが見つかりません。"
command -v idf.py >/dev/null || stop "ESP-IDFが有効になっていません。
ESP-IDFのフォルダの export.sh を読み込んでから、もう一度実行してください。
例： . ~/esp/esp-idf/export.sh"
FOUND=$(idf.py --version)
[[ $FOUND == *"$IDF_VERSION"* ]] || stop "ESP-IDF $IDF_VERSION が必要です（今は $FOUND）。"

echo "OpenAIのサンプルを用意しています…"
mkdir -p "$WORK"
[ -d "$SDK/.git" ] || git clone --quiet --no-checkout "$SDK_URL" "$SDK"
cd "$SDK"
# 前に取ってきたサンプルに、新しい版がまだなければ、取ってくる。
git cat-file -e "$SDK_COMMIT^{commit}" 2>/dev/null || git fetch --quiet origin
# 変更がもう入っていれば、何もしない。毎回入れ直すと、ビルドに時間がかかる。
if [ "$(git rev-parse HEAD)" != "$SDK_COMMIT" ] || ! git apply --reverse --check "$HERE/sdk.patch" 2>/dev/null; then
    git checkout --quiet --force "$SDK_COMMIT"
    git apply "$HERE/sdk.patch"
fi

# このアプリを、サンプルの1つとして入れる。前回のビルドの結果（build）は残す。
mkdir -p "$APP"
rm -rf "$APP/main" "$APP/esp_aec" "$APP/quirc" "$APP/sdkconfig"
cp -Rp "$HERE/app/." "$APP/"

# 通信の部品は、はじめの1回だけ用意する。
export LIVE_PEER_DEPS_DIR=$WORK/peer
READY=$LIVE_PEER_DEPS_DIR/ready-$SDK_COMMIT
if [ ! -f "$READY" ]; then
    echo "通信の部品を用意しています…"
    python -m pip install --quiet 'idf-component-manager==2.5.2'
    python tools/prepare_peer.py "$LIVE_PEER_DEPS_DIR"
    touch "$READY"
fi

echo "ビルドしています…"
idf.py -C "$APP" build

mkdir -p "$HERE/firmware"
cp "$APP/build/bootloader/bootloader.bin" \
    "$APP/build/partition_table/partition-table.bin" "$HERE/firmware/"
cp "$APP/build/oshaberi_cores3.bin" "$HERE/firmware/app.bin"
echo
echo "できました。書き込む3つのファイルは firmware フォルダにあります。"
