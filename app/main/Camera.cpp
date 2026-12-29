// SPDX-FileCopyrightText: 2026 OpenAI
// SPDX-FileCopyrightText: 2026 ultrathink75
// SPDX-License-Identifier: Apache-2.0
//
// カメラの映像を、画面に映しながら、AIにも送る。
// 細かい文字を読むときは、映像をいったん止めて、写真を撮る。
// QRコードを読むときは、写真と同じ細かさの映像を続けて受け取る。
// カメラを開く手順は、SDKの examples/m5stack/main/Camera.cpp をもとにして、
// 続けて受け取ること、左右の向きを直すこと、写真を撮ることを加えた。
#include "Camera.hpp"
#include "Board.hpp"
#include "CameraEncoding.hpp"
#include "Load.hpp"
#include "Photo.hpp"
#include "QrReader.hpp"
#include "Settings.hpp"
#include "bsp/m5stack_core_s3.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "esp_video_ioctl.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "gc0308_types.h"
#include "src/draw/lv_draw_private.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <fcntl.h>
#include <iterator>
#include <linux/videodev2.h>
#include <mutex>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <utility>

using m5_camera::FRAME_BYTES, m5_camera::HEIGHT, m5_camera::WIDTH;

namespace {
constexpr const char *TAG = "Camera";
// 開いた直後は明るさが安定しないので、この枚数を捨てる。
constexpr unsigned UNSTABLE_FRAMES = 9;
// 写真を撮るのに、かけてよい時間と、撮った写真を画面に出しておく時間。
constexpr int64_t SHOOT_LIMIT_US = 1200000, STILL_US = 1800000;
// 映像を画面に描く間隔。1枚描くのにかかる時間の、この倍数をあける。
// 描く仕事はCPUとメモリーをたくさん使うので、声の処理をじゃましないようにする。
constexpr int DRAW_REST = 3;
constexpr int64_t DRAW_MIN_US = 100000, DRAW_MAX_US = 500000;

// 写真を撮るときと、QRコードを読むときの、カメラの設定。いつもの映像とちがう所
// だけを書き換えるので、明るさや色の調整は、そのまま引きつがれる。
constexpr gc0308_reginfo_t PHOTO_REGISTERS[] = {
    {0xFE, 1}, {0x54, 0x11}, // 間引かずに出す（いつもは 0x22 で、縦横とも半分）
    {0xFE, 0}, {0x24, 0xB1}, // 白黒で出す（いつもは 0xA6 で、カラー）
};
const esp_cam_sensor_format_t PHOTO_FORMAT = [] {
  esp_cam_sensor_format_t format{};
  format.name = "photo";
  format.format = ESP_CAM_SENSOR_PIXFORMAT_GRAYSCALE;
  format.port = ESP_CAM_SENSOR_DVP;
  format.xclk = BSP_CAMERA_XCLK_CLOCK_MHZ * 1000000;
  format.width = photo::WIDTH;
  format.height = photo::HEIGHT;
  format.regs = PHOTO_REGISTERS;
  format.regs_size = std::size(PHOTO_REGISTERS);
  format.fps = 20;
  return format;
}();

// カメラは、画面に映す処理と、AIに送る処理の両方が使う。
// guard を持っている間だけ触る。画面の鍵も要るときは、guard を先に取る。
std::mutex guard;
bool sending = false; // SDKがAIに送っている間は true

// 映像を出す部品。いつもは video_view で、QRコードを読む間だけ替える。
// 画面の鍵を持って触る。
lv_obj_t *video_view, *view;
// 画面に出しているもの。映像か、撮った写真の、どちらか片方。
// 変えるときは guard と画面の鍵の両方を、読むだけなら片方を持つ。
const uint8_t *picture = nullptr; // カメラの受け皿を、写しを作らずに描く
bool fine = false;                // picture が、細かい白黒の映像か
uint8_t *still = nullptr;         // 撮った写真
int64_t still_until = 0;          // この時刻まで、写真を出しておく

// 画面に出すものを入れかえる。前の写真は片付け、前の映像は返す。
const uint8_t *show(const uint8_t *frame, uint8_t *new_still = nullptr,
                    bool is_fine = false) {
  bsp_display_lock(0); // 描いている途中なら、終わるまで待つ
  const auto *old = std::exchange(picture, frame);
  auto *old_still = std::exchange(still, new_still);
  fine = is_fine;
  lv_obj_invalidate(view);
  bsp_display_unlock();
  free(old_still);
  return old;
}

// ── カメラ ──

class Camera {
public:
  // 受け皿の数。1枚を画面に出している間に、もう1枚へ次を写す。
  // カメラは1秒に20枚写せるが、空いた受け皿が1つなので、1枚おきになる。
  // （写すたびにCPUがメモリーへ運ぶので、10枚ほどに抑えて声の処理を守る）
  static constexpr unsigned COUNT = 2;

