// Exercise the complete owner workflow in a temporary directory. The fixture
// has no provider credentials, no real holdings and no scheduled refreshes.
import assert from 'node:assert/strict'
import {createHash,randomBytes} from 'node:crypto'
import {spawn,spawnSync} from 'node:child_process'
import {mkdtempSync,writeFileSync,readFileSync,mkdirSync,cpSync,rmSync} from 'node:fs'
import {createServer} from 'node:net'
import {once} from 'node:events'
import {tmpdir} from 'node:os'
import {resolve,dirname} from 'node:path'
import {setTimeout as wait} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/compoundscale.exe':'build/compoundscale'))
const env=Object.fromEntries(Object.entries(process.env).filter(([k])=>!/^CS_/i.test(k)))
const root=mkdtempSync(resolve(tmpdir(),'cs-v15-')),batch=resolve(root,'synthetic')
const password=randomBytes(18).toString('hex')
const date='2025-10-31',annual='2024-12-31',q3='2025-09-30'
const close=(n,expected)=>assert(Math.abs(n-expected)<1e-8,n+' != '+expected)
function fixture(){
  const securities=['600900','601600'].map((code,i)=>{
    const facts=(period,pub)=>({period,pub,revenue:(i?1550:640)*1e8,net_profit:(i?120:250)*1e8,
      profit:(i?85:240)*1e8,eps:null,source:'隔离验收'})
    // The half-year report arrives after the cutoff. Its period can be
    // selected for manual entry, but it must not be labelled as available.
    const earnings=[facts(q3,date+' 14:59:00'),facts(annual,'2025-03-01'),facts('2025-06-30',date+' 15:00:01')]
    return {code,name:i?'中国铝业':'长江电力',industry:i?'铝业':'水电',has_h:!!i,
      listed:i?'2007-04-30':'2003-11-18',earnings,filings:earnings,dividends:[],
      quotes:[{date,close:i?9:32}],shares:[{date:'2025-01-01',pub:'2024-12-01',total:i?170e8:245e8,
        a:i?130e8:245e8,h:i?40e8:0}]}
  })
  const data=JSON.stringify({as_of:date,complete:true,securities})
  mkdirSync(batch)
  writeFileSync(resolve(batch,'batch.json'),data)
  writeFileSync(resolve(batch,'manifest.json'),JSON.stringify({complete:true,files:[
    {path:'batch.json',sha256:createHash('sha256').update(data).digest('hex')}]}))
}
let server,api,cookie
async function request(path,body,status=200,origin=api){
  const res=await fetch(api+'/api/v1/'+path,{method:body?'POST':'GET',
    headers:{Cookie:cookie,Origin:origin},body:body instanceof FormData?body:JSON.stringify(body)})
  if(res.headers.get('set-cookie'))cookie=res.headers.get('set-cookie').split(';')[0]
  const data=await res.json()
  assert.equal(res.status,status,path+' '+(data.error||''))
  return data
}
async function start(home,reload=false,source=batch){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  api='http://127.0.0.1:'+port;cookie=''
  server=spawn(exe,[],{env:{...env,CS_AUTO_REFRESH:'0',CS_HOME:home,CS_PORT:String(port),CS_PASSWORD:password,
    CS_BATCH:reload?'':source,CS_PYTHON:resolve(root,'disabled')},windowsHide:true,stdio:['ignore','ignore','inherit']})
  await once(server,'spawn')
  for(let i=0;i<600;i++){
    if(server.exitCode!==null)throw Error('server stopped')
    try{if((await fetch(api+'/api/v1/session')).status===401)break}catch{}
    await wait(100)
  }
  await request('fiscal/versions?code=600900',undefined,401)
  await request('fiscal/save',{},401)
  await request('session',{username:'owner',password})
}
async function stop(){
  if(server&&server.exitCode===null&&server.signalCode===null){
    const done=once(server,'exit')
    server.kill()
    await done
  }
}
function input(c,mode){
  const x={method:'industry',mode,dividend_total:0}
  for(const f of c.modes[mode].fields)
    if(!f.key.startsWith('ytd_')&&f.key!=='payout_pct')x[f.key]=f.example
  return x
}
async function exercise(code,period,release_id,materials=[]){
  const hydro=code==='600900',quarter=period===q3
  const identity={code,period,release_id,date}
  const c=await request('fiscal/context',{...identity,materials})
  assert.equal(c.target_year,2025)
  if(!hydro)assert.equal(c.whole.pe,null)
  const snapshot={...identity,materials,revision:c.revision,snapshot_id:c.snapshot_id}
  const x=input(c,hydro&&quarter?2:0)
  if(!quarter&&hydro)x.power=1000
  const draft={scenarios:{base:x},review:{},note:''}
  const calc=()=>request('fiscal/evaluate',{...snapshot,draft})
  const before=await calc(),base=before.result.scenarios.base
  if(quarter){
    close(base.profit,hydro?289.98061952:129.056)
    close(base.eps,base.profit/(hydro?245:170))
    if(hydro){
      x.rainfall=135
      close((await calc()).result.scenarios.base.operations.inflow,586)
      x.rainfall=150
    }else{
      for(const mode of [1,2]){
        const shifted=await request('fiscal/evaluate',{...snapshot,draft:{scenarios:{base:input(c,mode)}}})
        close(shifted.result.scenarios.base.remaining.revenue,241)
      }
    }
  }else{
    const key=hydro?'tariff':'price',old=x[key]
    x[key]+=hydro ? 0.01 : 1000
    close((await calc()).result.scenarios.base.revenue-base.revenue,10)
    x[key]=old
  }
  const key=code+period
  const confirmed={...snapshot,draft,review_hash:before.review_hash,confirmed:true,request_id:key}
  await request('fiscal/save',confirmed,403,'https://example.invalid')
  await request('fiscal/save',{...confirmed,confirmed:false},422)
  const v=await request('fiscal/save',confirmed)
  assert.equal(v.context.documents,undefined)
  assert.equal(v.context.projects,undefined)
  assert.equal(v.context.reported_periods,undefined)
  assert(!JSON.stringify(v).includes('DO_NOT_SEND'))
  assert.deepEqual(await request('fiscal/save',confirmed),v)
  await request('fiscal/save',{...confirmed,request_id:key+'stale'},422)
  const prices={target_date:'2026-10-31',return_pct:10,reduce_pct:6,exit_pct:3,safety_pct:20,
    ex_dividend:true,pe:{base:10},pe_reason:'隔离验收'}
  const body={id:v.id,code,date,release_id,period,listed:c.listed,share_class:c.share_class,snapshot_id:c.snapshot_id,
    review_id:v.review_id,target_year:2025,prices,review_hash:v.review_hash,request_id:key+'pe'}
  await request('fiscal/price',body,422)
  for(const field of ['share_class','snapshot_id','listed','period','review_id','target_year'])
    await request('fiscal/price',{...body,confirmed:true,[field]:'mismatch'},422)
  await request('fiscal/price',{...body,confirmed:true,prices:{...prices,pe:{base:10,bear:9}}},422)
  const record=await request('fiscal/price',{...body,confirmed:true})
  close(record.valuation.target_price,base.eps*10)
  assert.equal(record.valuation.buy_limit,null)
  const note={code,id:v.id,cause:'教学样本，未到兑现日',lesson:'待年度实绩发布后复核'}
  if(!quarter){
    note.observed={quantity:hydro?900:90,price:hydro?0.27:19000,cost:80,tax:10,minority:-1,shares:170,cash:0,dps:0}
    await request('fiscal/review',note,422)
    note.source='合成经营记录，第 1 表'
    await request('fiscal/review',{...note,observed:{shares:0}},422)
    await request('fiscal/review',{...note,observed:{unrelated:0}},422)
  }
  const review=await request('fiscal/review',note)
  if(!quarter){
    const row=k=>review.drivers.find(d=>d.key===k)
    close(row('quantity').revenue_effect,hydro?27:19)
    close(row('price').revenue_effect,10)
    close(row('cash').difference,0)
    close(row('minority').difference,hydro?3:7)
  }
  console.log('PASS',code,period,v.result.scenarios.base.profit,record.valuation.target_price)
}

