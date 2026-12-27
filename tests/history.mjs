// Run from the repository root. A private, synthetic SSE release and an
// offline collector shim exercise the actual HTTP server and publication path.
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import {randomBytes,createHash} from 'node:crypto'
import {once} from 'node:events'
import {mkdirSync,mkdtempSync,rmSync,writeFileSync,readFileSync,unlinkSync,existsSync} from 'node:fs'
import {createServer} from 'node:net'
import {tmpdir} from 'node:os'
import {resolve,dirname} from 'node:path'
import {setTimeout as delay} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/compoundscale.exe':'build/compoundscale'))
const home=mkdtempSync(resolve(tmpdir(),'cs history-'))
const password=randomBytes(16).toString('hex')
const initial=resolve(home,'seed'),hold=resolve(home,'hold')
const start='2025-10-28',end='2025-10-30',day='2025-10-31'
const codes=Array.from({length:2001},(_,i)=>String(i<1500?600000+i:688000+i-1500))
const listed='2020-10-01'
const members=Object.fromEntries(codes.map(c=>[c,listed]))
const release=id=>resolve(home,'releases',id+'.json')
const snapshot=id=>JSON.parse(readFileSync(release(id),'utf8'))
const part=hash=>resolve(home,'releases','parts',hash+'.json')
const seed=JSON.stringify({universe:'sse_a',complete:true,roster_date:end,as_of:end,roster_count:codes.length,
  calendar:{source:'fixture',dates:[start,'2025-10-29',end]},rosters:{[end]:{source:'fixture',members}},
  securities:codes.map(code=>({code,listed,name:code,coverage_from:end,delisted:null,
     quotes:[...(code==='600001'?[{date:'2025-09-30',close:7}]:[]),{date:end,close:10}],
     filings:[],shares:[],dividends:[]}))})
mkdirSync(initial)
writeFileSync(resolve(initial,'batch.json'),seed)
writeFileSync(resolve(initial,'manifest.json'),JSON.stringify({complete:true,codes,
  files:[{path:'batch.json',sha256:createHash('sha256').update(seed).digest('hex')}]}))

