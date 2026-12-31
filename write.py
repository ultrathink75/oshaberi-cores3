# SPDX-FileCopyrightText: 2026 ultrathink75
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.11"
# dependencies = ["esptool==5.7.0"]
# ///
"""M5Stack CoreS3 LITE に、アプリと設定を書き込む。

使い方：
  uv run write.py            アプリと設定を書き込む
  uv run write.py app        アプリだけを新しくする（設定はそのまま）
  uv run write.py settings   設定だけを書き直す（数秒で終わる）
  uv run write.py backup     今の中身を backup.bin に保存する
  uv run write.py restore    backup.bin の中身に戻す
  uv run write.py log        本体の動きを記録して、ファイルに保存する

書き込む前に、bash build.sh でアプリをビルドし、settings.toml を作っておく。
本体が見つからないときは、最後に --port COM5 のようにポートを付ける。
"""

import argparse
import json
import platform
import re
import struct
import sys
import time
import tomllib
import zlib
from datetime import datetime
from pathlib import Path

import serial
from esp_pylib.logger import EspLogBase
from esp_pylib.serial_reset import hard_reset
from esptool.cmds import (attach_flash, detect_chip, detect_flash_size,
                          read_flash, reset_chip, run_stub, write_flash)
from esptool.logger import log
from serial.tools import list_ports

HERE = Path(__file__).resolve().parent
BACKUP = HERE / "backup.bin"
FLASH_BYTES = 16 * 1024 * 1024
SETTINGS_ADDRESS = 0x810000
MARK = b"LVJA"  # 設定の先頭に付ける目印
FIRMWARE = {  # 書き込む場所：ファイル
    0x0: "bootloader.bin",
    0x8000: "partition-table.bin",
    0x10000: "app.bin",
}
HIDDEN = [  # 本体の記録で伏せるもの：Wi-Fiの名前と、機器の番号（MACアドレス）
    (re.compile(r'(Joining ").*(")'), r"\1…\2"),
    (re.compile(r"(connected with ).*(, aid = )"), r"\1…\2"),
    (re.compile(r"\b(?:[0-9a-f]{2}:){5}[0-9a-f]{2}\b", re.IGNORECASE), "…"),
]


def stop(message):
    sys.exit("\n" + message)


class Progress(EspLogBase):
    """esptoolの英語の表示を write.log に残し、画面には進み具合だけを出す。"""

    title = ""

    def __init__(self):
        self.file = open(HERE / "write.log", "w", encoding="utf-8")

    def print(self, *args, **kwargs):
        print(*args, end=kwargs.get("end", "\n"), file=self.file, flush=True)

    err = warn = note = hint = debug = lambda self, *args, **kwargs: self.print(*args)

    def set_verbosity(self, mode):
        pass

    def progress_bar(self, done, total, prefix="", suffix="", bar_length=30):
        percent = 100 * done // max(total, 1)
        print(f"\r{self.title}… {percent:3d}%", end="", flush=True)


def read_firmware():
    """build.sh で作ったファイルを読む。"""
    try:
        return [(at, (HERE / "firmware" / name).read_bytes()) for at, name in FIRMWARE.items()]
    except FileNotFoundError:
        stop("firmware フォルダに、書き込むファイルがありません。\n"
             "先に bash build.sh を実行してください（README.md の「ビルドする」）。")


