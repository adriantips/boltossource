#!/bin/bash
# Signs what root/build.sh made, for everybody who already has ThunderOS: root/release.sh NOTES-FILE [OUT]. It puts three files in a folder and publishes nothing.
# The notes are plain text, or JSON with one text per language: {"en": "..", "de": ".."}.
set -e
cd "$(dirname "$0")/../.."; O=${TH_OUT:-build/thunder}; T=${3:-$O/update}; P=${2:-$O/pub}; KEY=${TH_KEY:-$HOME/.config/thunderos/update.key}; PEM=thunder/root/files/usr/share/thunder/keys/update.pem
SSL=build/.tools/env/bin/openssl; [ -x $SSL ] || SSL=openssl; [ -f "$1" ] || { sed -n 2,3p "$0"; exit 1; }; [ -f $T/update.tar.xz ] || { echo "run root/build.sh first"; exit 1; }
# The key is made once and lives outside the repo. Lose it and nobody who has ThunderOS can be updated any more
if [ ! -f "$KEY" ]; then [ ! -f $PEM ] || { echo "$KEY is missing, and a new one wouldn't match $PEM"; exit 1; }; mkdir -p "$(dirname "$KEY")"; chmod 700 "$(dirname "$KEY")"; (umask 077; $SSL genpkey -algorithm ed25519 -out "$KEY"); $SSL pkey -in "$KEY" -pubout -out $PEM; echo "made $KEY, keep a copy of it somewhere safe"; fi
mkdir -p $P; python3 - "$1" $T $P <<'E2'
import hashlib, json, os, shutil, sys
n, t, p = sys.argv[1:]; v, b, room = open(t + '/info').read().split(); f = f'thunderos-{v}-{b}.tar.xz'; shutil.copy(t + '/update.tar.xz', f'{p}/{f}'); d = open(f'{p}/{f}', 'rb').read(); s = open(n).read().strip()
json.dump({'v': 1, 'version': v, 'build': int(b), 'file': f, 'size': len(d), 'sha256': hashlib.sha256(d).hexdigest(), 'room': int(room), 'notes': json.loads(s) if s[:1] == '{' else s}, open(p + '/update.json', 'w'), indent=1, ensure_ascii=False); print(f'ThunderOS {v}, build {b}, {len(d) >> 10} KB')
E2
$SSL pkeyutl -sign -inkey "$KEY" -rawin -in $P/update.json -out $P/update.sig; $SSL pkeyutl -verify -pubin -inkey $PEM -rawin -in $P/update.json -sigfile $P/update.sig