let child,url,cookie
async function api(path,body,expected=200){
  const res=await fetch(url+path,{method:body?'POST':'GET',headers:{Cookie:cookie,'Content-Type':'application/json'},
    body:JSON.stringify(body),signal:AbortSignal.timeout(10000)})
  const json=await res.json()
  assert.equal(res.status,expected,path+' '+(json.error||''))
  if(res.headers.has('set-cookie'))cookie=res.headers.get('set-cookie').split(';')[0]
  return json
}
async function launch(first){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  const env=Object.fromEntries(Object.entries(process.env).filter(([key])=>!/^CS_/i.test(key)))
  Object.assign(env,{CS_HOME:home,CS_PORT:String(port),CS_PASSWORD:password,CS_AUTO_REFRESH:'0',
    CS_BATCH:first?initial:'',CS_TEST_HISTORY:'1',CS_PYTHON:process.argv[3]||(win?'python':'python3')})
  child=spawn(exe,[],{cwd:resolve('tests/history_fixture'),env,windowsHide:true,stdio:['ignore','ignore','inherit']})
  await once(child,'spawn')
  url='http://127.0.0.1:'+port+'/api/v1'
  cookie=''
  for(let attempt=0;attempt<100;attempt++){
    if(child.exitCode!==null)throw Error('test service exited')
    try{if((await fetch(url+'/session')).status===401)break}catch{}
    await delay(100)
  }
  await api('/session',{username:'owner',password})
}
async function stop(){
  if(!child||child.exitCode!==null||child.signalCode!==null)return
  const done=once(child,'exit')
  child.kill()
  await done
}
const jobs='/history/jobs',coverage='/history/coverage'
async function waitFor(path,status){
  let state
  for(let i=0;i<200;i++){
    state=await api(path)
    if(state.status!=='running')break
    await delay(100)
  }
  assert.equal(state.status,status,JSON.stringify(state))
  return state
}
try{
  await launch(true)
  const first=await api(coverage)
  const initialManifest=snapshot(first.release_id)
  assert.equal(initialManifest.layout,'market-parts-v1')
  assert.deepEqual(Object.keys(initialManifest.quotes),['2025-09','2025-10'])
  assert(!('quotes' in initialManifest.batch.securities[0]))
  assert.deepEqual(first.rows[0].gaps,[{start,end:'2025-10-29',count:2}])
  const request={action:'start',codes:['600000'],start,end,release_id:first.release_id}
  for(const invalid of [{codes:['600000','600000']},{codes:['000001']},{release_id:'obsolete'},{end:day}])
    await api(jobs,{...request,...invalid},422)
  writeFileSync(hold,'1')
  const job=await api(jobs,request,202)
  await api(jobs,request,422)
  await api(jobs,{action:'pause',id:job.id},202)
  await waitFor(jobs,'paused')
  await stop()
  await launch(false)
  assert.equal((await api(jobs)).status,'paused')
  await api(jobs,{action:'resume',id:job.id},202)
  await api('/refreshes',{},202)
  await waitFor('/jobs/latest','success')
  unlinkSync(hold)
  const published=await waitFor(jobs,'success')
  const latest=await api(coverage)
  assert.equal(latest.release_id,published.release_id)
  assert.equal(latest.as_of,day)
  assert.equal(latest.rows[0].missing,0)
  assert.equal(latest.rows[1].missing,2)
  assert.equal(latest.rows[0].filings,1)
  assert.equal(latest.rows[0].unverified,1)
  const detail=await api('/securities/600000/history')
  assert.deepEqual(detail.history.map(q=>q.close),[8,9,10,11])
  assert.equal(detail.history[0].pe,80)
  assert.equal(detail.history[0].dps_yield,2.5)
  const currentManifest=snapshot(latest.release_id)
  assert.equal(currentManifest.quotes['2025-09'],initialManifest.quotes['2025-09'])
  assert.notEqual(currentManifest.quotes['2025-10'],initialManifest.quotes['2025-10'])
  assert.equal(currentManifest.rosters[end],initialManifest.rosters[end])
  assert.equal(currentManifest.records['6001'],initialManifest.records['6001'])
  assert.notEqual(currentManifest.records['6000'],initialManifest.records['6000'])
  const original=coverage+'?release_id='+first.release_id
  assert.equal((await api(original)).rows[0].missing,2)
  // Corrupt only a superseded month in this isolated test directory. Its
  // digest must fail without changing the active release.
  const oldMonth=part(initialManifest.quotes['2025-10'])
  const saved=readFileSync(oldMonth)
  try{
    writeFileSync(oldMonth,'{}')
    await api(original,undefined,500)
    assert.equal((await api(coverage)).release_id,latest.release_id)
  }finally{writeFileSync(oldMonth,saved)}
  // A V1.0 release stored a full batch. Replaying it must yield the same
  // release ID and results as the partitioned copy.
  writeFileSync(release(first.release_id),JSON.stringify({
    source:initialManifest.source,updated_at:initialManifest.updated_at,batch:JSON.parse(seed)}))
  assert.deepEqual(await api(original),first)
  const retry={...request,release_id:latest.release_id}
  await api(jobs,retry,202)
  assert.equal((await waitFor(jobs,'success')).release_id,latest.release_id)
  await api(jobs,{...retry,codes:['600002']},202)
  await waitFor(jobs,'failed')
  assert.equal((await api(coverage)).release_id,latest.release_id)
  await api(jobs,{...retry,codes:['600001','600002','600003']},202)
  const partial=await waitFor(jobs,'partial')
  assert.equal(partial.failed,1)
  const last=await api(coverage)
  assert.equal(last.rows[1].missing,0)
  assert(last.rows[2].fail_reason)
  assert.equal(last.rows[2].missing,2)
  assert.equal(last.rows[3].missing,0)
  assert.equal(last.rows[3].suspended,1)
  assert.deepEqual((await api('/securities/600003/history')).history.map(q=>q.close),[8,null,10,11])
  await stop()
  await launch(false)
  assert.equal((await api(coverage)).release_id,partial.release_id)
  assert.deepEqual((await api('/securities/600001/history')).history.map(q=>q.close),[7,8,9,10,11])
  console.log('PASS: coverage, authenticated jobs, pause, restart, concurrent refresh, shard reuse, corruption, legacy replay, idempotence, failure and partial publication')
}finally{
  if(existsSync(hold))unlinkSync(hold)
  await stop()
  if(dirname(home)===resolve(tmpdir())&&home.startsWith(resolve(tmpdir(),'cs history-')))
    rmSync(home,{recursive:true,force:true})
}
