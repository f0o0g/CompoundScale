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
// Pin the last known open day of this synthetic market. The integration
// test runs independently of today's Shanghai trading schedule.
writeFileSync(resolve(home,'trading-calendar.json'),JSON.stringify({
  source:'offline test exchange',start,end:'2034-12-31',dates:[start,'2025-10-29',end,day]
}))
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
  const archive='/saved-screens'
  assert.equal((await fetch(url+archive)).status,401)
  assert.deepEqual(first.roster_gaps,[start,'2025-10-29'])
  const metrics=Object.fromEntries(['pe','pb','yield','dps_yield','roe','roic','fcf','debt_ratio',
    'cash_conversion_5y','interest_coverage'].map(k=>[k,{op:'≥',value:k==='pe'?5:''}]))
  const filters={metrics,board:'main',industry:'',query:'600',only_favorites:true,favorites:['600000','600001','688000'],
    status:3,sort:'code',direction:-1,finance_view:true,page_size:50}
  const draft={name:'收盘时点 · 缺利润',date:end,release_id:first.release_id,basis:'rolling',view:'a',universe:'all',
    codes:['600001','600000'],filters}
  for(const invalid of [{codes:['600000']},{codes:['600000','600001']},{codes:['600001','600001']},
    {filters:{...filters,status:9}},{date:'2099-01-01'},{release_id:''},{name:'   '},{name:'测'.repeat(61)}])
    await api(archive,{...draft,...invalid},422)
  const recorded=await api(archive,draft)
  const item=archive+'/'+recorded.id
  assert.equal(recorded.count,2)
  assert.deepEqual((await api(archive)).screens,[recorded])
  const empty=await api(archive,{...draft,name:'无命中',filters:{...filters,status:1},codes:[]})
  assert.equal(empty.count,0)
  const originalResult=await api(item)
  assert.deepEqual(originalResult.filters,filters)
  assert.deepEqual(originalResult.rows.map(r=>[r.code,r.close,r.pe]),[['600001',10,null],['600000',10,null]])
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
  const paused=resolve(home,'batches',job.id,'pause')
  assert.ok(existsSync(paused))
  await stop()
  await launch(false)
  assert.equal((await api(jobs)).status,'paused')
  await api(jobs,{action:'resume',id:job.id},202)
  assert.ok(!existsSync(paused))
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
  assert.equal(latest.rows[0].pending_dividends.length,1)
  assert.deepEqual(await api(item),originalResult)
  const audit='/securities/600000/disclosures'
  assert.equal((await api(audit+'?date='+end+'&release_id='+recorded.release_id)).filings.length,0)
  assert.equal((await api(audit)).filings.length,1)
  await api(audit+'?date=2025-10-25',undefined,422)
  // Recompute against the locked release after restart and a new publication.
  assert.equal((await api(archive,draft)).count,2)
  await api(archive,{...draft,release_id:latest.release_id},422)
  const recomputed=await api(archive,{...draft,release_id:latest.release_id,codes:['600001']})
  assert.equal(recomputed.count,1)
  const detail=await api('/securities/600000/history')
  assert.deepEqual(detail.history.map(q=>q.close),[8,9,10,11])
  assert.equal(detail.history[0].pe,80)
  assert.equal(detail.history[0].dps_yield,2.5)
  // Research launched from a saved screen must stay on its historical release.
  // The newer batch added prices for start and a later trading day.
  const release_id=first.release_id
  const stats='/research/statistics',code='600000'
  const info=await api(stats+'?code='+code+'&release_id='+release_id)
  assert.equal(info.release_id,release_id)
  assert.equal(info.dates.at(-1),end)
  assert.equal((await api(stats+'?code='+code)).dates.at(-1),day)
  const priorFacts=await api('/research/evidence?code='+code+'&date='+start+'&release_id='+release_id)
  assert.equal(priorFacts.release_id,release_id)
  assert.deepEqual(priorFacts.dates,info.dates)
  const form=new FormData()
  form.append('file',new Blob(['600000 营业收入 123 亿元']),'sample.txt')
  const upload=await fetch(url+'/documents',{method:'POST',body:form,headers:{Cookie:cookie}})
  assert.equal(upload.status,200)
  const extract={action:'extract',code,source:'report',date:start,period:'2024-12-31',unit:'元',id:(await upload.json()).id}
  const oldDraft=await api(stats,{...extract,release_id})
  assert.equal(oldDraft.release_id,release_id)
  assert.equal(oldDraft.price,null)
  await api(stats,{...extract,release_id:'missing'},422)
  assert.equal((await api(stats+'?code='+code)).draft.id,oldDraft.id)
  const newDraft=await api(stats,extract)
  assert.equal(newDraft.release_id,latest.release_id)
  assert.equal(newDraft.price,8)
  const study={code:'600900',cutoff:end,year:2025,quarters:3,skill_id:'hydro',industry_mode:0,release_id}
  const linked=await api('/research',study)
  assert.equal(linked.release_id,release_id)
  assert.equal((await api('/research/'+linked.id)).release_id,release_id)
  await api('/research',{...study,cutoff:day},422)
  await api('/research',{...study,release_id:'missing'},422)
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
    assert.deepEqual(await api(item),originalResult)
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
  assert.deepEqual(await api(item),originalResult)
  const removed=await fetch(url+item,{method:'DELETE',headers:{Cookie:cookie}})
  assert.equal(removed.status,200)
  await api(item,undefined,404)
  assert.equal((await api(archive)).screens.length,3)
  assert.deepEqual((await api('/securities/600001/history')).history.map(q=>q.close),[7,8,9,10,11])
  console.log('PASS: coverage, authenticated jobs, pause, restart, concurrent refresh, shard reuse, corruption, legacy replay, saved filters, disclosure audit, idempotence, failure and partial publication')
}finally{
  if(existsSync(hold))unlinkSync(hold)
  await stop()
  if(dirname(home)===resolve(tmpdir())&&home.startsWith(resolve(tmpdir(),'cs history-')))
    rmSync(home,{recursive:true,force:true,maxRetries:5})
}
