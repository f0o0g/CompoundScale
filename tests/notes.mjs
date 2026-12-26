// Run from the repository root with: node tests/notes.mjs [path/to/compoundscale]
// Uses only a disposable owner, a private data directory and the bundled sample.
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import {randomBytes} from 'node:crypto'
import {once} from 'node:events'
import {mkdtempSync, rmSync} from 'node:fs'
import {createServer} from 'node:net'
import {tmpdir} from 'node:os'
import {resolve} from 'node:path'
import {setTimeout as delay} from 'node:timers/promises'

const exe = resolve(process.argv[2] || (process.platform === 'win32' ? 'build/compoundscale.exe' : 'build/compoundscale'))
const password = randomBytes(24).toString('hex')
const home = mkdtempSync(resolve(tmpdir(), 'cs-notes-'))
let child, base, cookie

async function start() {
  const probe = createServer().listen(0, '127.0.0.1')
  await once(probe, 'listening')
  const port = probe.address().port
  await new Promise(resolveClose => probe.close(resolveClose))
  base = 'http://127.0.0.1:' + port + '/api/v1'
  cookie = ''
  const env = Object.fromEntries(Object.entries(process.env).filter(([key]) => !/^CS_/i.test(key)))
  Object.assign(env, {
    CS_HOME: home, CS_PORT: String(port), CS_PASSWORD: password, CS_HTTPS: '0',
    CS_BATCH: resolve('samples/real'), CS_AUTO_REFRESH: '0', CS_DATABASE_URL: '',
    CS_DEEPSEEK_KEY: '', CS_PYTHON: resolve(home, 'no-collector')
  })
  child = spawn(exe, [], {env, windowsHide: true, stdio: ['ignore','ignore','inherit']})
  await once(child, 'spawn')
  for (let attempt = 0; attempt < 100; attempt++) {
    if (child.exitCode !== null || child.signalCode !== null) throw Error('Notes server exited before startup')
    try {
      const r = await fetch(base + '/session', {redirect: 'error', signal: AbortSignal.timeout(1000)})
      await r.text()
      if (r.status === 401) return
    } catch {}
    await delay(100)
  }
  throw Error('Temporary notes server did not start')
}

async function stop() {
  if (!child?.pid || child.exitCode !== null || child.signalCode !== null) return
  const done = once(child, 'exit')
  child.kill()
  await done
}

async function request(path, method = 'GET', body, expected = 200, session = '') {
  assert(child?.pid && child.exitCode === null && child.signalCode === null, 'Temporary server is not running')
  const response = await fetch(base + path, {
    method, redirect: 'error', signal: AbortSignal.timeout(5000),
    headers: {'Content-Type': 'application/json', ...(session ? {Cookie: session} : {})},
    body: JSON.stringify(body)
  })
  const text = await response.text()
  assert.equal(response.status,expected,method + ' ' + path + ' returned ' + response.status)
  if (path === '/session' && method === 'POST' && response.ok) {
    cookie = response.headers.get('set-cookie')?.split(';')[0]
    assert(cookie, 'Login did not return an owner session')
  }
  return response.ok && text ? JSON.parse(text) : text
}
async function login() {
  const owner = await request('/session','POST',{username:'owner',password})
  assert.equal(owner.can_manage_notes,true)
  const session = await request('/session','GET',undefined,200,cookie)
  assert.equal(session.can_manage_notes,true)
}
const admin = (suffix = '', method = 'GET', body, status = 200) =>
  request('/admin/notes' + suffix, method, body, status, cookie)
const front = (id, status = 200) => request(id ? '/notes/' + id : '/notes','GET',undefined,status,cookie)
const draft = {title:'学习笔记 · 安全边际', category:'learning', content:'## 未发布\n仅供本人校对。', status:'draft', format:'markdown'}
const essay = {title:'杂谈 · 周末散步', category:'essay', content:'河面无风。\n第二行原样保留。', status:'published', format:'text'}

