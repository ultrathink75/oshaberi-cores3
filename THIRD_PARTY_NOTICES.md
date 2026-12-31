# 使っている部品とライセンス

このリポジトリは [Apache License 2.0](LICENSE) で公開しています（Copyright 2026 ultrathink75）。下の部品は、それぞれのライセンスに従います。Apache License 2.0 に変わるわけではありません。

## このリポジトリに入っているもの

| 場所 | もとになったもの | ライセンス |
| --- | --- | --- |
| `sdk.patch`<br>`app/main` の `Audio.cpp`、`Camera.cpp`、`Video.cpp`、`VideoColor.hpp` と、ほかのファイルの一部<br>`app` のビルドの設定ファイル | [openai-live-esp32](https://github.com/openai/openai-live-esp32)（`4d7aacd`）<br>Copyright 2026 OpenAI | [Apache License 2.0](LICENSE)<br>[もとのNOTICE](licenses/openai-live-esp32-NOTICE.txt) |
| `sdk.patch` のうち、`packages/peer` への変更 | 上のサンプルが使っている [libpeer](https://github.com/sepfy/libpeer)<br>Copyright (c) 2021 sepfy | [MIT](licenses/libpeer-LICENSE.txt) |
| `app/main/noto_sans_jp.c` | [Noto Sans JP](https://github.com/notofonts/noto-cjk) Medium 2.004 の一部を、LVGL用に変換したもの<br>© 2014-2021 Adobe | [SIL Open Font License 1.1](licenses/NotoSansJP-OFL.txt) |
| `app/main/camera_icons.c` | [Font Awesome Free](https://fontawesome.com) 5.9.0 の2文字を、LVGL用に変換したもの<br>Copyright (c) 2022 Fonticons, Inc. | [SIL Open Font License 1.1](licenses/FontAwesome-LICENSE.txt) |
| `app/quirc` | [quirc](https://github.com/dlbeer/quirc)（`92ebeb5`）<br>Copyright (C) 2010-2012 Daniel Beer | [ISC](licenses/quirc-LICENSE.txt) |
| `app/esp_aec/esp-sr` | [esp-sr](https://github.com/espressif/esp-sr) 3.0.0（`5233ce7`）<br>Copyright (c) 2018 Espressif Systems (Shanghai) PTE LTD | [Espressif MIT](licenses/esp-sr-LICENSE.txt)<br>**Espressifの製品で使う場合に限ります** |
| `app/esp_aec/dl_fft` | [esp-dl](https://github.com/espressif/esp-dl) の dl_fft 0.8.1（`ffd9cbc`）<br>Copyright (c) 2021 Espressif Systems (Shanghai) Co., Ltd. | [MIT](licenses/dl_fft-LICENSE.txt) |

## ビルドや書き込みのときに取ってくるもの

このリポジトリには入っていません。`build.sh`、ESP-IDF、uvが、それぞれの配布元から取ってきます。正確な版は、[app/dependencies.lock](app/dependencies.lock) とOpenAIのサンプルに書かれています。

| 部品 | ライセンス |
| --- | --- |
| ESP-IDF 5.5.6 | Apache License 2.0 と、中の部品ごとのライセンス |
| openai-live-esp32 | Apache License 2.0。中の部品は[OpenAIの一覧](https://github.com/openai/openai-live-esp32/blob/main/THIRD_PARTY_NOTICES.md)に従う |
| Mbed TLS、libSRTP、usrsctp | Apache License 2.0、BSD-3-Clause、BSD-3-Clause |
| LVGL 9.6.0 | MIT。QRコードを作る部品（QR Code generator、Project Nayuki）も MIT。中のフォント（Montserrat、Font Awesome）は SIL Open Font License 1.1 |
| `esp_audio_codec`、`esp_video`、`esp_new_jpeg` | Espressifのライセンス。**Espressifの製品で使う場合に限ります** |
| `esp_h264` | Apache License 2.0。圧縮の処理は、Ciscoの [OpenH264](https://github.com/cisco/openh264)（BSD-2-Clause）をもとにしている |
| `m5stack_core_s3` など、Espressifのほかの部品 | Apache License 2.0 |
| esptool（`write.py` が使う） | GPL-2.0-or-later |

## ファームウェアを人に配るとき

このリポジトリはソースだけを公開しています。ビルドしたファームウェアは配っていません。`build.sh` でできるファイルには、上の2つの表の部品が（esptoolを除いて）入ります。自分でビルドしたファームウェアを人に配るときは、次のことを確かめてください。

- 入っているすべての部品の、著作権の表示とライセンス文を付ける
- Espressifの製品で使う場合に限る部品が入っていることを伝える
- H.264の特許の扱い。OpenH264を自分でビルドして配る場合、特許の使用料はCiscoの負担の対象外です（[OpenH264のFAQ](https://www.openh264.org/faq.html)）
- 本体から読み出したデータには、APIキーとWi-Fiのパスワードが入っているので、配らない
