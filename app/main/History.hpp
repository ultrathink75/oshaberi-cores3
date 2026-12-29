// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include <cstdint>
#include <string>

// 会話の内容を、文字で覚えておく。つなぎ直したときと、止めた会話を続けるときに、
// AIに渡すため。

// 字幕に増えた分を写す。revision が前と同じなら、何もしない。
void history_update(uint32_t revision);
// 覚えている会話を、AIに渡す形（JSON）にする。
std::string history_json();
