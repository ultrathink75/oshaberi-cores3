// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "live.h"

// AIへの指示を、今のモードに合わせて書き、会話の設定に入れる。
// 接続を準備するたびに、SDKが呼ぶ。
void write_prompt(void *, live_config_t *session);
