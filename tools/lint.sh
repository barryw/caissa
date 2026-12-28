#!/bin/sh
# make lint: is every tracked file where it belongs? That a build writes nothing outside build/ is checked in
# .woodpecker.yml, where the clone is fresh.
cd "$(dirname "$0")/.." || exit 2
git rev-parse --git-dir >/dev/null || exit 2
failed=0

LAYOUT='^(README\.md|LICENSE|CHANGELOG\.md|VERSION|Makefile|cog\.toml|\.woodpecker\.yml|\.gitignore)$
^src/[^/]+\.(s|inc|ld|c|bin)$
^src/include/[^/]+\.h$
^(model|tools/sim)/[^/]+\.[ch]$
^tools/sim/classic\.s$
^platforms/plus4/[^/]+\.a$
^examples/([^/]+\.(c|bas|a|asm|s)|chess/[^/]+\.c|tournament/[^/]+\.(c|h|sh))$
^tests/[^/]+\.(py|c|h|txt|json)$
^tests/sim6502/[^/]+$
^tools/(lint\.sh|place\.(py|s)|headers\.py|coverage_report\.py|release\.py|set_version\.py|relocatable\.py|(match|train)/[^/]+\.(py|c|h|lua))$
^tools/match/openings/[^/]+\.txt$
^docs/([^/]+\.md|chess\.png|(header|strength|badge-[a-z]+)\.svg)$'

report() {                      # WHAT FILES
    [ -z "$2" ] && return
    echo "$1:" >&2
    echo "$2" | sed 's/^/  /' >&2
    failed=1
}

tracked=$(git -c core.quotePath=false ls-files)
report "outside the layout, see tools/lint.sh" "$(echo "$tracked" | grep -vE "$LAYOUT")"
report "tracked, but .gitignore covers it" "$(git ls-files --cached --ignored --exclude-per-directory=.gitignore)"
# In the database of make "# Not a target:" stands before a file that is only read.
targets=$(${MAKE:-make} -npq help 2>/dev/null | awk '/^# Not a target/ { getline; next } /^[^#.\t ][^=]*:/ { sub(/:.*/, ""); print }')
report "tracked, but make builds it" "$(echo "$tracked" | grep -Fx "$targets")"
report "VERSION is not MAJOR.MINOR.PATCH" "$(grep -vE '^[0-9]+\.[0-9]+\.[0-9]+$' VERSION)"
exit $failed
