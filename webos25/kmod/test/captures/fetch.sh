#!/bin/sh
# fetch.sh [NAME...] -- download the firmwares in kernels.tsv and extract each
# one's kernel into test/captures/NAME/{kernel.bin,kallsyms.txt,stock-module.ko}.
#
# The capture directories are git-ignored: LG's files never enter the repository. Needs
# curl and docker; the extraction image (fw/Dockerfile) builds once. A zip comes from
# LG's own server, or from tv.slada.sk when LG no longer serves it, over one connection:
# the mirror blocks an IP that opens more. It is checked against its sha256 and deleted
# after extraction, so only one is ever on disk.
# Already extracted kernels are skipped.
set -eu

HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$HERE
mkdir -p "$OUT/.zip"
docker image inspect earc-fw >/dev/null 2>&1 || docker build -q -t earc-fw "$HERE/fw" >/dev/null

sha256() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1"; else shasum -a 256 "$1"; fi | cut -d' ' -f1; }

grep -v '^#' "$HERE/kernels.tsv" | while IFS="$(printf '\t')" read -r name release _ _ zipsha path; do
  if [ $# -gt 0 ]; then case " $* " in *" $name "*) ;; *) continue ;; esac; fi
  if [ -f "$OUT/$name/kallsyms.txt" ]; then echo "$name: present"; continue; fi
  zip=$OUT/.zip/$name.zip
  file=${path##*/}
  : > "$zip"
  # LG answers 302 for a file it no longer serves; that leaves the zip empty.
  case $file in *---*) curl -fsS -o "$zip" "https://gscs-b2c.lge.com/downloadFile?fileId=${file%%---*}" || true ;; esac
  if [ ! -s "$zip" ]; then
    url=https://tv.slada.sk/$(python3 -c 'import sys, urllib.parse; print(urllib.parse.quote(sys.argv[1]))' "$path")
    curl -fsS -o "$zip" "$url" || { echo "$name: the mirror refused the download; wait before trying again"; rm -f "$zip"; continue; }
  fi
  if [ "$(sha256 "$zip")" != "$zipsha" ]; then echo "$name: download incomplete (sha256 mismatch)"; rm -f "$zip"; continue; fi
  docker run --rm -v "$OUT:/out" earc-fw sh /fw/extract.sh "$name" "$release" || true
  rm -f "$zip"
done
