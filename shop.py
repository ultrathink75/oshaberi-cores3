# SPDX-FileCopyrightText: 2026 ultrathink75
# SPDX-License-Identifier: Apache-2.0

# /// script
# requires-python = ">=3.11"
# ///
"""画面での同意が要る、お店のWi-Fiのまねをする。

使い方：
  uv run shop.py               60分ごとに同意が切れる
  uv run shop.py --minutes 3   3分ごとに同意が切れる
  uv run shop.py --email       メールアドレスを登録し、確認のメールのリンクを押す
                               方式のまね。リンクを押すまでの10分は、仮に使える
  uv run shop.py --email --trial 2   仮に使える時間を2分にする

自宅のWi-Fiにつないだパソコンで動かし、画面に出る番地を settings.toml の
trial_dns に書いて、本体に反映する。終わるときは Ctrl+C を押す。
手順は docs/usage.md の「お店に行く前に、家で試す」にある。
"""

import argparse
import socket
import struct
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

# インターネットが使えるかを確かめるページ。いつもこのパソコンが答える。
CHECK_NAMES = {"connectivitycheck.gstatic.com", "captive.apple.com"}
PAGE = """<!doctype html><html lang="ja"><meta charset="utf-8">
<meta name="viewport" content="width=device-width">
<title>見本のお店</title><body style="font:18px sans-serif;margin:2em">
<h1 style="font-size:24px">見本のお店のWi-Fi</h1>{}</body></html>"""
ASK = """<p>これは、おしゃべりCoreS3を試すための見本です。</p>
<form method="post" action="/agree"><button style="font-size:20px;padding:.6em 1.2em">
同意する</button></form>"""
DONE = "<p>同意しました。インターネットを使えます。</p>"
# メールでの確認の方式。
ASK_EMAIL = """<p>これは、おしゃべりCoreS3を試すための見本です。</p>
<form method="post" action="/agree"><p><label>メールアドレス<br>
<input type="email" name="email" required style="font-size:18px;width:100%"></label></p>
<button style="font-size:20px;padding:.6em 1.2em">登録する</button></form>"""
SENT = """<p>確認のメールを送りました。{minutes}分のうちに、メールのリンクを押すと、
登録が終わります。それまでは、仮にインターネットを使えます。</p>
<p>見本なので、メールは送りません。本体に「つながりました」と出たのを確かめてから、
メールのリンクの代わりに、次のリンクを押します。</p>
<p><a href="http://{own}/confirm">確認のメールのリンク</a></p>"""

agreed = {}  # 同意した相手の番地：同意が切れる時刻


def tell(text):
    print(time.strftime("%H:%M:%S"), text, flush=True)


def has_agreed(address):
    return agreed.get(address, 0) > time.monotonic()


def read_name(query):
    """名前を調べる通信（DNS）から、名前、種類、質問の終わりの位置を取り出す。"""
    parts, at = [], 12
    while length := query[at]:
        parts.append(query[at + 1 : at + 1 + length].decode("ascii", "replace"))
        at += 1 + length
    return ".".join(parts).lower(), struct.unpack_from(">H", query, at + 1)[0], at + 5


def answer(query, end, kind, own):
    """どの名前にも、このパソコンの番地を答える。IPv4の番地のほかは、ないと答える。"""
    count = 1 if kind == 1 else 0
    reply = query[:2] + struct.pack(">HHHHH", 0x8180, 1, count, 0, 0) + query[12:end]
    if count:
        reply += struct.pack(">HHHIH", 0xC00C, 1, 1, 0, 4) + socket.inet_aton(own)
    return reply


def serve_names(server, own, upstream):
    def reply(query, sender):
        try:
            name, kind, end = read_name(query)
            if has_agreed(sender[0]) and name not in CHECK_NAMES:
                with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as real:
                    real.settimeout(3)
                    real.sendto(query, (upstream, 53))
                    data = real.recv(4096)
            else:
                data = answer(query, end, kind, own)
            server.sendto(data, sender)
        except (OSError, IndexError, struct.error):
            pass  # 返事がなければ、相手がもう一度たずねる

    while True:
        try:
            query, sender = server.recvfrom(4096)
        except ConnectionError:  # Windowsでは、前の返事が届かなかったときに起きる
            continue
        threading.Thread(target=reply, args=(query, sender), daemon=True).start()


