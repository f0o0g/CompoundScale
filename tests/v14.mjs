// Offline, owner-only source comparison. The service never sees live credentials or a user's data directory.
import assert from 'node:assert/strict'
import {spawn,spawnSync} from 'node:child_process'
import {randomBytes} from 'node:crypto'
import {once} from 'node:events'
import {mkdtempSync,readFileSync,rmSync} from 'node:fs'
import {createServer} from 'node:net'
import {tmpdir} from 'node:os'
import {dirname,resolve} from 'node:path'
import {setTimeout as wait} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/compoundscale.exe':'build/compoundscale'))
const env=Object.fromEntries(Object.entries(process.env).filter(([k])=>!/^CS_/i.test(k)))
const home=mkdtempSync(resolve(tmpdir(),'cs-v14-'))
const password=randomBytes(16).toString('hex')
const trial='/source-trial',watch='/portfolio/watch',ledger='/portfolio/ledger'
const code='600900',date='2025-10-31',previous='2025-10-30'
let server,origin,cookie

function convert(name='example'){
  const output=resolve(home,name+'.json')
  const proc=spawnSync(process.argv[3]||(win?'python':'python3'),['-X','utf8','-m','collector.source_trial',
    '--input','samples/source-trial/'+name+'.json','--output',output],{env,encoding:'utf8',windowsHide:true})
  assert.equal(proc.status,0,proc.stderr)
  return JSON.parse(readFileSync(output,'utf8'))
}

async function api(path,body,expected=200,from=origin){
  const res=await fetch(origin+'/api/v1'+path,{method:body?'POST':'GET',body:JSON.stringify(body),
    headers:{Origin:from,Cookie:cookie,'Content-Type':'application/json'},signal:AbortSignal.timeout(60000)})
  const data=await res.json()
  assert.equal(res.status,expected,path+' '+(data.error||''))
  if(res.headers.has('set-cookie'))cookie=res.headers.get('set-cookie').split(';')[0]
  return data
}
async function start(reopen=false,fullBatch=''){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  origin='http://127.0.0.1:'+port
  cookie=''
  server=spawn(exe,[],{env:{...env,CS_PORT:String(port),CS_HOME:resolve(home,fullBatch?'full':'instance'),CS_PASSWORD:password,
    CS_AUTO_REFRESH:'0',CS_BATCH:reopen?'':resolve(fullBatch||'samples/real'),CS_CLOUD:reopen?'1':'0',
    CS_PYTHON:resolve(home,'no-collector')},windowsHide:true,stdio:['ignore','ignore','inherit']})
  await once(server,'spawn')
  for(let n=0;n<450;n++){
    if(server.exitCode!==null)throw Error('Isolated service stopped')
    try{if((await fetch(origin+'/api/v1/session')).status===401)break}catch{}
    await wait(100)
  }
  await api(trial,undefined,401)
  await api(trial,{},401)
  await api('/session',{username:'owner',password})
}
async function stop(){
  if(!server||server.exitCode!==null||server.signalCode!==null)return
  const done=once(server,'exit')
  server.kill()
  await done
}

async function seed(release_id){
  const add=async(path,values)=>api(path,{action:'add',code,release_id,revision:(await api(path)).revision,...values})
  const book=await add(watch,{buy:100})
  assert.equal(book.unread,1)
  assert.equal(book.alerts.length,1)
  const positions=await add(ledger,{kind:'buy',date:previous,shares:100,price:20,fee:5})
  assert.equal(positions.positions[0].shares,100)
  const research=await api('/research',{kind:'lens',code,cutoff:previous,year:2025,skill_id:'buffett',
    thesis:'来水变化是否影响派现？',release_id,card_ids:['dividend']})
  assert.equal(research.status,'draft')
  const metrics=Object.fromEntries(['pe','pb','yield','dps_yield','roe','roic','fcf','debt_ratio',
    'cash_conversion_5y','interest_coverage'].map(k=>[k,{op:'≥',value:''}]))
  const filters={metrics,board:'',industry:'',query:'',only_favorites:true,favorites:[code],status:0,
    sort:'code',direction:1,finance_view:false,page_size:10}
  const saved=await api('/saved-screens',{name:'原版重放',date:previous,release_id,basis:'rolling',
    view:'a',universe:'all',filters,codes:[code]})
  return async()=>{
    const archive=await api('/saved-screens/'+saved.id)
    const replay=await api('/screens?date='+archive.date+'&release_id='+archive.release_id)
    assert.equal(archive.release_id,release_id)
    assert.deepEqual(archive.codes,replay.rows.map(r=>r.code))
    assert.deepEqual(archive.rows,replay.rows)
    return {archive,replay,latest:await api('/screens'),watch:await api(watch),ledger:await api(ledger),
      research:await api('/research/'+research.id),budget:await api('/budget'),jobs:(await api('/jobs')).total,
      pointer:readFileSync(resolve(home,'instance/current.json'),'utf8')}
  }
}

