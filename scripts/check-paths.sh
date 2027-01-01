#!/bin/sh
# Which steps of recipe.toml and tests.toml a changed path starts, and that each test
# step gets the archives it unpacks. A path that is deleted is matched like any other.
# Steps without `paths` always run and are left out. Run from the top of the tree.
set -eu

# An ordinary run (tests-cpp) does not start for tests/data/, so no ordinary test may
# read a file there. tests/file_live.hgl has integration tests alone.
readers=$(find hgl tests -name '*.hgl' -exec grep -lF 'tests/data' {} + | LC_ALL=C sort)
if [ "$readers" != tests/file_live.hgl ] || grep -Eq '^[[:space:]]*test[[:space:]]' tests/file_live.hgl; then
    echo "check-paths: error: tests/data/ has another reader than the integration tests of tests/file_live.hgl: add tests/data/** to tests-cpp" >&2
    printf '%s\n' "$readers" >&2
    exit 1
fi

awk '
function fail(text) { print "check-paths: error: " text; bad = 1 }

# The strings of a line of TOML, each followed by a space.
function strings(text,    out) {
    out = ""
    while (match(text, /"[^"]*"/)) {
        out = out substr(text, RSTART + 1, RLENGTH - 2) " "
        text = substr(text, RSTART + RLENGTH)
    }
    return out
}

function pattern(glob,    out, c) {
    out = "^"
    while (glob != "") {
        if (substr(glob, 1, 3) == "**/") { out = out "(.*/)?"; glob = substr(glob, 4); continue }
        if (substr(glob, 1, 2) == "**") { out = out ".*"; glob = substr(glob, 3); continue }
        c = substr(glob, 1, 1)
        glob = substr(glob, 2)
        if (c == "*") out = out "[^/]*"
        else if (c ~ /[A-Za-z0-9_\/-]/) out = out c
        else out = out "[" c "]"
    }
    return out "$"
}

# `path` may be a glob too: it is covered by the same glob or by a wider one.
function matches(step, path,    globs, n, i) {
    n = split(paths[step], globs, " ")
    for (i = 1; i <= n; i++) if (globs[i] == path || path ~ pattern(globs[i])) return 1
    return 0
}

function starts(step, event) {
    return on[step] == "" || index(" " on[step], " " event " ") > 0
}

