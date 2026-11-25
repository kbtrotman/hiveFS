#!/usr/bin/env bash
set -euo pipefail
guard_dir=$(cd "$(dirname "$0")/.." && pwd)
test_build=$(mktemp -d /tmp/hivefs-raft-codec.XXXXXX)
trap 'rm -rf "$test_build"' EXIT
read -r -a mysql_flags <<< "$(mysql_config --cflags)"
flags=(-std=gnu11 -g -O1 -Wall -Wextra -Werror -Wimplicit-fallthrough=5
       -ffunction-sections -fdata-sections -I"$guard_dir" "${mysql_flags[@]}")
if [[ ${SANITIZE:-0} == 1 ]]; then
    # GCC 13's optimized FORTIFY=3 + sanitizers diagnoses a possible null format
    # in the unchanged shared logger. Use O0 for instrumented checks; the normal
    # suite remains optimized. Keep Werror and all sanitizer checks enabled.
    flags+=(-O0 -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie)
fi
cc=${CC:-gcc}
"$cc" "${flags[@]}" "$guard_dir/hive_guard_raft_codec.c" \
    "$guard_dir/tests/test_raft_codec.c" -Wl,--gc-sections -o "$test_build/codec"
"$test_build/codec"
"$cc" "${flags[@]}" "$guard_dir/hive_guard_raft_codec.c" "$guard_dir/hive_guard_raft.c" \
    "$guard_dir/tests/test_raft_dispatch.c" -Wl,--gc-sections -lpthread -o "$test_build/dispatch"
"$test_build/dispatch"
"$cc" "${flags[@]}" "$guard_dir/hive_guard_raft_codec.c" "$guard_dir/hive_guard_kv.c" \
    "$guard_dir/tests/test_raft_compat.c" -Wl,--gc-sections -lrocksdb -lpthread -o "$test_build/compat"
"$test_build/compat" "$test_build/legacy-db"

# Compare actual message bytes across deliberately different native layouts.
# No persisted records are written using this alternate native layout.
"$cc" "${flags[@]}" -fpack-struct=1 \
    "$guard_dir/hive_guard_raft_codec.c" "$guard_dir/tests/test_raft_codec.c" \
    -o "$test_build/packed"
"$test_build/codec" --vectors > "$test_build/normal-vectors"
"$test_build/packed" --vectors > "$test_build/packed-vectors"
cmp "$test_build/normal-vectors" "$test_build/packed-vectors"
echo 'PASS all 34 message vectors identical with native and packed structure layouts'

# Restore the opcode-9 defect in an isolated copy of the production header and
# codec; compilation must fail for an opcode assertion/duplicate case, not a
# missing include. Repository files are not edited.
python3 - "$guard_dir" "$test_build" <<'PY'
from pathlib import Path
import sys
guard, build = map(Path, sys.argv[1:])
registry = (guard / 'hive_guard_raft_opcodes.def').read_text()
assert 'ATOMIC_RENAME, 52' in registry
(build / 'hive_guard_raft_opcodes.def').write_text(registry.replace('ATOMIC_RENAME, 52', 'ATOMIC_RENAME, 9'))
header = (guard / 'hive_guard_raft.h').read_text()
header = header.replace('"../../hifs_shared_defs.h"', '"' + str(guard.parent.parent / 'hifs_shared_defs.h') + '"')
(build / 'hive_guard_raft.h').write_text(header)
(build / 'hive_guard_raft_codec.c').write_bytes((guard / 'hive_guard_raft_codec.c').read_bytes())
PY
if "$cc" "${flags[@]}" -c "$test_build/hive_guard_raft_codec.c" -o "$test_build/bad.o" 2> "$test_build/duplicate-error"; then
    echo 'ERROR: duplicate opcode compiled successfully' >&2
    exit 1
fi
if ! rg -q 'Raft opcodes must be unique|duplicate case value' "$test_build/duplicate-error"; then
    cat "$test_build/duplicate-error" >&2
    exit 1
fi
echo 'PASS restoring the legacy duplicate opcode fails compilation'
