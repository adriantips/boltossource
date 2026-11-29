#!/usr/bin/env bash
# Uploads the Firefox machine to boltos.dev. The "current version" list goes up
# last, so no Mini ever sees a half-uploaded release.
#
#     bash mini/firefox/publish.sh [--dry-run]
#
# No Microsoft fonts in the image (their licence says no); each Mini fetches them itself.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/build/mini/firefox"
BUCKET=boltos-packages
for f in Image root.sqfs version; do [ -f "$OUT/$f" ] || { echo "ERROR: $OUT/$f missing -- run make-image.sh"; exit 1; }; done
FX=$(sed -n 's/.* \([0-9][0-9.]*\).*/\1/p' "$OUT/version")
V="$FX-$(date -u +%Y%m%d)"
LIST="$OUT/firefox.json"
{
    printf '{"version":"%s","firefox":"%s","files":[' "$V" "$FX"
    sep=""
    for f in Image root.sqfs; do
        size=$(wc -c < "$OUT/$f" | tr -d ' ')
        sha=$(shasum -a 256 "$OUT/$f" | cut -d' ' -f1)
        name="fx/$f"
        printf '%s{"name":"%s","url":"https://boltos.dev/pkg/firefox/%s/%s","size":%s,"sha256":"%s"}' "$sep" "$name" "$V" "$f" "$size" "$sha"
        sep=","
    done
    printf ']}\n'
} > "$LIST"
cat "$LIST"
[ "${1:-}" = --dry-run ] && exit 0
export PATH="$ROOT/build/.tools/env/bin:$PATH"
cd "$ROOT/website"
for f in Image root.sqfs; do
    npx wrangler r2 object put "$BUCKET/firefox/$V/$f" --file "$OUT/$f" --remote
done
npx wrangler r2 object put "$BUCKET/firefox/firefox.json" --file "$LIST" --content-type application/json \
    --cache-control "no-cache" --remote
echo "published Firefox $V: https://boltos.dev/pkg/firefox/firefox.json"
