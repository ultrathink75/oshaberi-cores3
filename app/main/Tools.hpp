// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <cstddef>

// 声で頼まれたことを、この端末で行う道具。裏側のモデルが選んで呼ぶ。

// 道具の一覧。OpenAIに渡すJSON。
extern const char TOOLS_JSON[];
// 道具が呼ばれたとき、SDKが使う。終わるまで待って、結果を result に入れる。
esp_err_t tool_run(void *, const char *name, const char *arguments,
                   char *result, size_t capacity, bool (*cancelled)(void *),
                   void *context);
// 頼まれている道具があれば動かす。1秒に20回ほど呼ぶ。
void tools_update();