try{
  const candidate=convert()
  const vendor=convert('tushare')
  const denied=spawnSync(exe,['--source-trial','samples/real',previous,'all',resolve(home,'tushare.json')],
    {env,encoding:'utf8',windowsHide:true})
  assert.equal(denied.status,1)
  assert.equal(denied.stdout,'')
  assert.match(denied.stderr,/导出许可/)
  await start()
  const {release_id,dates,cloud}=await api(trial)
  assert.deepEqual(dates,[previous,date])
  assert.equal(cloud,false)
  const snapshot=await seed(release_id)
  const before=await snapshot()
  const base={release_id,date,sample:'20'}
  const compare={...base,candidate}
  const request={...compare,drill:'operations',confirmed:true}
  const restrictions=terms=>({...compare,candidate:{...candidate,terms:{...candidate.terms,...terms}}})
  await api(trial,request,403,'https://invalid.example')
  await api(trial,{...request,confirmed:false},422)
  await api(trial,{...compare,release_id:'000000000000000000000000'},422)
  await api(trial,restrictions({personal:false}),422)
  await api(trial,restrictions({retention:null}),422)
  await api(trial,{...compare,candidate:{...candidate,units:{...candidate.units,price:'USD/share'}}},422)
  await api(trial,{...compare,candidate:{...candidate,securities:candidate.securities.concat(candidate.securities)}},422)
  const baseline=await api(trial,base)
  assert.equal(baseline.provider,'')
  assert.equal(baseline.count,1)
  const earlier=await api(trial,{...compare,date:previous})
  const exported={...base,candidate:vendor}
  const prior=await api(trial,{...exported,date:previous})
  assert.equal(prior.terms.export,false)
  assert(prior.rows.some(r=>r.field==='close'&&r.status==='same'&&r.candidate===28.47))
  assert(!prior.rows.some(r=>r.field==='profit'&&r.candidate!==null))
  assert((await api(trial,exported)).rows.some(r=>r.field==='profit'&&r.candidate===28192874494.95))
  assert(earlier.rows.some(r=>r.field==='close'&&r.status==='conflict'&&r.base===28.47&&r.candidate===28.46))
  assert(!earlier.rows.some(r=>r.group==='operations'&&r.status==='added'))
  const report=await api(trial,request)
  assert.equal(report.release_id,release_id)
  assert.equal(report.count,1)
  assert.equal(report.provider,candidate.provider)
  assert.deepEqual(report.originals,candidate.originals)
  assert(report.rows.some(r=>r.field==='generation'&&r.status==='added'&&r.candidate===2000))
  const {drill}=report
  assert.equal(drill.group,'operations')
  assert.notEqual(drill.activated_digest,drill.before.digest)
  assert(drill.metrics.every(m=>m.base===m.candidate))
  assert.equal(report.history.sessions,2)
  assert.equal(report.history.candidate.roster_days,1)
  assert.equal(report.history.candidate.priced,1)
  assert.equal(earlier.history.candidate.roster_days,0)
  assert(drill.switched>0)
  assert.equal(drill.restored,true)
  assert.equal(new Set(drill.failures.map(f=>f.reason)).size,3)
  assert(drill.failures.every(f=>f.restored===true&&Number.isInteger(f.missing)&&f.missing>=0))
  assert.deepEqual(await snapshot(),before)
  await stop()

  // Simulate a cloud deployment locally. Reload only from the saved release.
  await start(true)
  assert.equal((await api(trial)).cloud,true)
  await api(trial,restrictions({cloud:false}),422)
  await api(trial,exported,422)
  assert.deepEqual((await api(trial,request)).rows,report.rows)
  assert.deepEqual(await snapshot(),before)
  console.log('PASS: V1.4 offline comparison, rights, cutoff, rollback, saved screens, alerts, holdings and private research after restart')
  if(process.argv[4]){
    await stop()
    await start(false,process.argv[4])
    const screen=await api('/screens')
    const selection={release_id:screen.release_id,date:screen.date,sample:'all'}
    const full=await api(trial,selection)
    assert.equal(full.active,screen.rows.length)
    const h=full.history.base
    assert.equal(h.member_sessions,h.priced+h.suspended+h.untraded+h.missing)
    if(h.roster_days===1&&screen.coverage_complete)assert.equal(h.member_sessions,full.active)
    for(const key of ['pe','pb','yield']){
      const metric=full.metrics.find(m=>m.field===key)
      assert.equal(metric.total,screen.rows.length)
      assert.equal(metric.base,screen.status_counts[key].valid)
      assert.equal(metric.missing,screen.status_counts[key].missing)
      assert.equal(metric.na,screen.status_counts[key].na)
      assert.equal(metric.lost,0)
    }
    const close=new Map(full.rows.filter(r=>r.field==='close').map(r=>[r.code,r.base]))
    for(const row of screen.rows)assert.equal(close.get(row.code),row.close)
    assert.deepEqual(await api('/screens'),screen)
    console.log('PASS: full HTTP report, matching official close, PE, PB and strict yield',full.release_id,full.active,full.rows.length)
  }
}finally{
  await stop()
  if(dirname(home)===resolve(tmpdir())&&home.startsWith(resolve(tmpdir(),'cs-v14-')))
    rmSync(home,{recursive:true,force:true,maxRetries:5})
}
