#!/bin/sh
# Only files already listed with a reason may add Python to the tracked tree.
set -eu
allowed=$(sed 's/ # .*//; /^#/d; /^$/d' python-allowlist.txt)
paths=$(git ls-files -- '*.py')
shebangs=$(git grep --threads=1 --cached --no-color -nI -E '^#!.*[/[:space:]]python[0-9.]*([[:space:]]|$)' || [ "$?" -eq 1 ])
{
    printf '%s\n' "$paths"
    printf '%s\n' "$shebangs" | sed -n 's/:1:#!.*$//p'
} | LC_ALL=C sort -u | while IFS= read -r path; do
    [ -n "$path" ] || continue
    if ! printf '%s\n' "$allowed" | grep -Fxq -- "$path"; then
        printf 'check-python: %s is outside python-allowlist.txt\n' "$path" >&2
        exit 1
    fi
done
