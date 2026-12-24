#!/bin/bash
# Puts what mkiso.sh and release.sh made on boltos.dev. publish.sh gets it ready in $TH_OUT/up and looks at it, publish.sh go sends it.
set -e
cd "$(dirname "$0")/../.."; O=${TH_OUT:-build/thunder}; U=$O/up; B=$(cut -d' ' -f2 $O/update/info)
[ -f $O/pub/update.json ] && grep -q "\"build\": $B," $O/pub/update.json || { echo "run root/release.sh first"; exit 1; }
mkdir -p $U; rm -f $U/*
for n in thunderos thunderos-usb; do split -b 250m $O/$n.iso $U/$n-$B.iso.; python3 - $U $n $B $O/$n.iso <<'P'
import glob, hashlib, json, os, sys
u, n, b, iso = sys.argv[1:]; p = sorted(glob.glob(f'{u}/{n}-{b}.iso.*')); h = hashlib.sha256()
for f in p: h.update(open(f, 'rb').read())
assert h.hexdigest() == hashlib.sha256(open(iso, 'rb').read()).hexdigest(), 'the pieces are not the whole'
json.dump({'size': os.path.getsize(iso), 'tag': h.hexdigest()[:32], 'parts': [{'key': 'thunder/' + os.path.basename(f), 'size': os.path.getsize(f)} for f in p]}, open(f'{u}/{n}.iso.parts', 'w')); print(h.hexdigest(), n + '.iso')
P
done
cp $O/pub/*-$B.tar.xz $O/pub/update.json $O/pub/update.sig $U/; ls -l $U | awk 'NR > 1 { print $5, $NF }'
[ "$1" = go ] || { echo "ready, nothing sent"; exit; }
put() { (cd website && npx --yes wrangler r2 object put "boltos-packages/thunder/$1" --file "$OLDPWD/$U/$1" --remote); }
# What points at something goes up after it, so nobody ever gets half a release
for f in $U/*.iso.a? $U/*.tar.xz $U/*.parts $U/update.sig $U/update.json; do put "$(basename $f)"; done
(cd website && npm run build && npx --yes wrangler deploy)
