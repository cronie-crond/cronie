#!/bin/sh
# Regression test: the ends of a '~' range must lie inside the field,
# whatever number is picked between them.
set -eu
export TZ=UTC

cronnext_bin="$(pwd)/src/cronnext"
if [ ! -x "$cronnext_bin" ]; then
    echo "Missing cronnext executable: $cronnext_bin" >&2
    exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/crontab-random.XXXXXXXX")
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

# cronnext exits with status 0 when it loaded the line, 1 when it refused it.
loads() {
    printf '%s\n' "$1" > "$tmp/crontab"
    "$cronnext_bin" "$tmp/crontab" > /dev/null 2>&1
}

failed=0
for line in '~ * * * * x' '6~15 * * * * x' '0~59 * * * * x' \
        '* * * jan~dec * x' '* * * * 0~7 x'; do
    if ! loads "$line"; then echo "refused, but valid: $line" >&2; failed=1; fi
done
for line in '50~70 * * * * x' '0~60 * * * * x' '0~2147483647 * * * * x' \
        '* 0~24 * * * x' '* * 0~31 * * x' '* * * 1~13 * x' '* * * * 0~8 x'; do
    if loads "$line"; then echo "accepted, but out of range: $line" >&2; failed=1; fi
done
exit $failed