  void close() {
    if (picture)
      show(nullptr); // 受け皿が片付く前に、画面から外す
    if (streaming && !stop())
      return; // 止まらないまま片付けると、本体が再起動する。次に使うとき、また試す
    if (fd >= 0) {
      ::close(fd); // 映像の受け皿も、ここで片付けられる
      fd = -1;
    }
    if (initialized)
      esp_video_deinit();
    if (powered)
      bsp_feature_enable(BSP_FEATURE_CAMERA, false);
    powered = initialized = false;
  }
  // 古い映像を skip 枚捨ててから、次の1枚を受け取る。
  // 返すまで、その受け皿には書き込まれない。開いていなければ、先に開く。
  // うまくいかなければ、閉じて nullptr を返す。
  const uint8_t *take(unsigned skip) {
    const bool was_open = streaming;
    if (was_open || open())
      for (unsigned n = was_open ? skip : UNSTABLE_FRAMES;; --n) {
        v4l2_buffer buffer = new_buffer();
        if (ioctl(fd, VIDIOC_DQBUF, &buffer) || buffer.index >= COUNT ||
            buffer.bytesused != FRAME_BYTES)
          break;
        if (!n)
          return frames[buffer.index];
        if (ioctl(fd, VIDIOC_QBUF, &buffer))
          break;
      }
    ESP_LOGW(TAG, "%s failed", was_open ? "Read" : "Start");
    close();
    return nullptr;
  }
  void give_back(const uint8_t *frame) {
    for (unsigned i = 0; i < COUNT; ++i)
      if (frames[i] == frame) {
        v4l2_buffer buffer = new_buffer(i);
        if (ioctl(fd, VIDIOC_QBUF, &buffer))
          close();
        return;
      }
  }
  // 細かい白黒の映像に切りかえる。画面の映像は、いったん消える。
  // いつもの映像に戻すには、close() で閉じて、開き直す。
  bool refine() {
    if (!streaming && !take(0)) // 閉じていれば、開いて、明るさが安定するまで待つ
      return false;
    show(nullptr); // 受け皿が片付く前に、画面から外す
    return stop() && !ioctl(fd, VIDIOC_S_SENSOR_FMT, &PHOTO_FORMAT) &&
           start(photo::BYTES);
  }
  // 細かい映像の、次の1枚を受け取る。give_back() で返す。
  // 0.25秒待っても届かなければ、nullptr を返す。
  const uint8_t *take_fine() {
    v4l2_buffer buffer = new_buffer();
    if (!streaming || ioctl(fd, VIDIOC_DQBUF, &buffer) || buffer.index >= COUNT)
      return nullptr;
    const auto *frame = frames[buffer.index];
    if (buffer.bytesused == photo::BYTES)
      return frame;
    give_back(frame); // 途中で切れた1枚は、使わない
    return nullptr;
  }
  // 写真を撮って、to に写す。撮るまでの間、画面は暗くなる。
  // カメラは写真の設定のままになるので、このあと close() で閉じる。
  bool shoot(uint8_t *to) {
    if (!refine())
      return false;
    // 切りかえた直後の3枚は捨てる。続く4枚から、いちばんぶれの少ないものを選ぶ。
    const int64_t limit = esp_timer_get_time() + SHOOT_LIMIT_US;
    uint64_t best = 0;
    for (unsigned n = 0; n < 7 && esp_timer_get_time() < limit;) {
      const auto *frame = take_fine();
      if (!frame) { // まだ届かないので、もう少し待つ
        vTaskDelay(1);
        continue;
      }
      if (++n > 3) {
        const auto now = photo::sharpness(frame);
        if (now > best) {
          best = now;
          memcpy(to, frame, photo::BYTES);
        }
      }
      give_back(frame);
    }
    return best;
  }

private:
  static constexpr int TYPE = V4L2_BUF_TYPE_VIDEO_CAPTURE;
  int fd = -1;
  const uint8_t *frames[COUNT]{};
  bool powered = false, initialized = false, streaming = false;

