#!/bin/sh
# places.sh CORE.sym: the addresses in this image that line.h and tournament.c go by, as defines for C.
for name in guess undo_from undo_to ply nodes HASH_KEYS HASH_STATE_0 HASH_STATE_1 HASH_STATE_2 HASH_STATE_3 table_first table_second; do
    awk -v name="$name" '$3 == name { print "#define PLACE_" name " 0x" $1; found = 1; exit } END { exit !found }' "$1" ||
        { echo "$1 has no $name" >&2; exit 1; }
done
