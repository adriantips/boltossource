// The upload tool stops at 300 MB, so big images sit there in pieces, with a KEY.parts that says { size, tag, parts: [{ key, size }] }
async function pieces(request, env, ctx, list) {
  const headers = { 'content-type': 'application/octet-stream', 'cache-control': 'public, max-age=300', 'accept-ranges': 'bytes', etag: `"${list.tag}"` }
  const m = /^bytes=(\d+)-(\d*)$/.exec(request.headers.get('range') || ''), same = request.headers.get('if-range')
  const cut = m && (!same || same === headers.etag)
  const start = cut ? Number(m[1]) : 0, end = cut && m[2] ? Math.min(Number(m[2]), list.size - 1) : list.size - 1
  if (start >= list.size || end < start)
    return new Response(null, { status: 416, headers: { 'content-range': `bytes */${list.size}` } })
  if (cut) headers['content-range'] = `bytes ${start}-${end}/${list.size}`
  headers['content-length'] = String(end - start + 1)
  const status = cut ? 206 : 200
  if (request.method === 'HEAD') return new Response(null, { status, headers })
  const { readable, writable } = new FixedLengthStream(end - start + 1)
  ctx.waitUntil((async () => {
    let at = 0
    for (const p of list.parts) {
      const a = Math.max(start - at, 0), z = Math.min(end - at, p.size - 1)
      if (a <= z) await (await env.PKG.get(p.key, { range: { offset: a, length: z - a + 1 } })).body.pipeTo(writable, { preventClose: true })
      at += p.size
    }
    await writable.close()
  })().catch((e) => writable.abort(e).catch(() => {})))
  return new Response(readable, { status, headers })
}

async function r2file(request, env, key, ctx) {
  if (!key || key.includes('..')) return new Response('Not found', { status: 404 })
  const type = key.endsWith('.json') ? 'application/json; charset=utf-8' : 'application/octet-stream'
  const cache = /\.(json|sig)$/.test(key) ? 'public, max-age=60' : 'public, max-age=86400'
  const cors = key.endsWith('.json') ? { 'access-control-allow-origin': '*' } : {}
  const head = await env.PKG.head(key)
  if (!head) {
    const list = await env.PKG.get(key + '.parts')
    return list ? pieces(request, env, ctx, await list.json()) : new Response('Not found', { status: 404 })
  }
  const size = head.size
  const headers = { 'content-type': type, 'cache-control': cache, 'accept-ranges': 'bytes', etag: head.httpEtag, ...cors }
  const m = /^bytes=(\d+)-(\d*)$/.exec(request.headers.get('range') || '')
  if (m) {
    const start = Number(m[1]), end = m[2] ? Math.min(Number(m[2]), size - 1) : size - 1
    if (start >= size || end < start)
      return new Response(null, { status: 416, headers: { 'content-range': `bytes */${size}` } })
    headers['content-range'] = `bytes ${start}-${end}/${size}`
    headers['content-length'] = String(end - start + 1)
    if (request.method === 'HEAD') return new Response(null, { status: 206, headers })
    const obj = await env.PKG.get(key, { range: { offset: start, length: end - start + 1 } })
    return new Response(obj.body, { status: 206, headers })
  }
  headers['content-length'] = String(size)
  if (request.method === 'HEAD') return new Response(null, { headers })
  const obj = await env.PKG.get(key)
  return new Response(obj.body, { headers })
}

export default {
  async fetch(request, env, ctx) {
    const url = new URL(request.url)
    if (url.pathname.startsWith('/pkg/')) return r2file(request, env, decodeURIComponent(url.pathname.slice(5)), ctx)
    if (url.pathname.startsWith('/update/'))
      return r2file(request, env, 'update/' + decodeURIComponent(url.pathname.slice(8)))
    // ThunderOS asks here for updates. Without a file name it's the page about it
    if (/^\/thunder\/[\w.-]+\.(json|sig|xz)$/.test(url.pathname)) return r2file(request, env, url.pathname.slice(1))
    if (!url.pathname.startsWith('/dl/')) return env.ASSETS.fetch(request)

    const name = decodeURIComponent(url.pathname.slice(4))
    const m = await env.ASSETS.fetch(new URL('/dl/manifest.json', url))
    const file = m.ok ? (await m.json())[name] : undefined
    if (!file) return new Response('Not found', { status: 404 })

    const headers = {
      'content-type': 'application/octet-stream',
      'content-disposition': `attachment; filename="${name}"`,
      'content-length': String(file.size),
      'cache-control': 'public, max-age=3600',
    }
    if (request.method === 'HEAD') return new Response(null, { headers })

    const { readable, writable } = new FixedLengthStream(file.size)
    ctx.waitUntil((async () => {
      for (const part of file.parts) {
        const r = await env.ASSETS.fetch(new URL(`/dl/${part}`, url))
        await r.body.pipeTo(writable, { preventClose: true })
      }
      await writable.close()
    })())
    return new Response(readable, { headers })
  },
}