  static v4l2_buffer new_buffer(unsigned index = 0) {
    v4l2_buffer buffer{};
    buffer.type = TYPE;
    buffer.memory = V4L2_MEMORY_MMAP;
    buffer.index = index;
    return buffer;
  }
  bool open() {
    powered = true; // 途中で失敗しても、電源を切るため
    bsp_camera_cfg_t config{};
    if (bsp_camera_start(&config) != ESP_OK)
      return false;
    initialized = true;
    fd = ::open(BSP_CAMERA_DEVICE, O_RDWR);
    v4l2_format format{};
    format.type = TYPE;
    if (fd < 0 || ioctl(fd, VIDIOC_G_FMT, &format) ||
        format.fmt.pix.width != WIDTH || format.fmt.pix.height != HEIGHT ||
        format.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB565X)
      return false;
    timeval timeout{0, 250000};
    if (ioctl(fd, VIDIOC_S_DQBUF_TIMEOUT, &timeout))
      return false;
    // カメラの初期設定は、左右を反転して写すようになっている。
    // AIが文字を読めるように、反転を切る。
    v4l2_ext_control flip{};
    flip.id = V4L2_CID_HFLIP;
    v4l2_ext_controls controls{};
    controls.ctrl_class = V4L2_CTRL_CLASS_USER;
    controls.count = 1;
    controls.controls = &flip;
    if (ioctl(fd, VIDIOC_S_EXT_CTRLS, &controls))
      ESP_LOGW(TAG, "Cannot turn off the horizontal flip");
    return start(FRAME_BYTES);
  }
  // 1枚が bytes の大きさの受け皿を用意して、受け取り始める。
  bool start(unsigned bytes) {
    v4l2_requestbuffers request{};
    request.count = COUNT;
    request.type = TYPE;
    request.memory = V4L2_MEMORY_MMAP;
    if (ioctl(fd, VIDIOC_REQBUFS, &request) || request.count != COUNT)
      return false;
    for (unsigned i = 0; i < COUNT; ++i) {
      v4l2_buffer buffer = new_buffer(i);
      if (ioctl(fd, VIDIOC_QUERYBUF, &buffer) || buffer.length != bytes)
        return false;
      void *frame = mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE,
                         MAP_SHARED, fd, buffer.m.offset);
      if (frame == MAP_FAILED || ioctl(fd, VIDIOC_QBUF, &buffer))
        return false;
      frames[i] = static_cast<const uint8_t *>(frame);
    }
    int type = TYPE;
    streaming = !ioctl(fd, VIDIOC_STREAMON, &type);
    return streaming;
  }
  // 受け取りを止める。カメラが返事をしなければ、カメラの電源を入れ直す。
  bool stop() {
    int type = TYPE;
    for (int tries = 0; ioctl(fd, VIDIOC_STREAMOFF, &type); ++tries) {
      if (tries == 2)
        return false;
      bsp_feature_enable(BSP_FEATURE_CAMERA, false);
      vTaskDelay(pdMS_TO_TICKS(50));
      bsp_feature_enable(BSP_FEATURE_CAMERA, true);
      vTaskDelay(pdMS_TO_TICKS(100));
    }
    streaming = false;
    return true;
  }
};
Camera camera;

// ── 画面に映す ──
TaskHandle_t task;
std::atomic<bool> showing{false}, scanning{false}, ready{false};

