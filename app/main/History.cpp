// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
#include "History.hpp"
#include "Settings.hpp"
#include "cJSON.h"
#include "live_esp32.h"
#include <algorithm>
#include <cstring>
#include <vector>

namespace {
// AIに渡せるのは、128件、8192トークンまで。日本語の1文字は3バイトで、
// 多くても1トークンほどなので、これで余裕をもって収まる。
constexpr size_t BLOCKS_MAX = 64, BYTES_MAX = 9000;

constexpr char NOTE[] =
    "会話がいったん止まり、今、つなぎ直しました。ここまでが、止まる前の会話です。"
    "最後の言葉は、途中までしか届いていないことがあります。";
constexpr char GO_ON[] =
    "あいさつやおわびはせず、相手が話しかけたら、続きとして自然に答えます。"
    "裏側に頼んでいて、まだ答えていないことがあれば、もう一度頼みます。";
constexpr char GO_ON_INTERPRETING[] =
    "ここまでの言葉は訳し直さず、次に聞こえた言葉から、通訳だけを続けます。";

std::vector<live_transcript_block_t> blocks; // 古い順
uint32_t conversation = 0;                   // どの会話の内容か

void add(cJSON *messages, const char *role, const char *type,
         const char *text) {
  auto *message = cJSON_CreateObject();
  cJSON_AddItemToArray(messages, message);
  cJSON_AddStringToObject(message, "type", "message");
  cJSON_AddStringToObject(message, "role", role);
  auto *part = cJSON_CreateObject();
  cJSON_AddItemToArray(cJSON_AddArrayToObject(message, "content"), part);
  cJSON_AddStringToObject(part, "type", type);
  cJSON_AddStringToObject(part, "text", text);
}
} // namespace

void history_update(uint32_t revision) {
  static auto *now = new live_transcript_t{}; // 大きいので、外付けのメモリに置く
  if (revision == now->revision)
    return;
  live_esp32_transcripts(now);
  if (conversation != now->generation) { // 新しい会話が始まった
    conversation = now->generation;
    blocks.clear();
  }
  for (unsigned i = 0; i < now->count; ++i) {
    const auto &block = now->blocks[i];
    const auto same =
        std::find_if(blocks.begin(), blocks.end(),
                     [&](const auto &b) { return b.id == block.id; });
    if (same == blocks.end())
      blocks.push_back(block);
    else
      *same = block; // 話している途中の言葉は、少しずつ伸びる
  }
  if (blocks.size() > BLOCKS_MAX)
    blocks.erase(blocks.begin(), blocks.end() - BLOCKS_MAX);
}

std::string history_json() {
  // 新しいほうから、渡せる量だけ選ぶ。
  size_t first = blocks.size(), bytes = 0;
  while (first && (bytes += strlen(blocks[first - 1].text)) <= BYTES_MAX)
    --first;

  auto *messages = cJSON_CreateArray();
  for (size_t i = first; i < blocks.size();) {
    // 同じ人が続けて話した分は、1つにまとめる。
    const auto speaker = blocks[i].speaker;
    std::string text;
    for (; i < blocks.size() && blocks[i].speaker == speaker; ++i)
      text += blocks[i].text;
    if (speaker == LIVE_SPEAKER_USER)
      add(messages, "user", "input_text", text.c_str());
    else
      add(messages, "assistant", "output_text", text.c_str());
  }
  const bool interpret = settings.mode == Mode::INTERPRET;
  add(messages, "developer", "input_text",
      (std::string(NOTE) + (interpret ? GO_ON_INTERPRETING : GO_ON)).c_str());
  char *json = cJSON_PrintUnformatted(messages);
  const std::string result = json ? json : "[]";
  cJSON_free(json);
  cJSON_Delete(messages);
  return result;
}
