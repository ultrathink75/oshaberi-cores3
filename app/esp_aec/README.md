# esp_aec

スピーカーからマイクへ回り込んだ音を取り除く、Espressif の公式部品です。次の2つから、必要なファイルだけを、中身を変えずに入れています。

| フォルダー | もと | 版 | ライセンス |
|---|---|---|---|
| `esp-sr/` | https://github.com/espressif/esp-sr | 3.0.0（`5233ce7`） | `esp-sr/LICENSE`（Espressif 製品で使う場合に限り無料） |
| `dl_fft/` | https://github.com/espressif/esp-dl の `tools/dl_fft` | 0.8.1（`ffd9cbc`） | `dl_fft/LICENSE`（MIT） |

`CMakeLists.txt` だけは、このアプリのために書きました。