// 画面いっぱいの1枚を、描き始めた時刻と、描くのにかかった時間。
int64_t drawing_since = 0;
std::atomic<uint32_t> draw_us{0};

// カメラの映像の1行分を写す。カメラの画素は上位のバイトが先なので、入れかえる。
// 左右も逆にするときは、4バイトをまとめて逆に並べれば、2画素分が一度に済む。
void copy_row(uint16_t *to, const uint16_t *row, int x, int width,
              bool mirror) {
  if (!mirror) {
    for (int i = 0; i < width; ++i)
      to[i] = __builtin_bswap16(row[x + i]);
    return;
  }
  const auto *from = row + WIDTH - x; // この1つ手前から、左へ読む
  if (!(uintptr_t(from) % 4) && !(uintptr_t(to) % 4))
    for (; width >= 2; width -= 2, to += 2) {
      from -= 2;
      *reinterpret_cast<uint32_t *>(to) =
          __builtin_bswap32(*reinterpret_cast<const uint32_t *>(from));
    }
  while (width--)
    *to++ = __builtin_bswap16(*--from);
}

// LVGLは画面を20行ずつ描く。そのたびに呼ばれ、その分を直接書く。
void draw(lv_event_t *event) {
  lv_event_stop_processing(event); // 背景を塗る、もとの処理は要らない
  auto *layer = lv_event_get_layer(event);
  const auto &part = layer->_clip_area;
  const int width = lv_area_get_width(&part);
  if (part.y1 == 0 && width == int(WIDTH))
    drawing_since = esp_timer_get_time();
  for (int y = part.y1; y <= part.y2; ++y) {
    auto *to = static_cast<uint16_t *>(lv_draw_layer_go_to_xy(
        layer, part.x1 - layer->buf_area.x1, y - layer->buf_area.y1));
    if (const auto *gray = still ? still : fine ? picture : nullptr) {
      // 縦も横も2倍細かいので、4つの点をならして、1つにする。
      // 写真は、文字を読めるように、鏡のようにはしない。
      const bool mirror = settings.mirror && !still;
      const auto *row = gray + 2 * y * photo::WIDTH;
      for (int x = 0; x < width; ++x) {
        const int at = part.x1 + x;
        const auto *from = row + 2 * (mirror ? int(WIDTH) - 1 - at : at);
        const auto *below = from + photo::WIDTH;
        const int level = (from[0] + from[1] + below[0] + below[1]) / 4;
        to[x] = level >> 3 << 11 | level >> 2 << 5 | level >> 3;
      }
      continue;
    }
    if (!picture) {
      memset(to, 0, width * sizeof(*to));
      continue;
    }
    copy_row(to, reinterpret_cast<const uint16_t *>(picture) + y * WIDTH,
             part.x1, width, settings.mirror);
  }
  if (part.y2 == int(HEIGHT) - 1 && drawing_since) {
    load_draw.add(drawing_since);
    draw_us = esp_timer_get_time() - drawing_since;
    drawing_since = 0;
  }
}

// QRコードを読む間、細かい映像を受け取っては、画面に映し、読む部品に渡す。
void scan() {
  constexpr int MISSES_MAX = 8; // 2秒続けて届かなければ、カメラを開き直す
  int misses = 0;
  {
    std::lock_guard lock(guard);
    if (!camera.refine())
      misses = MISSES_MAX;
  }
  while (scanning && misses < MISSES_MAX) {
    std::lock_guard lock(guard);
    const auto *frame = camera.take_fine();
    if (!frame) {
      ++misses;
      continue;
    }
    misses = 0;
    qr::look(frame);
    if (const auto *old = show(frame, nullptr, true))
      camera.give_back(old);
    ready = true;
  }
  ready = false;
  std::lock_guard lock(guard);
  camera.close();
}

