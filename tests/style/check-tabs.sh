#!/bin/sh
#
# Fail if a tracked source file contains a tab character. pjproject indents
# with spaces; the file types checked are those .editorconfig covers.
#
# Usage: tests/style/check-tabs.sh   (from anywhere in the repository)
#

cd "$(git rev-parse --show-toplevel)" || exit 2

tab=$(printf '\t')
found=$(git grep -n -I -e "$tab" -- \
            '*.c' '*.h' '*.cpp' '*.hpp' '*.m' '*.java' '*.ac' \
            ':!third_party')

if [ -z "$found" ]; then
    echo "No tabs found."
    exit 0
fi

echo "$found" | while IFS=: read -r file line text; do
    if [ -n "$GITHUB_ACTIONS" ]; then
        echo "::error file=$file,line=$line::Tab character, indent with spaces"
    fi
    echo "$file:$line: $text"
done

echo
echo "Tab characters found. Indent with 4 spaces (see .editorconfig)."
exit 1
