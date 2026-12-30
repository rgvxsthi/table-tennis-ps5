#!/bin/sh
# build.sh: makes the app for the PlayStation 5, on Linux.
#
#     tools/ps5/build.sh [FOLDER]        default: build_ps5; the app is FOLDER/PPSA99706
#
# toolchain.cmake says which variables it needs. None of these tools is a part of this repository, and an app that is made
# with them has parts under the GPL 3.0. Before the first time:
#
#     (cd "$PS5_APP_TEMPLATE" && make)                    makes its tools and its libc.prx
#     tools/assets/ffmpeg/build.sh ps5
set -eu
root=$(cd "$(dirname "$0")/../.." && pwd)
output=${1:-$root/build_ps5}

# Everything that is missing, in one list.
missing=
need() {    # need FILE WHAT_TO_DO
    [ -e "$1" ] || missing="$missing
  - $1: $2"
}
programs=
for command in cmake ninja clang-18 ld.lld-18 llvm-ar-18 python3; do
    command -v $command >/dev/null 2>&1 || programs="$programs $command"
done
python3 -c "import elftools" 2>/dev/null || programs="$programs pyelftools"
[ -z "$programs" ] || missing="
  -$programs: on Ubuntu 24.04: sudo apt install cmake ninja-build clang-18 lld-18 llvm-18 python3-pyelftools"
need "${TT_LLVM:-TT_LLVM}/bin/clang++" "set TT_LLVM to the folder of LLVM 18, on Ubuntu 24.04 /usr/lib/llvm-18"
need "${PS5_APP_TEMPLATE:-PS5_APP_TEMPLATE}/tooling/prospero-clang18" "set PS5_APP_TEMPLATE to the folder of ps5-native-app-boilerplate"
need "${PS5_APP_TEMPLATE:-PS5_APP_TEMPLATE}/build/host/ps5-native-tool" "run make in the folder of ps5-native-app-boilerplate"
need "${PS5_APP_TEMPLATE:-PS5_APP_TEMPLATE}/runtime/libc.prx" "run make in the folder of ps5-native-app-boilerplate"
need "${PS5_PAYLOAD_SDK:-PS5_PAYLOAD_SDK}/bin/prospero-lld" "set PS5_PAYLOAD_SDK to the folder of ps5-payload-sdk"
need "${PS5_OPENGL:-PS5_OPENGL}/sdk/lib/libPS5OpenGL.a" "set PS5_OPENGL to the folder of the unpacked SDK of ps5-opengl"
need "$root/build_ffmpeg/ps5/lib/libavcodec.a" "run: sh tools/assets/ffmpeg/build.sh ps5"
if [ -n "$missing" ]; then
    echo "The app cannot be built yet. This is missing:$missing
docs/PS5.md says where each tool is from." >&2
    exit 1
fi

template=$PS5_APP_TEMPLATE
libraries=$PS5_PAYLOAD_SDK/target/lib
tool=$template/build/host/ps5-native-tool
compiler=$template/tooling/prospero-clang18
ffmpeg=$root/build_ffmpeg/ps5
app=$output/PPSA99706

cmake -G Ninja -S "$root" -B "$output" -DCMAKE_TOOLCHAIN_FILE="$root/tools/ps5/toolchain.cmake" \
    -DTT_PS5_OPENGL="$PS5_OPENGL/sdk" -DTT_PS5_ZLIB="$template/.deps/native/zlib/root/usr" -DTT_PS5_FFMPEG="$ffmpeg" >/dev/null
ninja -C "$output" ${BUILD_JOBS:+-j$BUILD_JOBS} tt_ps5

# setup_game.py has the layouts of the classes in a file. The app would not accept what it makes out of old ones.
if ! grep -q "$(sed -n 's/.*kTablesDigest = 0x\([0-9a-f]*\).*/\1/p' "$output/generated/class_tables.inc")" "$root/tools/assets/layouts_ps5.json"; then
    echo "tools/assets/layouts_ps5.json is out of date: python3 -m tools.assets.export_tables --data ps5 tools/assets/layouts_ps5.json" >&2
    exit 1
fi

"$compiler" -std=c++20 -O2 -fPIC -fno-exceptions -fno-rtti -c "$template/tooling/native/app_crt.cpp" -o "$output/app_crt.o"
"$compiler" -std=c11 -O2 -fPIC -c "$PS5_OPENGL/native-app/app_heap.c" -o "$output/app_heap.o"

# The toolchain's C library is for programs that a loader starts. Some of it calls the kernel itself, and an app that does
# is stopped; without these two parts the calls go to the console's own library.
cp "$libraries/libc.a" "$output/libc.a"
llvm-ar-18 d "$output/libc.a" mman.o syscalls.o

# malloc and its relatives go to app_heap.c: the console's own has too little memory for OpenGL.
wraps=
for name in malloc calloc realloc free posix_memalign malloc_usable_size; do
    wraps="$wraps --wrap=$name"
done
wraps="$wraps --wrap=os_time_get_nano"      # src/platform/ps5/host_window.cpp has a faster one
"$PS5_PAYLOAD_SDK/bin/prospero-lld" -L"$template" -T "$root/tools/ps5/app.ld" --eh-frame-hdr --error-limit=0 --gc-sections $wraps \
    --version-script "$template/tooling/native/app-symbols.map" -e _start -u ps5_agc_gate2_run -o "$output/linked.elf" \
    "$output/app_crt.o" "$output/app_heap.o" -L"$PS5_OPENGL/sdk/lib" -L"$libraries" \
    --whole-archive "$output/libtt_ps5.a" --no-whole-archive "$output/libtt_library_code.a" --start-group \
    "$PS5_OPENGL/sdk/lib/libPS5OpenGL.a" "$ffmpeg/lib/libavformat.a" "$ffmpeg/lib/libavcodec.a" "$ffmpeg/lib/libavutil.a" \
    "$template/.deps/native/zlib/root/usr/lib/libz.a" "$libraries/libc++.a" "$libraries/libc++abi.a" "$libraries/libunwind.a" "$output/libc.a" \
    --end-group --as-needed "$PS5_OPENGL/sdk/lib/libSceAgc.so" "$PS5_OPENGL/sdk/lib/libSceAgcDriver.so" "$libraries"/*.so

# The two numbers are the versions that the template gives every app.
"$tool" link --in "$output/linked.elf" --out "$output/eboot.elf" --stub-dir "$libraries" --module-sdk 0x02000009 \
    --companion-sdk 0x08050001 --file-name eboot.elf
rm -rf "$app"
mkdir -p "$app/sce_sys" "$app/sce_module"
"$tool" self --sign --in "$output/eboot.elf" --out "$app/eboot.bin" --magic 0x1D3D154F
cp "$template/runtime/libc.prx" "$app/sce_module/"
cp "$template/sce_sys/icon0.png" "$app/sce_sys/"
python3 "$root/tools/ps5/param.py" "$template/sce_sys/param.json" "$app/sce_sys/param.json"
chmod -R a+rwX "$app"
echo "$app"
