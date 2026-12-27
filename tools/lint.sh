#!/bin/sh
# make lint: is every file where it belongs? After `make all test` it also finds what they wrote outside build/.
cd "$(dirname "$0")/.." || exit 2
git rev-parse --git-dir >/dev/null || exit 2
failed=0

LAYOUT='^(README\.md|LICENSE|CHANGELOG\.md|VERSION|Makefile|\.woodpecker\.yml|\.gitignore)$
^src/[^/]+\.(s|inc|ld|c|bin)$
^src/include/[^/]+\.h$
^(model|tools/sim)/[^/]+\.[ch]$
^examples/[^/]+$
^tests/(sim6502/)?[^/]+$
^tools/(lint\.sh|(match|train)/[^/]+\.(py|c|h))$
^tools/match/openings/[^/]+\.txt$
^docs/([^/]+\.md|superpowers/.+)$'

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
# .gitignore would hide outputs here. What the user has told git to leave alone, outside the repository, counts.
set -- --exclude=/build/ --exclude=/.venv/ --exclude=.DS_Store
for file in "$(git rev-parse --git-path info/exclude)" "$(git config --type=path core.excludesFile)"; do
    [ -f "$file" ] && set -- "$@" --exclude-from="$file"
done
report "neither tracked nor in build/" "$(git ls-files --others --directory --no-empty-directory "$@")"
exit $failed
