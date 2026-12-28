// Only the refresh_fixture executable reads the controlled test clock.
import assert from 'node:assert/strict'
import {spawn} from 'node:child_process'
import {randomBytes,createHash} from 'node:crypto'
import {once} from 'node:events'
import {mkdirSync,mkdtempSync,rmSync,writeFileSync,readFileSync,unlinkSync} from 'node:fs'
import {createServer} from 'node:net'
import {tmpdir} from 'node:os'
import {resolve} from 'node:path'
import {setTimeout as delay} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/refresh_fixture.exe':'build/refresh_fixture'))
const home=mkdtempSync(resolve(tmpdir(),'cs refresh-'))
const password=randomBytes(16).toString('hex')
const initial=resolve(home,'seed'),hold=resolve(home,'hold')
const start='2025-10-28',end='2025-10-30',day='2025-10-31'
const codes=Array.from({length:2001},(_,i)=>String(i<1500?600000+i:688000+i-1500))
const listed='2020-10-01'
const members=Object.fromEntries(codes.map(c=>[c,listed]))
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
async function launch(first=false,automatic=true){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  const env=Object.fromEntries(Object.entries(process.env).filter(([key])=>!/^CS_/i.test(key)))
  Object.assign(env,{CS_HOME:home,CS_PORT:String(port),CS_PASSWORD:password,CS_AUTO_REFRESH:automatic?'1':'0',
    CS_BATCH:first?initial:'',CS_PYTHON:process.argv[3]||(win?'python':'python3')})
  child=spawn(exe,[],{cwd:resolve('tests/refresh_fixture'),env,windowsHide:true,stdio:['ignore','ignore','inherit']})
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

function set(name,text){writeFileSync(resolve(home,name),text)}
const clock=stamp=>set('test-clock.txt',stamp)
const source=mode=>set('mode',mode)
const latest=()=>api('/jobs/latest')
const observation=async()=>(await api('/jobs?page=1&page_size=1')).observation
async function wait(test){
  let state
  for(let i=0;i<150;i++){
    state=await latest()
    if(test(state))return state
    await delay(100)
  }
  throw Error(JSON.stringify(state))
}
try{
  clock(day+' 19:00:00')
  source('old')
  await launch(true)
  const stale=await wait(j=>j.status==='waiting')
  assert.equal(stale.trigger,'catchup')
  assert.equal(stale.expected_date,day)
  assert.equal(stale.actual_date,end)
  assert.equal(stale.reason,'stale')
  assert.equal(stale.next_retry_at,day+' 19:05:00')
  assert.equal(stale.market_date,end)
  assert.ok(stale.stale)
  const initialWindow=await observation()
  assert.equal(initialWindow.days,0)
  assert.equal(initialWindow.unknown,20)
  assert.equal(initialWindow.rows[0].date,end) // today's checkpoint has not been reached
  assert.equal(initialWindow.rows[0].status,'unknown') // a seed batch is not an observation
  await stop()
  await launch()
  assert.equal((await latest()).id,stale.id)
  source('transient')
  clock(day+' 19:05:00')
  const again=await wait(j=>j.attempt===2&&j.status==='waiting')
  assert.equal(again.next_retry_at,day+' 19:15:00')
  assert.equal(again.retry_of,stale.id)
  assert.equal((await api('/jobs/'+stale.id)).status,'failed')
  source('success')
  set('hold','1')
  clock(day+' 19:15:00')
  const running=await wait(j=>j.attempt===3&&j.status==='running')
  assert.equal((await api('/refreshes',{},202)).id,running.id)
  unlinkSync(hold)
  const published=await wait(j=>j.status==='success')
  assert.equal(published.market_date,day)
  assert.equal(published.counts.priced,codes.length)
  assert.equal(published.changed,true)
  assert.equal(published.stale,false)
  assert.equal(published.next_run_at,'2025-11-01 02:00:00')
  const pointer=readFileSync(resolve(home,'current.json'),'utf8')
  clock(day+' 20:05:00')
  await api('/refreshes',{},202)
  const same=await wait(j=>j.status==='success')
  assert.equal(same.changed,false)
  assert.equal(same.release_id,published.release_id)
  assert.notEqual(same.last_checked_at,same.last_published_at)
  assert.equal(pointer,readFileSync(resolve(home,'current.json'),'utf8'))
  const list=await api('/jobs?page=2&page_size=2')
  assert.equal(list.jobs.length,2)
  assert.equal(list.total,4)
  assert.equal(list.summary.on_time,1)
  assert.equal(list.summary.days,1)
  assert.equal(list.observation.days,1)
  assert.equal(list.observation.on_time,1)
  assert.equal(list.observation.unknown,19)
  assert.equal(list.observation.complete,false)
  assert.equal(list.observation.rows[0].arrived_at,day+' 19:15:00')
  assert.equal(list.observation.rows[0].release_id,published.release_id)
  assert.equal(list.observation.rows[0].delay_seconds,0)
  await api('/jobs?page=zero',undefined,422)
  await api('/jobs?page_size=101',undefined,422)
  await api('/jobs/'+same.id+'/retry',{},422)
  await api('/jobs/0000000000000000',undefined,404)
  await api('/jobs/'+stale.id+'/retry',{},422)
  source('late')
  clock('2025-11-01 02:00:00')
  const late=await wait(j=>j.phase==='late'&&j.status==='success')
  assert.equal(late.target_date,day)
  assert.equal(late.changes.added,1)
  assert.equal(late.next_run_at,'2025-11-03 18:30:00')
  assert.equal((await api('/securities/600000/history')).filings.length,0)
  await stop()
  clock('2025-11-02 18:30:00')
  await launch()
  await delay(350)
  assert.equal((await latest()).id,late.id)
  source('rate')
  clock('2025-11-03 18:30:00')
  const limited=await wait(j=>j.status==='waiting')
  assert.equal(limited.next_retry_at,'2025-11-03 18:40:00')
  await api('/refreshes',{},422)
  source('auth')
  clock('2025-11-03 18:40:00')
  const denied=await wait(j=>j.status==='failed')
  assert.equal(denied.reason,'auth')
  assert.ok(!denied.next_retry_at&&denied.retryable)
  source('badPrice')
  await api('/jobs/'+denied.id+'/retry',{},202)
  const bad=await wait(j=>j.status==='failed')
  assert.equal(bad.reason,'invalid')
  assert.equal(bad.market_date,day)
  source('corrupt')
  await api('/refreshes',{},202)
  const corrupt=await wait(j=>j.status==='failed')
  assert.equal(corrupt.current_release_id,late.current_release_id)
  await stop()
  clock('2025-11-05 19:00:00')
  source('success')
  await launch(false,false)
  await delay(300)
  assert.equal((await latest()).id,corrupt.id)
  const before=await observation()
  assert.equal(before.days,2)
  assert.equal(before.late,1)
  assert.equal(before.review,false)
  assert.equal(before.rows[0].status,'unknown') // no job or recorded gap yet on Nov 4
  assert.match(before.rows[1].reason,/采集/)
  assert.equal(before.rows[2].date,day) // the 20-session window spans months
  await api('/refreshes',{},202)
  const current=await wait(j=>j.status==='success')
  assert.deepEqual(current.gaps,['2025-11-03','2025-11-04'])
  assert.equal(current.market_date,'2025-11-05')
  assert.equal(current.auto_refresh,false)
  const gap=await observation()
  assert.equal(gap.review,true)
  assert.equal(gap.late,2)
  assert.equal(gap.rows[0].status,'missing')
  assert.match(gap.rows[0].reason,/待核/)
  const history=await api('/history/coverage?start=2025-11-03&end=2025-11-04')
  assert.equal(history.rows[0].missing,2)
  await stop()
  const file=resolve(home,'refresh-jobs.json')
  const journal=JSON.parse(readFileSync(file))
  journal.jobs[0].status='running'
  writeFileSync(file,JSON.stringify(journal))
  await launch()
  const restored=await latest()
  assert.equal(restored.id,current.id)
  assert.equal(restored.status,'success')
  source('transient')
  clock('2025-11-06 18:30:00')
  await wait(j=>j.attempt===1&&j.status==='waiting')
  clock('2025-11-06 18:35:00')
  await wait(j=>j.attempt===2&&j.status==='waiting')
  clock('2025-11-06 18:45:00')
  await wait(j=>j.attempt===3&&j.status==='waiting')
  clock('2025-11-06 19:00:00')
  const stopped=await wait(j=>j.attempt===4&&j.status==='failed')
  assert.ok(!stopped.next_retry_at&&stopped.retryable)
  clock('2025-11-06 20:00:00')
  const checked=await observation()
  assert.equal(checked.days,5)
  assert.equal(checked.on_time,2)
  assert.equal(checked.late,3)
  assert.match(checked.rows[0].reason,/网络/)
  assert.equal(checked.rows[0].delay_seconds,null)
  source('success')
  clock('2025-11-06 20:02:30')
  await api('/jobs/'+stopped.id+'/retry',{},202)
  await wait(j=>j.status==='success')
  const repaired=await observation()
  assert.equal(repaired.late,3)
  assert.equal(repaired.recovered,1)
  assert.equal(repaired.rows[0].status,'recovered')
  assert.equal(repaired.rows[0].delay_seconds,150)
  assert.match(repaired.rows[0].reason,/网络/)
  await stop()

  // A complete synthetic month, including a late recovery and a nominal
  // success with an unexplained missing price. An older failure rolls out.
  clock('2025-11-28 20:00:00')
  const sessions=Array.from({length:28},(_,i)=>'2025-11-'+String(28-i).padStart(2,'0'))
    .filter(d=>![0,6].includes(new Date(d).getUTCDay()))
  const saved=JSON.parse(readFileSync(file))
  const feed=sessions.map((d,i)=>({...published,id:i.toString(16).padStart(16,'0'),target_date:d,actual_date:d,
    started_at:d+' 18:30:00',finished_at:d+' 20:00:00',published_at:d+' 20:00:00',gaps:[]}))
  feed[0].counts={priced:2000,missing:1}
  feed[1].finished_at=feed[1].published_at=feed[1].target_date+' 20:00:01'
  feed[2].status='failed'
  feed[2].reason='stale'
  feed[3].status='failed'
  feed[3].reason='interrupted'
  writeFileSync(file,JSON.stringify({...saved,jobs:feed.concat(saved.jobs)}))
  await launch(false,false)
  const full=await observation()
  assert.equal(full.rows.length,20)
  assert.equal(full.complete,true)
  assert.equal(full.days,20)
  assert.equal(full.on_time,16)
  assert.equal(full.late,4)
  assert.equal(full.recovered,1)
  assert.match(full.rows[0].reason,/缺价/)
  assert.equal(full.rows[1].delay_seconds,1)
  assert.match(full.rows[2].reason,/来源尚未/)
  assert.match(full.rows[3].reason,/服务中断/)
  assert.equal(full.rows[19].date,'2025-11-03')
  clock('2028-01-03 20:00:00')
  assert.equal((await observation()).rows.length,0) // no extrapolation over an unverified calendar
  await stop()
  clock('2025-11-28 20:00:00')
  const unrelated={...feed[0],scope:'pilot',gaps:[sessions[1]]}
  writeFileSync(file,JSON.stringify({...saved,jobs:[unrelated],gaps:{[sessions[1]]:unrelated.id}}))
  await launch(false,false)
  const scoped=await observation()
  assert.equal(scoped.scope,'sse_a')
  assert.equal(scoped.days,0,'pilot gaps must not count against the full-market feed')
  await stop()
  console.log('PASS: daily recovery, stale close, timed retry, deduplication, holidays, disclosure cutoff, rate limit, rollback, gaps, journal, 20-session observation')
}finally{
  await stop()
  rmSync(home,{recursive:true,force:true,maxRetries:3})
}