# TOML, as far as the two files use it.
FILENAME != "-" {
    if (script) { if ($0 ~ /^\047\047\047/) script = 0; next }
    if ($0 ~ /^#/) next
    if (list) { paths[step] = paths[step] strings($0); if ($0 ~ /\]/) list = 0; next }
    if ($0 ~ /^\[/) { step = 0; if ($0 == "[[step]]") step = ++steps; next }
    if ($0 ~ /= \047\047\047$/) { script = 1; next }
    if (!step) next
    if ($1 == "name") { name[step] = strings($0); sub(/ $/, "", name[step]); file[step] = FILENAME }
    if ($1 == "on") on[step] = strings($0)
    if ($1 == "paths") { paths[step] = strings($0); list = ($0 !~ /\]/) }
    if ($1 == "run" && match($0, /artifacts\/[^\/]+\//)) needs[step] = substr($0, RSTART + 10, RLENGTH - 11)
    next
}

/^#/ || NF == 0 { next }
{
    want = ""
    got = ""
    for (i = 3; i <= NF; i++) want = want " " $i
    for (i = 1; i <= steps; i++)
        if (paths[i] != "" && starts(i, $1) && matches(i, $2)) got = got " " name[i]
    if (got == "") got = " -"
    if (got != want) fail($1 " " $2 " starts" got ", expected" want)
    rows++
}

END {
    for (i = 1; i <= steps; i++) {
        if (file[i] != "tests.toml" || needs[i] == "") continue
        producer = 0
        for (j = 1; j <= steps; j++) if (file[j] == "recipe.toml" && name[j] == needs[i]) producer = j
        if (!producer) { fail(name[i] ": no step of recipe.toml makes artifacts/" needs[i]); continue }
        archives++
        n = split(paths[i], globs, " ")
        for (k = 1; k <= n; k++)
            if (!matches(producer, globs[k])) fail(name[i] " starts for " globs[k] ", and " needs[i] ", which packs its archive, does not")
    }
    if (!rows || !archives) fail("nothing was checked")
    if (bad) exit 1
    print "check-paths: " rows " changes and the archives of " archives " steps are as expected"
}
' recipe.toml tests.toml - <<'ROWS'
# Event, changed path, and the steps in the order of recipe.toml and tests.toml.
# `train` is any event that no step names: a step without `on` starts for it.

# One input of one socket part
pull-request tests/data/socket_peer_live.hgl.in compiler socket-live-change
pull-request scripts/socket-live compiler socket-live-change
pull-request scripts/test-live compiler socket-live-change
pull-request scripts/socket-peer compiler socket-peer-change
pull-request scripts/native-socket-live native-cpp-programs socket-sources native-socket-live socket-address-sanitizer socket-thread-sanitizer
pull-request scripts/pack-socket-checks socket-sources socket-address-sanitizer socket-thread-sanitizer
pull-request tests/native/hgraph/std/tcp_sockets_test.cpp native-cpp-programs socket-sources native-cpp native-socket-live socket-address-sanitizer socket-thread-sanitizer

# Shared sources
pull-request native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-live-change socket-peer-change native-socket-live socket-address-sanitizer socket-thread-sanitizer
pull-request native/hgraph/std/tcp_sockets.hpp compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-live-change socket-peer-change native-socket-live socket-address-sanitizer socket-thread-sanitizer
pull-request native/hgraph/std/socket.cpp compiler native-cpp-programs tests-cpp native-cpp socket-live-change socket-peer-change
pull-request native/hgraph/std/socket.hpp compiler native-cpp-programs tests-cpp native-cpp socket-live-change socket-peer-change
pull-request native/hgraph/std/file.cpp compiler native-cpp-programs tests-cpp native-cpp
pull-request hgl/std/socket.hgl compiler tests-cpp socket-live-change socket-peer-change
pull-request hgl/std/socket/service.hgl compiler tests-cpp socket-live-change socket-peer-change
pull-request hgl/std/stream.hgl compiler tests-cpp socket-live-change
pull-request hgl/std/math.hgl compiler tests-cpp
pull-request hgl.toml compiler tests-cpp socket-live-change

# Other tests. tests-live alone reads the text files, and not on a pull request.
pull-request tests/socket.hgl compiler tests-cpp
pull-request tests/file_live.hgl compiler tests-cpp
pull-request tests/data/lines.txt compiler
pull-request tests/native/hgraph/std/octet_search_test.cpp native-cpp-programs native-cpp

# A path that is no longer there, or not yet
pull-request hgl/std/socket/gone.hgl compiler tests-cpp socket-live-change socket-peer-change
pull-request native/hgraph/std/gone.cpp compiler native-cpp-programs tests-cpp native-cpp

pull-request recipe.toml compiler native-cpp-programs socket-sources tests-cpp native-cpp native-socket-live socket-address-sanitizer socket-thread-sanitizer
pull-request tests.toml compiler native-cpp-programs socket-sources tests-cpp native-cpp native-socket-live socket-address-sanitizer socket-thread-sanitizer
pull-request README.md -
pull-request spec/socket.md -

# The three socket parts stay out of the landing train.
train native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-address-sanitizer socket-thread-sanitizer
train hgl/std/socket.hgl compiler tests-cpp
train scripts/socket-live compiler

# At night, for a release and by hand, the full steps take their place.
nightly native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp tests-live socket-peer native-cpp native-socket-live socket-address-sanitizer socket-thread-sanitizer
nightly hgl/std/math.hgl compiler tests-cpp tests-live socket-peer
nightly hgl.toml compiler tests-cpp tests-live
nightly tests/data/lines.txt compiler tests-live
nightly tests/data/socket_peer_live.hgl.in compiler tests-live
nightly scripts/socket-peer compiler socket-peer
release native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp tests-live socket-peer native-cpp native-socket-live socket-address-sanitizer socket-thread-sanitizer
release tests/data/lines.txt compiler tests-live
release scripts/socket-peer compiler socket-peer
workflow-dispatch hgl/std/math.hgl compiler tests-cpp tests-live socket-peer
workflow-dispatch scripts/native-socket-live native-cpp-programs socket-sources native-socket-live socket-address-sanitizer socket-thread-sanitizer
ROWS
