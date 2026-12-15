# Sourced. The stdlib modules (ADR 0050), lowest first, read from the one list in
# the top CMakeLists.txt (LOGOS_STDLIB_MODULES); a module NAME's manifest is
# stdlib/<NAME with - as />/logos.module.
#   stdlib_modules <repo>                 the names: lang mem-core ... std
#   stdlib_manifest <repo> <name>         its manifest path
#   stdlib_externs <repo> <name> <dir>    its --extern list against <dir>/liblogos-<m>.a,
#                                         from its manifest's `depends` (a group: its file + members)
stdlib_modules() {
    sed -n 's/^set(LOGOS_STDLIB_MODULES \(.*\))$/\1/p' "$1/CMakeLists.txt"
}
stdlib_manifest() { echo "$1/stdlib/${2//-//}/logos.module"; }
stdlib_externs() {
    local repo=$1 name=$2 dir=$3 d m
    for d in $(awk '$1=="depends" {sub(/^logos-/, "", $2); print $2}' "$(stdlib_manifest "$repo" "$name")"); do
        if [ -f "$repo/stdlib/$d/logos.group" ]; then
            echo "--extern logos-$d=$repo/stdlib/$d/logos.group"
            for m in $(awk '$1=="member" {sub(/^logos-/, "", $2); print $2}' "$repo/stdlib/$d/logos.group"); do
                echo "--extern logos-$m=$dir/liblogos-$m.a"
            done
        else
            echo "--extern logos-$d=$dir/liblogos-$d.a"
        fi
    done
}
