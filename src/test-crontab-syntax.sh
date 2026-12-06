#!/bin/sh
# Regression test for cronie-crond/cronie#223.
# Run against a build configured with an isolated spool and sysconfdir.
set -eu
export LC_ALL=C

# The ordinary build may point at the system spool and policy files.
[ "${CRONIE_TEST_CRONTAB:-0}" = 1 ] || exit 77

crontab_bin="$(pwd)/src/crontab"
if [ ! -x "$crontab_bin" ]; then
    echo "Missing crontab executable: $crontab_bin" >&2
    exit 1
fi

tmp=$(mktemp -d "${TMPDIR:-/tmp}/crontab-syntax.XXXXXXXX")
trap 'rm -rf "$tmp"' 0
trap 'exit 1' 1 2 3 15

printf 'SHELL=/bin/sh\n* * * * * /bin/true\n' > "$tmp/valid"
printf 'SHELL=/bin/sh\n60 * * * * /bin/true\n' > "$tmp/invalid"

echo "Checking a named file"
"$crontab_bin" -T "$tmp/valid"
echo "Checking redirected standard input"
"$crontab_bin" -T - < "$tmp/valid"
echo "Checking piped standard input"
cat "$tmp/valid" | "$crontab_bin" -T -
echo "Checking that invalid piped input is rejected as invalid syntax"
if cat "$tmp/invalid" | "$crontab_bin" -T - > "$tmp/diagnostic" 2>&1; then
    echo "crontab accepted invalid piped input" >&2
    exit 1
fi
grep -F 'bad minute' "$tmp/diagnostic" || { cat "$tmp/diagnostic" >&2; exit 1; }
