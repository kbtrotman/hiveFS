# Shared test-only accepted-source builder. Source this after guard_dir/build exist.
hg_accepted_baseline() {
    local variable=$1 revision=$2 fallback=$3 destination repo digest
    if [[ -n ${!variable:-} ]]; then
        digest=$(sha256sum "${!variable}"); echo "BASELINE supplied $variable $digest"; return
    fi
    repo=${HG_ACCEPTANCE_HISTORY_REPO:-$guard_dir}
    repo=$(git -C "$repo" rev-parse --show-toplevel)
    destination=${HG_ACCEPTANCE_BASELINE_CACHE:-$fallback}/$revision
    if [[ ! -x $destination/hive/guard/hive_guard ]]; then
        mkdir -p "$destination"
        git -C "$repo" cat-file -e "$revision^{commit}"
        git -C "$repo" archive "$revision" | tar -x -C "$destination"
        make -C "$destination/hive/guard" -j4 > "$destination/build.log" 2>&1 || { cat "$destination/build.log"; return 1; }
        sha256sum "$destination/hive/guard/hive_guard" > "$destination/binary.sha256"
        printf '%s\n' "$revision" > "$destination/source-commit.txt"
    fi
    digest=$(sha256sum "$destination/hive/guard/hive_guard")
    echo "BASELINE accepted $variable revision=$revision $digest"
    export "$variable=$destination/hive/guard/hive_guard"
}
