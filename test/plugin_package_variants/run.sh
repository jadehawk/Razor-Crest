#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build_dir="${TMPDIR:-/tmp}/crosspoint-package-variants-tests"
json_dir="${ARDUINOJSON_DIR:-.pio/libdeps/default/ArduinoJson/src}"
mkdir -p "$build_dir"
c++ -std=c++20 -Wall -Wextra -Werror -fno-exceptions -Isrc -I"$json_dir" \
  -Ifreeink-sdk/libs/network/JsonSax/include \
  test/plugin_package_variants/PluginPackageVariantsTest.cpp \
  freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp \
  -o "$build_dir/test"
"$build_dir/test"