try {
  await start()
  await request('/notes','GET',undefined,401)
  await request('/notes','POST',essay,401)
  await request('/admin/notes','GET',undefined,401)
  await request('/admin/notes','POST',draft,401)
  await request('/session','POST',{username:'visitor',password},401)
  await login()
  await admin('', 'POST', {...draft,category:'other'},422)
  await admin('', 'POST', {...draft,content:''},422)
  await admin('', 'POST', {...draft,content:' \t\n'},422)
  const first = await admin('', 'POST', draft, 201)
  assert(first.id && Number.isInteger(first.version))
  const id = encodeURIComponent(first.id)
  const path = '/' + id
  const privatePath = '/admin/notes' + path
  const readerPath = '/notes' + path
  const article = {...draft, content:'## 公开版\n先核对现金流，再讨论估值。', status:'published', version:first.version}

  // A browser without the owner cookie must neither read nor mutate draft data.
  for (const [method, body] of [['GET'], ['PUT',article], ['DELETE',{version:first.version}]]) {
    await request(privatePath,method,body,401)
    await request(readerPath,method,body,401)
  }
  await admin(path,'PUT',draft,422)
  await admin(path,'DELETE',{},422)
  assert.equal((await admin(path)).content,draft.content)
  const hidden = await front(id,404)
  assert(!hidden.includes(draft.content) && !hidden.includes(draft.title))
  assert(!(await front()).notes.some(n => n.id === first.id))

  const second = await admin('', 'POST', essay, 201)
  assert(second.id && second.id !== first.id && Number.isInteger(second.version))
  const essayId = encodeURIComponent(second.id)
  const listing = (await front()).notes
  assert(listing.some(n => n.id === second.id && n.category === 'essay'))
  assert(!listing.some(n => n.id === first.id))
  assert.equal((await front(essayId)).content,essay.content)
  const all = (await admin()).notes
  assert(all.some(n => n.id === first.id && n.status === 'draft'))
  assert(all.some(n => n.id === second.id && n.status === 'published'))

  // Even a logged-in owner must publish from the admin endpoint.
  await request('/notes','POST',essay,405,cookie)
  await request(readerPath,'PUT',article,405,cookie)
  await request(readerPath,'DELETE',{version:first.version},405,cookie)
  await admin(path,'PUT',article)
  const published = await admin(path)
  assert(Number.isInteger(published.version) && published.version > first.version)
  assert.equal(published.status,'published')
  assert.equal((await front(id)).content,article.content)
  assert((await front()).notes.some(n => n.id === first.id && n.category === 'learning'))
  await admin(path,'PUT',{...draft,version:first.version},409)
  await admin(path,'DELETE',{version:first.version},409)
  assert.equal((await front(id)).content,article.content, 'A stale write changed a published article')

  await stop()
  await start()
  await request(readerPath,'GET',undefined,401)
  await request(privatePath,'GET',undefined,401)
  await login()
  assert.equal((await front(id)).content,article.content)
  assert.equal((await admin(path)).version,published.version)
  await admin(path,'PUT',{...draft,version:published.version})
  const reverted = await admin(path)
  assert.equal(reverted.status,'draft')
  assert(reverted.version > published.version)
  assert(!(await front()).notes.some(n => n.id === first.id))
  await front(id,404)
  await admin(path,'DELETE',{version:reverted.version})
  await admin('/'+essayId,'DELETE',{version:second.version})
  await front(essayId,404)
  assert(!(await admin()).notes.some(n => n.id === first.id || n.id === second.id))
  assert(!(await front()).notes.some(n => n.id === first.id || n.id === second.id))
  await request('/session','DELETE',undefined,200,cookie)
  await admin('','GET',undefined,401)
  await front(undefined,401)
  console.log('PASS: private notes, owner permissions, draft privacy, read-only reader API, validation, learning and essay, publish, stale changes, restart, unpublish, delete, logout')
} finally {
  await stop()
  rmSync(home,{recursive:true,force:true,maxRetries:3,retryDelay:100})
}
