#!/bin/sh
# Which steps of recipe.toml and tests.toml a changed path starts, and that each test
# step gets the archives it unpacks. A path that is deleted is matched like any other.
# Steps without `paths` always run and are left out of the table. What this cannot read
# or cannot prove is an error. Run from the top of the tree.
set -eu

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

# Each archive that a line of a command names.
function archives(text) {
    while (match(text, /artifacts\/[^ \t"\047;&|()<>]*/)) {
        needs[step] = needs[step] substr(text, RSTART + 10, RLENGTH - 10) " "
        text = substr(text, RSTART + RLENGTH)
    }
}

function unread() { fail(FILENAME " line " FNR ": a form of TOML that this does not read: " $0) }

# A part of the array of `key`: strings in double quotes, without a blank or an escape,
# and nothing else on the line, so that no comment is taken for a value.
function array(text,    rest) {
    rest = text
    gsub(/"[^"\\ \t]*"/, "", rest)
    if (rest !~ /^\[?[ \t,]*\]?[ \t]*$/) unread()
    value[step, key] = value[step, key] strings(text)
    unfinished = (rest !~ /\]/)
}

function pattern(glob,    out, c) {
    out = "^"
    while (glob != "") {
        if (substr(glob, 1, 3) == "**/") { out = out "(.*/)?"; glob = substr(glob, 4); continue }
        if (substr(glob, 1, 2) == "**") { out = out ".*"; glob = substr(glob, 3); continue }
        c = substr(glob, 1, 1)
        glob = substr(glob, 2)
        if (c == "*") out = out "[^/]*"
        else if (c == ".") out = out "[.]"
        else out = out c
    }
    return out "$"
}

function matches(step, path,    globs, n, i) {
    n = split(value[step, "paths"], globs, " ")
    for (i = 1; i <= n; i++) if (path ~ pattern(globs[i])) return 1
    return 0
}

# Whether `wide` has every path of `glob`. For a glob with a star only two cases are
# proved: the same glob, and a directory with all below it.
function covers(wide, glob,    top) {
    if (wide == glob || wide == "**") return 1
    if (glob !~ /\*/) return glob ~ pattern(wide)
    if (wide !~ /\/\*\*$/) return 0
    top = substr(wide, 1, length(wide) - 2)
    return top !~ /\*/ && index(glob, top) == 1
}

# The producer has to have all that the consumer has of `key`. None at all means any.
function includes(producer, consumer, key,    wide, narrow, n, m, i, j, found) {
    if (value[producer, key] == "") return
    if (value[consumer, key] == "") {
        fail(name[consumer] " has no limit in `" key "`, and " name[producer] ", which packs its archive, has one")
        return
    }
    n = split(value[producer, key], wide, " ")
    m = split(value[consumer, key], narrow, " ")
    for (j = 1; j <= m; j++) {
        found = 0
        for (i = 1; i <= n; i++)
            if (key == "paths" ? covers(wide[i], narrow[j]) : wide[i] == narrow[j]) found = 1
        if (!found) fail(name[consumer] " has " narrow[j] " in `" key "`, and it is not shown that " name[producer] ", which packs its archive, covers it")
    }
}

# A release passes every test (STD-31), so what it changed limits none of its steps.
function touched(step, event, path) { return event == "release" || matches(step, path) }

function starts(step, event) {
    return value[step, "on"] == "" || index(" " value[step, "on"], " " event " ") > 0
}

# TOML, as far as the two files use it. Each other form is an error, never a guess.
FILENAME != "-" {
    if (script) {
        if ($0 == "\047\047\047") script = 0
        else if ($0 ~ /\047\047\047/) unread()
        else if (step) archives($0)
        next
    }
    if ($0 ~ /^[ \t]*(#|$)/) next
    if (unfinished) { array($0); next }
    if ($0 ~ /^\[/) {
        step = 0
        if ($0 == "[[step]]") { step = ++steps; file[step] = FILENAME }
        else if ($0 !~ /^\[\[[a-z]+\]\]$/) unread()
        next
    }
    if ($0 !~ /^[A-Za-z0-9_]+ = [^ \t]/) { unread(); next }
    key = $1
    if (key == "step") unread()
    if ($0 == key " = \047\047\047") { script = 1; if (key == "run") runs[step] = 1; next }
    if ($0 ~ /\047\047\047|"""/) { unread(); next }
    if ($3 ~ /^\[/) { array(substr($0, index($0, "["))); next }
    if (key ~ /^(paths|on|platforms|artifacts)$/) unread()
    if (!step) next
    if (key == "name") {
        if ($0 !~ /^name = "[A-Za-z0-9_-]+"$/) unread()
        name[step] = strings($0)
        sub(/ $/, "", name[step])
    }
    if (key == "run") {
        if ($0 !~ /^run = "[^"\\]*"$/) unread()
        runs[step] = 1
        archives($0)
    }
    next
}

/^#/ || NF == 0 { next }
{
    want = ""
    got = ""
    for (i = 3; i <= NF; i++) want = want " " $i
    for (i = 1; i <= steps; i++)
        if (value[i, "paths"] != "" && starts(i, $1) && touched(i, $1, $2)) got = got " " name[i]
    if (got == "") got = " -"
    if (got != want) fail($1 " " $2 " starts" got ", expected" want)
    rows++
}

END {
    if (script || unfinished) fail("a string or an array of TOML has no end")
    for (i = 1; i <= steps; i++) {
        if (name[i] == "" || !runs[i]) fail("step " i " (" name[i] ") of " file[i] " has no name or no command that is read")
        n = split(value[i, "paths"], globs, " ")
        for (k = 1; k <= n; k++) {
            # `**` is read as a whole part of a path alone.
            rest = "/" globs[k] "/"
            while (sub(/\/\*\*\//, "/", rest)) continue
            if (globs[k] !~ /^[A-Za-z0-9_.\/*-]+$/ || rest ~ /\*\*/) fail(name[i] ": the glob " globs[k] " is not one that this reads")
        }
    }
    for (i = 1; i <= steps; i++) {
        if (file[i] != "tests.toml") continue
        count = split(needs[i], used, " ")
        for (u = 1; u <= count; u++) {
            producer = 0
            for (j = 1; j <= steps; j++) {
                if (file[j] != "recipe.toml") continue
                n = split(value[j, "artifacts"], made, " ")
                for (k = 1; k <= n; k++) {
                    archive = made[k]
                    sub(/^.*\//, "", archive)
                    if (name[j] "/" archive == used[u]) producer = j
                }
            }
            if (!producer) { fail(name[i] ": no step of recipe.toml makes artifacts/" used[u]); continue }
            checked++
            includes(producer, i, "paths")
            includes(producer, i, "on")
            includes(producer, i, "platforms")
        }
    }
    if (!rows || !checked) fail("nothing was checked")
    if (bad) exit 1
    print "check-paths: " rows " changes and " checked " uses of an archive are as expected"
}
' recipe.toml tests.toml - <<'ROWS'
# Event, changed path, and the steps in the order of recipe.toml and tests.toml.
# `train` is any event that no step names: a step without `on` starts for it.

# One input of one socket part
pull-request tests/live/socket_peer_live.hgl.in compiler socket-live-change
pull-request scripts/socket-live compiler socket-live-change
pull-request scripts/test-live compiler socket-live-change
pull-request scripts/socket-peer compiler socket-peer-change
pull-request scripts/native-socket-live compiler native-cpp-programs socket-sources native-socket-live socket-sanitizers
pull-request scripts/pack-socket-checks compiler socket-sources socket-sanitizers
pull-request tests/native/hgraph/std/tcp_sockets_test.cpp compiler native-cpp-programs socket-sources native-cpp native-socket-live socket-sanitizers

# Shared sources
pull-request native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-live-change socket-peer-change native-socket-live socket-sanitizers
pull-request native/hgraph/std/tcp_sockets.hpp compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-live-change socket-peer-change native-socket-live socket-sanitizers
pull-request native/hgraph/std/socket.cpp compiler native-cpp-programs tests-cpp native-cpp socket-live-change socket-peer-change
pull-request native/hgraph/std/socket.hpp compiler native-cpp-programs tests-cpp native-cpp socket-live-change socket-peer-change
pull-request native/hgraph/std/file.cpp compiler native-cpp-programs tests-cpp native-cpp
pull-request hgl/std/socket.hgl compiler tests-cpp socket-live-change socket-peer-change
pull-request hgl/std/socket/service.hgl compiler tests-cpp socket-live-change socket-peer-change
pull-request hgl/std/stream.hgl compiler tests-cpp socket-live-change
pull-request hgl/std/math.hgl compiler tests-cpp
pull-request hgl.toml compiler tests-cpp socket-live-change

# Other tests
pull-request tests/socket.hgl compiler tests-cpp
pull-request tests/file_live.hgl compiler tests-cpp
pull-request tests/data/lines.txt compiler tests-cpp
pull-request tests/native/hgraph/std/octet_search_test.cpp native-cpp-programs native-cpp

# A path that is no longer there, or not yet
pull-request hgl/std/socket/gone.hgl compiler tests-cpp socket-live-change socket-peer-change
pull-request native/hgraph/std/gone.cpp compiler native-cpp-programs tests-cpp native-cpp

pull-request recipe.toml compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-live-change socket-peer-change native-socket-live socket-sanitizers
pull-request tests.toml compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-live-change socket-peer-change native-socket-live socket-sanitizers
pull-request README.md -
pull-request spec/socket.md -

# The three socket parts stay out of the landing train.
train native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp native-cpp socket-sanitizers
train hgl/std/socket.hgl compiler tests-cpp
train scripts/socket-live compiler

# At night and by hand, the full steps take their place, each for its paths.
nightly native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp tests-live socket-peer native-cpp native-socket-live socket-sanitizers
nightly hgl/std/math.hgl compiler tests-cpp tests-live socket-peer
nightly hgl.toml compiler tests-cpp tests-live
nightly tests/data/lines.txt compiler tests-cpp tests-live
nightly tests/live/socket_peer_live.hgl.in compiler tests-live
nightly scripts/socket-peer compiler socket-peer
workflow-dispatch hgl/std/math.hgl compiler tests-cpp tests-live socket-peer
workflow-dispatch scripts/native-socket-live compiler native-cpp-programs socket-sources native-socket-live socket-sanitizers

# A release runs all of them, whatever it changed.
release native/hgraph/std/tcp_sockets.cpp compiler native-cpp-programs socket-sources tests-cpp tests-live socket-peer native-cpp native-socket-live socket-sanitizers
release scripts/socket-peer compiler native-cpp-programs socket-sources tests-cpp tests-live socket-peer native-cpp native-socket-live socket-sanitizers
release README.md compiler native-cpp-programs socket-sources tests-cpp tests-live socket-peer native-cpp native-socket-live socket-sanitizers
ROWS
