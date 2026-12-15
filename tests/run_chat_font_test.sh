#!/bin/sh
set -eu

cd "$(dirname "$0")/.."
sdk_version_dir=${TUYAOPEN_DIR:-"$HOME/agent/TuyaOpen"}/src/liblvgl/v9
lvgl_dir="$sdk_version_dir/lvgl"
font_dir=third_party/source-han-sans
test_dir=$(mktemp -d)
trap 'rm -rf "$test_dir"' EXIT

# Use the SDK's host allocator and the same font and UTF-8 settings as T5AI.
sed 's/#define LV_USE_SDL[[:space:]]*1/#define LV_USE_SDL 0/' \
    "$sdk_version_dir/conf/lv_conf.h" > "$test_dir/lv_conf.h"
cmake -S "$lvgl_dir" -B "$test_dir/build" -DLV_CONF_PATH="$test_dir/lv_conf.h" \
    -DLV_CONF_INCLUDE_SIMPLE=ON -DCMAKE_C_FLAGS=-DLVGL_PC_SIMULATOR=1 \
    -DLV_CONF_BUILD_DISABLE_DEMOS=ON -DLV_CONF_BUILD_DISABLE_EXAMPLES=ON \
    -DLV_CONF_BUILD_DISABLE_THORVG_INTERNAL=ON
cmake --build "$test_dir/build" --target lvgl --parallel 8
cc -DLVGL_PC_SIMULATOR=1 -DLV_CONF_INCLUDE_SIMPLE=1 -Isrc -I"$test_dir" -I"$lvgl_dir" \
    tests/test_chat_font.c "$font_dir/chat_font.c" "$test_dir/build/lib/liblvgl.a" -lm -o "$test_dir/chat_font_test"
"$test_dir/chat_font_test" tests/chat_reply.txt "$font_dir/tgh-2013.txt"
