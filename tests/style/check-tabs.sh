#!/bin/sh
#
# Fail if a tracked source file contains a tab character. pjproject indents
# with spaces; the file types checked are those .editorconfig covers.
#
# Usage: tests/style/check-tabs.sh   (from anywhere in the repository)
#

top=$(git rev-parse --show-toplevel) || exit 2
cd "$top" || exit 2

tab=$(printf '\t')
found=$(git grep -n -I -e "$tab" -- \
            '*.c' '*.h' '*.cpp' '*.hpp' '*.m' '*.java' '*.ac' \
            ':!third_party')
status=$?

if [ $status -eq 1 ]; then
    echo "No tabs found."
    exit 0
elif [ $status -ne 0 ]; then
    echo "git grep failed with status $status." >&2
    exit 2
fi

printf '%s\n' "$found" | while IFS=: read -r file line text; do
    if [ -n "$GITHUB_ACTIONS" ]; then
        printf '::error file=%s,line=%s::Tab character, indent with spaces\n' \
               "$file" "$line"
    fi
    printf '%s:%s: %s\n' "$file" "$line" "$text"
done

echo
echo "Tab characters found. Indent with 4 spaces (see .editorconfig)."
exit 1
