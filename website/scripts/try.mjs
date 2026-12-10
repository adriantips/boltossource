// The browser build (wasm/build.sh) goes out as /try/. It isn't in git, so
// copy it in from ../build/web when it's there.
import fs from 'node:fs'
import path from 'node:path'

const root = path.resolve(import.meta.dirname, '..')
const src = path.resolve(root, '..', 'build', 'web')
const out = path.join(root, 'dist', 'try')
if (!fs.existsSync(path.join(src, 'boltos.wasm'))) {
  console.log('try: build/web missing, run wasm/build.sh first; /try skipped')
} else {
  fs.mkdirSync(out, { recursive: true })
  for (const f of ['index.html', 'boltos.js', 'boltos.wasm']) fs.copyFileSync(path.join(src, f), path.join(out, f))
  console.log(`try: boltos.wasm ${(fs.statSync(path.join(out, 'boltos.wasm')).size / 1048576).toFixed(1)} MiB`)
}
