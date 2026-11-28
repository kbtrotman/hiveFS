#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
build=$(mktemp -d /tmp/hivefs-fs-codec.XXXXXX)
trap 'rm -rf "$build"' EXIT
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wswitch-enum -I"$guard_dir")
if [[ ${SANITIZE:-0} == 1 ]]; then
    flags+=(-fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
cc=${CC:-gcc}
"$cc" "${flags[@]}" "$guard_dir/hive_guard_fs_codec.c" "$guard_dir/tests/test_fs_codec.c" -o "$build/codec"
"$build/codec"
"$cc" "${flags[@]}" -fpack-struct=1 -fshort-enums "$guard_dir/hive_guard_fs_codec.c" \
    "$guard_dir/tests/test_fs_codec.c" -o "$build/packed"
"$build/packed"
"$build/codec" --vectors > "$build/native-vectors"
"$build/packed" --vectors > "$build/packed-vectors"
cmp "$build/native-vectors" "$build/packed-vectors"
echo 'PASS native and packed/short-enum layouts produce identical canonical bytes'
# Test the actual existing adoption fence, not a replacement classifier.
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
compat=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then
    compat+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
"$cc" "${compat[@]}" "$guard_dir"/hive_guard_{fs_codec,fs_graph,snapshot_store,txn,allocation,raft}.c \
    "$guard_dir/tests/test_fs_codec_fences.c" -Wl,--gc-sections -lrocksdb -lcrypto -lpthread -o "$build/fences"
"$build/fences"
