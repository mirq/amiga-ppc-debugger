#!/bin/sh
# A PowerPC-capable gdb without root: fetches Ubuntu's gdb-multiarch package
# and unpacks it into tools/gdb/root (ignored by git). Not needed when
# gdb-multiarch is installed system-wide or WOSDBG_GDB points at one.
set -e
DIR=$(cd "$(dirname "$0")" && pwd)/gdb
mkdir -p "$DIR/dl" && cd "$DIR/dl"
apt download gdb-multiarch
for f in *.tar.gz; do [ -f "$f" ] && tar xzf "$f"; done
deb=$(find . -name 'gdb-multiarch*.deb' | head -1)
[ -n "$deb" ] || { echo "no gdb-multiarch package downloaded"; exit 1; }
rm -rf "$DIR/root" && dpkg -x "$deb" "$DIR/root"
cd "$DIR" && rm -rf dl
"$DIR/root/usr/bin/gdb-multiarch" -batch -ex "set architecture powerpc:common" >/dev/null
echo "ok: $DIR/root/usr/bin/gdb-multiarch"