try{
  fixture()
  const home=resolve(root,'instance'),restored=resolve(root,'restored')
  await start(home)
  const original=await request('screens'),release_id=original.release_id
  const meta={code:'600900',date,period:q3,release_id}
  const lookup=params=>request('fiscal/context?'+new URLSearchParams({code:meta.code,date,release_id,...params}))
  const initial=await lookup({})
  assert.equal(initial.period,q3)
  assert.deepEqual(initial.reported_periods,[q3,annual])
  assert.ok(initial.periods.includes('2025-06-30'))
  assert.ok(!initial.periods.includes('2025-12-31'))
  const preferred=await lookup({preferred_period:annual})
  assert.equal(preferred.period,annual)
  assert.equal(preferred.target_year,2025)
  assert.equal(preferred.snapshot_id,(await lookup({period:annual})).snapshot_id)
  assert.equal((await lookup({preferred_period:'2025-06-30'})).period,'2025-06-30')
  assert.equal((await lookup({preferred_period:'2025-12-31'})).period,q3)
  await request('fiscal/context',{...meta,period:'2025-12-31'},422)
  const path=resolve(root,'selected.txt')
  const py=spawnSync(process.argv[3]||(win?'python':'python3'),['-m','collector.fiscal',
    '--input','samples/source-trial/example.json','--code','600900','--listed','2003-11-18',
    '--date',date,'--table','operations','--output',path],{env,windowsHide:true,encoding:'utf8'})
  assert.equal(py.status,0,py.stderr)
  const data=new FormData()
  data.append('file',new Blob([readFileSync(path),'DO_NOT_SEND\n']),'selected.txt')
  const upload=await request('documents',data)
  const materials=[{id:upload.id,indices:[0],pub:'2025-10-30',period:q3}]
  const ctx=await request('fiscal/context',{...meta,materials})
  assert(!JSON.stringify(ctx.cards).includes('DO_NOT_SEND'))
  assert(ctx.cards.some(c=>c.group==='operations'&&c.body.includes('generation')))
  // Several indicators share one source table. Only an identical excerpt is redundant.
  const lines=readFileSync(path,'utf8').trim().split(/\r?\n/).map(line=>JSON.parse(line.slice(10)))
  for(const row of lines)row.locator='p. 5'
  const content=[...lines,lines[0]].map(r=>'CS-FISCAL '+JSON.stringify(r)).join('\n')
  const table=new FormData()
  table.append('file',new Blob([content]),'metrics.txt')
  const doc=await request('documents',table)
  const bundle=await request('fiscal/context',{...meta,materials:[{...materials[0],id:doc.id,indices:[0,1,2]}]})
  const ops=bundle.cards.filter(c=>c.group==='operations'&&c.document_id===doc.id)
  assert.equal(ops.length,2)
  assert.equal(new Set(ops.map(c=>c.id)).size,2)
  assert.ok(ops.some(c=>c.body.includes('weighted_shares')))
  assert.ok(ops.some(c=>c.body.includes('generation')))
  const monthly={method:'industry',mode:0,known_months:1,known_power:100,power:300}
  const trial=(review,status=200)=>request('fiscal/evaluate',{...meta,materials,snapshot_id:ctx.snapshot_id,
    draft:{scenarios:{base:monthly},review}},status)
  await trial({'base.power':{action:'adopt'}},422)
  await trial({'base.power':{action:'edit',reason:'剩余两个月'}})
  await request('fiscal/context',{...meta,code:'601600',materials},422)
  const info={...meta,materials,snapshot_id:ctx.snapshot_id,revision:ctx.revision}
  const preview=await request('fiscal/ai-preview',{...info,mode:'mock',purpose:'analysis',card_ids:['filing-'+q3]})
  assert(!preview.prompt.includes('DO_NOT_SEND')&&!preview.prompt.includes('generation'))
  const ai=await request('fiscal/ai-send',{...info,request_id:'offline-check',fingerprint:preview.fingerprint,confirmed:true})
  assert.equal(ai.mode,'mock')
  const draft={scenarios:{base:{method:'margin',revenue:30,parent_margin:10}},ai_id:ai.id}
  const demo=await request('fiscal/evaluate',{...info,draft})
  await request('fiscal/save',{...info,draft,review_hash:demo.review_hash,request_id:'bad-mock',confirmed:true},422)
  for(const code of ['600900','601600'])for(const p of [q3,annual])
    await exercise(code,p,release_id,code==='600900'&&p===q3?materials:[])
  const read=async()=>Promise.all(['600900','601600'].map(code=>request('fiscal/versions?code='+code)))
  const prior=await read()
  for(const book of prior){
    assert.equal(book.versions.length,2)
    assert.equal(book.valuations.length,2)
    assert(book.reviews.every(r=>r.notes.length===1&&r.actual.dps===null))
    assert.equal(book.stats.length,0)
  }
  assert.deepEqual(await request('screens'),original)
  await stop()
  cpSync(home,restored,{recursive:true})
  await start(restored,true)
  assert.deepEqual(await read(),prior)
  assert.deepEqual(await request('screens'),original)
  assert.equal((await request('budget')).spent,0)
  const parts=resolve(restored,'private',upload.id+'.parts.json')
  assert.equal(dirname(parts),resolve(restored,'private'))
  const copy=readFileSync(parts)
  writeFileSync(parts,'[]')
  const [changed]=await read()
  assert.match(changed.versions[0].evidence_warning,/无法核实/)
  assert.deepEqual(changed.versions[0].result,prior[0].versions[0].result)
  assert.equal(changed.versions[1].evidence_warning,'')
  await request('fiscal/context',{...meta,materials},422)
  const old=prior[0].valuations[0]
  const repricing={...old,id:old.forecast_id,confirmed:true,request_id:'reprice'}
  await request('fiscal/price',repricing,422)
  writeFileSync(parts,copy)
  assert.deepEqual(await read(),prior)
  await stop()
  await start(restored,false,resolve('samples/real'))
  assert.notEqual((await request('screens')).release_id,release_id)
  await request('fiscal/price',repricing,422)
  assert.deepEqual((await read())[0].valuations,prior[0].valuations)
  console.log('PASS: fiscal evidence, selected sources, mock isolation, confirmed valuation, four cases and file restore')
  if(process.argv[4]){
    await stop()
    await start(resolve(root,'published'),false,resolve(process.argv[4]))
    const screen=await request('screens')
    for(const code of ['600900','601600']){
      const query={code,date:screen.date,release_id:screen.release_id}
      const c=await request('fiscal/context?'+new URLSearchParams(query))
      assert.equal(c.close,screen.rows.find(r=>r.code===code).close)
      assert.equal(c.modes.length,3)
      const result=await request('fiscal/evaluate',{...query,period:c.period,snapshot_id:c.snapshot_id,
        draft:{scenarios:{base:{method:'margin'}}}})
      const empty=result.result.scenarios.base
      assert.equal(empty.profit,null)
      assert.equal(empty.eps,null)
      assert.equal(empty.dps,null)
      assert.equal((await request('fiscal/versions?code='+code)).versions.length,0)
      console.log('PASS: empty inputs stay missing on published snapshot',code,c.date,c.period,
        JSON.stringify({gaps:c.gaps,whole:c.whole}))
    }
    assert.deepEqual(await request('screens'),screen)
  }
}finally{
  await stop()
  if(dirname(root)===resolve(tmpdir())&&root.startsWith(resolve(tmpdir(),'cs-v15-')))
    rmSync(root,{recursive:true,force:true,maxRetries:5})
}