void preview_task(void *) {
  int64_t shown_at = 0;
  for (;;) {
    if (scanning) {
      scan();
      if (scanning) // 使えなかったときは、1秒後にまた試す
        vTaskDelay(pdMS_TO_TICKS(1000));
      continue;
    }
    if (!showing) {
      ready = false;
      {
        std::lock_guard lock(guard);
        const auto *old = show(nullptr);
        if (!sending)
          camera.close();
        else if (old)
          camera.give_back(old);
      }
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      continue;
    }
    {
      std::lock_guard lock(guard);
      // 順番を待つ間に、映さなくてよくなっていれば、カメラを使わない。
      // 撮った写真は、しばらく出しておく。
      if (showing && (!still || esp_timer_get_time() >= still_until))
        if (const auto *frame = camera.take(0)) {
          shown_at = esp_timer_get_time();
          if (const auto *old = show(frame))
            camera.give_back(old);
        }
      ready = picture || still;
    }
    // 次の1枚まで休む。その間に、AIに送る側がカメラを使える。
    // 使えないときは、1秒後にまた試す。
    const int64_t next =
        shown_at + std::clamp(int64_t(draw_us) * DRAW_REST, DRAW_MIN_US,
                              DRAW_MAX_US);
    const int rest_ms = (next - esp_timer_get_time()) / 1000;
    vTaskDelay(pdMS_TO_TICKS(ready ? std::max(rest_ms, 5) : 1000));
  }
}
// 映像を、この部品に出すようにする。
void use_view(lv_obj_t *area) {
  view = area;
  // すき間なく描くと伝えて、後ろの部品を描く手間を省く。
  lv_obj_set_style_bg_opa(area, LV_OPA_COVER, 0);
  lv_obj_add_event_cb(
      area, draw, lv_event_code_t(LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS),
      nullptr);
}
} // namespace

void preview_init(lv_obj_t *area) {
  video_view = area;
  use_view(area);
  // カメラを開いたコアが、映像をメモリーへ運ぶ仕事も受け持つ。
  // 声の処理はコア0なので、じゃまをしないようにコア1で開く。
  ESP_ERROR_CHECK(xTaskCreatePinnedToCoreWithCaps(
                      preview_task, "preview", 8192, nullptr, 2, &task, 1,
                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS
                      ? ESP_OK
                      : ESP_ERR_NO_MEM);
}
void preview_show(bool on) {
  if (showing.exchange(on) != on)
    xTaskNotifyGive(task);
}
bool preview_ready() { return ready; }
void scan_start(lv_obj_t *area) {
  use_view(area);
  scanning = true;
  xTaskNotifyGive(task);
}
void scan_stop() {
  scanning = false;
  view = video_view;
}

// ── AIに送る ── SDKが1秒に1回ほど呼ぶ。鏡のようにはせず、そのまま渡す。
namespace board {
esp_err_t read_camera(CameraVisitor visit, void *context, bool) {
  std::lock_guard lock(guard);
  sending = true;
  if (picture) { // 画面に映していれば、それと同じ1枚を送る
    visit(picture, context);
    return ESP_OK;
  }
  // 映していなければ、受け皿に残った古い映像を捨ててから、新しく受け取る。
  const auto *frame = camera.take(Camera::COUNT);
  if (!frame)
    return ESP_FAIL;
  visit(frame, context);
  camera.give_back(frame);
  return ESP_OK;
}
void close_camera() {
  std::lock_guard lock(guard);
  sending = false;
  if (!showing && !scanning)
    camera.close();
}
// 細かい写真を撮る。文字を読むときなどに、AIが頼み、SDKが呼ぶ。
esp_err_t capture_photo(void *, uint8_t *jpeg, size_t capacity,
                        size_t *length) {
  auto *pixels = static_cast<uint8_t *>(heap_caps_aligned_alloc(
      16, photo::BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (!pixels)
    return ESP_ERR_NO_MEM;
  std::lock_guard lock(guard);
  const bool ok = camera.shoot(pixels);
  camera.close(); // 次は、いつもの映像の設定で開き直す
  const bool visible = ok && showing;
  if (visible) {
    show(nullptr, pixels);
    still_until = esp_timer_get_time() + STILL_US;
  }
  *length = ok ? photo::compress(pixels, jpeg, capacity) : 0;
  if (!visible) // 画面に出したときは、出し終わったあとに show() が片付ける
    free(pixels);
  return *length ? ESP_OK : ESP_FAIL;
}
} // namespace board
