#!/bin/sh
# Which of CI a pull request needs, from the files it changes, one per line on stdin:
#
#     git diff --name-only HEAD^1 HEAD | ci/tier.sh
#
# full: it touches what only the packages, the repositories or the other distributions check.
# docs: nothing but documentation. core: anything else.
set -eu

tier=docs
while IFS= read -r file; do
    case "$file" in
        # ci/repo-test.sh runs the README's install blocks
        README.md | cmake/* | data/* | flatpak/* | arch/* | scripts/* | ci/* | third_party/* | \
            .github/workflows/* | CMakeLists.txt | */CMakeLists.txt)
            tier=full
            break
            ;;
        docs/* | *.md) ;;
        *) tier=core ;;
    esac
done
echo "$tier"
