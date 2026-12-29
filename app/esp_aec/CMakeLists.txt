# スピーカーからマイクへ回り込んだ音を取り除く、Espressifの公式部品。
# esp-sr と dl_fft から、必要なファイルだけをそのまま入れてある（README.md）。
file(GLOB_RECURSE fft "dl_fft/*.c" "dl_fft/*.S")
idf_component_register(
    SRCS "esp-sr/esp_aec_models.c" ${fft}
    INCLUDE_DIRS "esp-sr/include"
    PRIV_INCLUDE_DIRS "dl_fft" "dl_fft/base" "dl_fft/base/isa"
    PRIV_REQUIRES esp_timer)
set_source_files_properties(${fft} PROPERTIES COMPILE_OPTIONS "-O3;-ffast-math")
# いくつかある方式のうち、使う1つだけを組み込む。
target_compile_definitions(${COMPONENT_LIB} PRIVATE ESP_SR_AEC_LINK_SR_AEC=1)
foreach(name aecnet esp_audio_processor dl_lib)
  add_prebuilt_library(${name} "esp-sr/lib/lib${name}.a" PRIV_REQUIRES ${COMPONENT_NAME})
endforeach()
# 3つのライブラリは互いに呼び合うので、見つかるまで繰り返し探させる。
set_target_properties(${COMPONENT_LIB} PROPERTIES LINK_INTERFACE_MULTIPLICITY 4)
target_link_libraries(${COMPONENT_LIB} INTERFACE aecnet esp_audio_processor dl_lib)