def read_settings():
    """settings.toml を確かめて、本体に書き込む形にする。"""
    try:
        text = (HERE / "settings.toml").read_text(encoding="utf-8-sig")
        s = tomllib.loads(text)
    except FileNotFoundError:
        stop("settings.toml がありません。\n"
             "settings.example.toml を settings.toml という名前で写し、APIキーを書いてください。")
    except tomllib.TOMLDecodeError as error:
        line = re.search(r"line (\d+)", str(error))
        stop(f"settings.toml の{line[1] + '行目の' if line else ''}書き方に誤りがあります。\n"
             "文字の値は、前後を ' で囲んでください。")

    def check(name, kind, ok, hint, default=None):
        value = s.get(name, default)
        if type(value) is not kind or not ok(value):
            stop(f"settings.toml の {name} を直してください。{hint}")
        return value

    def size(value):
        return len(value.encode())

    def is_address(value):
        return re.fullmatch(r"(\d{1,3})(\.\d{1,3}){3}", value, re.ASCII) and all(
            int(part) < 256 for part in value.split("."))

    data = {
        "wifi_name": check("wifi_name", str, lambda v: size(v) <= 32 and "ここに" not in v,
                           "Wi-Fiの名前を入れます。本体の画面で選ぶなら '' にします。"),
        "wifi_password": check("wifi_password", str,
                               lambda v: v.isascii() and (not v or 8 <= len(v) <= 64),
                               "Wi-Fiのパスワード（8文字以上）を入れます。パスワードなしなら '' にします。"),
        "openai_api_key": check("openai_api_key", str,
                                lambda v: v.startswith("sk-") and v.isascii()
                                and v.isprintable() and " " not in v and len(v) <= 256,
                                "sk- で始まるAPIキーを、空白を入れずに入れます。"),
        "voice": check("voice", str, lambda v: 1 <= size(v) <= 63, "'harema' のように、声の名前を入れます。", "harema"),
        # mirror の行がなければ、true とみなす。
        "mirror": check("mirror", bool, lambda v: True, "true か false を入れます。", True),
        "style": check("style", str, lambda v: size(v) <= 1000, "全角で約330文字までにします。"),
    }
    # 音量は本体の画面で変える。volume の行があれば、はじめの値として渡す。
    if "volume" in s:
        data["volume"] = check("volume", int, lambda v: 0 <= v <= 100, "0〜100の数を入れます。")
    # お店のWi-Fiのまねを試すとき（shop.py）だけ書く。
    if s.get("trial_dns"):
        data["trial_dns"] = check("trial_dns", str, is_address,
                                  "shop.py の画面に出た番地を入れます。使わないなら、行ごと消します。")
    if not data["wifi_name"]:
        data["wifi_password"] = ""
    body = json.dumps(data, ensure_ascii=False).encode()
    return (MARK + struct.pack("<II", len(body), zlib.crc32(body)) + body).ljust(4096, b"\xff")


def find_port():
    ports = [p.device for p in list_ports.comports() if p.vid == 0x303A]
    if not ports:
        stop("CoreS3 LITEが見つかりません。\n"
             "・データ通信ができるUSBケーブルで、パソコンにつないでください。\n"
             "・それでも出ないときは、本体の下のリセットボタンを約3秒押し、\n"
             "  緑のランプが点いたら離して、もう一度実行してください。")
    if len(ports) > 1:
        stop("書き込める機器が複数あります：" + "、".join(ports) + "\n"
             f"CoreS3 LITEだけをつなぐか、--port {ports[0]} のように選んでください。")
    return ports[0]


def connect(port):
    print(f"{port} につないでいます…", flush=True)
    esp = detect_chip(port)
    if esp.CHIP_NAME != "ESP32-S3":
        stop(f"これはCoreS3 LITEではありません（{esp.CHIP_NAME}）。何も書き込んでいません。")
    esp = run_stub(esp)
    attach_flash(esp)
    if detect_flash_size(esp) != "16MB":
        stop("これはCoreS3 LITEではありません（容量が16MBではない）。何も書き込んでいません。")
    return esp


def open_port(port, restart=False):
    """本体の記録を読むために、ポートを開く。"""
    usb = serial.serial_for_url(port, do_not_open=True, timeout=0.3)
    if sys.platform == "win32":  # 開いただけで、本体が再起動しないようにする
        usb.rts = usb.dtr = False
    usb.open()
    try:
        usb.rts = False  # RTSから先に下げる。逆にすると、本体が再起動する
        usb.dtr = False
        if restart:
            hard_reset(usb, hold_delay=0.2)
    except OSError:
        pass  # 接続が切れていれば、記録を読むときに分かる
    return usb


