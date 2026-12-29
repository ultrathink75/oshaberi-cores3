# QRコードを探して読む部品。くわしくは README.md。
idf_component_register(
    SRCS "lib/decode.c" "lib/identify.c" "lib/quirc.c" "lib/version_db.c"
    INCLUDE_DIRS "lib")
# 小数の計算を速くする。また、ざらついた映像でも探せるように、
# 覚えておける黒いかたまりの数を増やす（もとは254個）。
target_compile_definitions(${COMPONENT_LIB} PRIVATE
    QUIRC_FLOAT_TYPE=float QUIRC_USE_TGMATH QUIRC_MAX_REGIONS=4000)