class Page(BaseHTTPRequestHandler):
    own = ""
    seconds = 0
    trial = 0  # メールでの確認の方式なら、仮に使える秒数

    def send(self, status, body="", **headers):
        data = body.encode()
        self.send_response(status)
        for name, value in headers.items():
            self.send_header(name, value)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        if status != 204:
            self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        host = (self.headers.get("Host") or "").split(":")[0]
        address = self.client_address[0]
        if self.trial and host == self.own and self.path == "/confirm":
            if has_agreed(address):  # 仮に使える間だけ、リンクが届く
                agreed[address] = time.monotonic() + self.seconds
                tell(f"確認のリンクが押されました（{self.seconds // 60}分で切れます）。")
                self.send(200, PAGE.format(DONE))
            else:
                self.send(200, PAGE.format(ASK_EMAIL))
        elif has_agreed(address):
            if self.path == "/generate_204":
                self.send(204)
            elif host == "captive.apple.com":
                self.send(200, "<HTML><HEAD><TITLE>Success</TITLE></HEAD>"
                               "<BODY>Success</BODY></HTML>")
            else:
                self.send(200, PAGE.format(DONE))
        elif host == self.own:
            tell("同意の画面を開きました。")
            self.send(200, PAGE.format(ASK_EMAIL if self.trial else ASK))
        else:
            self.send(302, Location=f"http://{self.own}/")

    def do_POST(self):
        self.rfile.read(int(self.headers.get("Content-Length") or 0))  # 中身は使わない
        if self.trial:
            agreed[self.client_address[0]] = time.monotonic() + self.trial
            tell(f"メールアドレスが登録されました。{self.trial // 60}分だけ、仮に使えます。")
            self.send(200, PAGE.format(SENT.format(minutes=self.trial // 60, own=self.own)))
        else:
            agreed[self.client_address[0]] = time.monotonic() + self.seconds
            tell(f"同意しました（{self.seconds // 60}分で切れます）。")
            self.send(200, PAGE.format(DONE))

    def log_message(self, *args):
        pass


def open_port(own, start):
    """このパソコンの番地だけで開く。macOSでは許されないので、そのときは全部で開く。"""
    try:
        return start(own)
    except PermissionError:
        return start("")


def bind_names(address):
    server = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    server.bind((address, 53))
    return server


def main():
    for stream in (sys.stdout, sys.stderr):  # Git Bashで日本語が化けないようにする
        stream.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(usage=__doc__)
    parser.add_argument("--minutes", type=int, default=60)
    parser.add_argument("--email", action="store_true")  # メールでの確認の方式にする
    parser.add_argument("--trial", type=int, default=10)  # 仮に使える分数
    parser.add_argument("--dns", default="8.8.8.8")  # 同意のあとに、名前を調べる相手
    parser.add_argument("--address")  # このパソコンの番地。ふだんは自動で調べる
    args = parser.parse_args()

    own = args.address
    if not own:
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
            probe.connect((args.dns, 53))  # 何も送らずに、使う番地だけを調べる
            own = probe.getsockname()[0]
    Page.own, Page.seconds = own, args.minutes * 60
    Page.trial = args.trial * 60 if args.email else 0
    try:
        names = open_port(own, bind_names)
        pages = open_port(own, lambda at: ThreadingHTTPServer((at, 80), Page))
    except OSError as error:
        sys.exit(f"\n始められませんでした（{error}）。\n"
                 "ほかのソフトが、同じ番号のポート（53か80）を使っているのかもしれません。\n"
                 "MacとLinuxでは、管理者の権限が要ることもあります。")
    threading.Thread(target=serve_names, args=(names, own, args.dns), daemon=True).start()
    print("見本のお店のWi-Fiを始めました。settings.toml に、次の行を書いてください。\n\n"
          f"  trial_dns = '{own}'\n\n"
          "書いたら uv run write.py settings で本体に反映します。\n"
          "終わるときは Ctrl+C を押します。", flush=True)
    try:
        pages.serve_forever()
    except KeyboardInterrupt:
        print("\n終わりました。試し終わったら、trial_dns の行を消して、"
              "もう一度 uv run write.py settings を実行してください。")


if __name__ == "__main__":
    main()