def record(port):
    """本体を再起動し、出てくる記録を、時刻を付けてファイルに残す。Ctrl+Cで終わる。"""
    try:
        usb = open_port(port, restart=True)
    except OSError:
        stop(f"{port} を開けませんでした。\n"
             "シリアルモニターなど、本体を使っているソフトを閉じて、もう一度実行してください。")

    path = HERE / f"log-{datetime.now():%Y%m%d-%H%M%S}.txt"
    print(f"本体を再起動しました。{path.name} に記録します。\n"
          "うまくいかなかった操作を、もう一度してください。終わるときは Ctrl+C を押します。")
    count = 0
    asked = False
    rest = b""
    started = time.monotonic()
    with open(path, "w", encoding="utf-8") as file:

        def save(text):
            print(f"{datetime.now():%H:%M:%S.%f}"[:-3], text, file=file, flush=True)

        def tell(text):
            save("★ " + text)
            print(f"\n{datetime.now():%H:%M:%S} {text}", flush=True)

        def keep(line):
            text = line.decode("utf-8", "replace").rstrip()
            for pattern, shown in HIDDEN:
                text = pattern.sub(shown, text)
            if text.startswith("rst:0x") and time.monotonic() - started > 5:
                tell("本体が再起動しました。")
            save(text)

        save(f"★ {datetime.now():%Y-%m-%d} {platform.platform()} {port}")
        try:
            while True:
                try:
                    rest += usb.read(usb.in_waiting or 1)
                except OSError:  # リセットボタンを押したときや、ケーブルが抜けたとき
                    if rest:
                        keep(rest)
                        rest = b""
                    tell("接続が切れました。つながるのを待っています。")
                    usb.close()
                    while not usb.is_open:
                        time.sleep(0.1)
                        try:
                            usb = open_port(port)
                        except OSError:
                            pass
                    tell("つながりました。")
                *lines, rest = rest.split(b"\n")
                for line in lines:
                    keep(line)
                if lines:
                    count += len(lines)
                    print(f"\r記録しています… {count}行", end="", flush=True)
                elif not count and not asked and time.monotonic() - started > 8:
                    asked = True
                    tell("何も届きません。本体の下のリセットボタンを、1回押してください。")
        except KeyboardInterrupt:
            if rest:
                keep(rest)
            usb.close()
    print(f"\n終わりました。{path.name} に保存しました。")


def main():
    for stream in (sys.stdout, sys.stderr):  # Git Bashで日本語が化けないようにする
        stream.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.error = lambda message: stop("実行のしかたが違います。\n\n" + __doc__.strip())
    parser.add_argument("action", nargs="?", default="all",
                        choices=["all", "app", "settings", "backup", "restore", "log"])
    parser.add_argument("--port")
    args = parser.parse_args()

    if args.action == "log":
        return record(args.port or find_port())

    # つなぐ前に、書き込む中身をそろえて確かめる。
    data = []
    if args.action in ("all", "settings"):
        data = [(SETTINGS_ADDRESS, read_settings())]
    if args.action in ("all", "app"):
        data = read_firmware() + data
    if args.action == "backup" and BACKUP.exists():
        stop("backup.bin がもうあります。取り直すなら、先に別の名前に変えてください。")
    if args.action == "restore":
        if not BACKUP.exists() or BACKUP.stat().st_size != FLASH_BYTES:
            stop("backup.bin がないか、大きさが違います。何も書き込んでいません。")
        data = [(0, BACKUP.read_bytes())]

    progress = Progress()
    log.set_logger(progress)
    port = args.port or find_port()
    try:
        esp = connect(port)
        if args.action == "backup":
            if read_flash(esp, SETTINGS_ADDRESS, 4, no_progress=True) == MARK:
                reset_chip(esp)
                stop("このアプリがもう書き込まれているので、買ったときの中身は残っていません。\n"
                     "買ったときの中身に戻す方法は、docs/usage.md の「困ったとき」にあります。")
            progress.title = "保存しています（数分かかります）"
            content = read_flash(esp, 0, FLASH_BYTES)
            BACKUP.write_bytes(content)
        else:
            progress.title = "書き込んでいます"
            write_flash(esp, data, force=args.action == "restore")
        reset_chip(esp)
    except (Exception, KeyboardInterrupt) as error:
        progress.print(repr(error))
        stop("うまくいきませんでした。\n"
             "・シリアルモニターなど、本体を使っているソフトを閉じてください。\n"
             "・本体の下のリセットボタンを約3秒押し、緑のランプが点いたら離して、\n"
             "  もう一度実行してください。\n"
             "くわしい記録は write.log にあります。")
    print("\n終わりました。画面が変わらないときは、リセットボタンを1回押してください。")


if __name__ == "__main__":
    main()
