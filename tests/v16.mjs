// node tests/v16.mjs build/compoundscale.exe [optional full-market batch]
// No user instance, scheduled collection, model key or external request.
import assert from 'node:assert/strict'
import {spawn,spawnSync} from 'node:child_process'
import {once} from 'node:events'
import {cpSync,existsSync,mkdtempSync,readFileSync,renameSync,rmSync,unlinkSync} from 'node:fs'
import {createServer} from 'node:net'
import {tmpdir} from 'node:os'
import {dirname,resolve} from 'node:path'
import {setTimeout as wait} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/compoundscale.exe':'build/compoundscale'))
const root=mkdtempSync(resolve(tmpdir(),'cs-v16-'))
const home=resolve(root,'source'),backup=resolve(root,'backup copy'),restored=resolve(root,'试恢复 副本')
const env=Object.fromEntries(Object.entries(process.env).filter(([k])=>!/^CS_/i.test(k)))
Object.assign(env,{CS_AUTO_REFRESH:'0',CS_DATABASE_URL:'',CS_PYTHON:resolve(root,'no-collector')})
const read=path=>JSON.parse(readFileSync(path,'utf8'))
const code='600900'
const dummy='offline-v16-dummy-value'
let server,api,cookie,password

function cli(success,...args){
  const result=spawnSync(win?'python':'python3',['-X','utf8','-m','collector.backup',...args],
    {env,encoding:'utf8',windowsHide:true,timeout:180000})
  if(result.error)throw result.error
  assert.equal(result.signal,null)
  const output=result.stderr+result.stdout
  assert(!output.includes(dummy)&&!output.includes(password),'backup command exposed a secret')
  assert.equal(result.status===0,success,args[0]+' '+output)
  if(success)return JSON.parse(result.stdout)
}
function blocked(dir,extra,reason){
  const result=spawnSync(exe,[],{windowsHide:true,encoding:'utf8',timeout:5000,
    env:{...env,CS_HOME:dir,...extra}})
  if(result.error)throw result.error
  assert.notEqual(result.status,0)
  assert.match(result.stderr,reason)
}
async function request(path,body,status=200,method=body?'POST':'GET'){
  const response=await fetch(api+'/'+path,{method,redirect:'error',
    signal:AbortSignal.timeout(60000),headers:{Cookie:cookie,Origin:new URL(api).origin},
    body:body instanceof FormData?body:JSON.stringify(body)})
  const data=await response.json()
  assert.equal(response.status,status,path+' '+(data.error||''))
  if(response.headers.has('set-cookie'))cookie=response.headers.get('set-cookie').split(';')[0]
  return data
}
async function start(dir,batch=''){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  api='http://127.0.0.1:'+port+'/api/v1'
  cookie=''
  const settings={...env,CS_HOME:dir,CS_BATCH:batch,CS_PORT:String(port)}
  if(dir===restored){
    // Offline mode must override automatic collection and both credential sources.
    settings.CS_AUTO_REFRESH='1'
    settings.CS_TUSHARE_TOKEN=dummy
  }
  server=spawn(exe,[],{windowsHide:true,stdio:['ignore','ignore','inherit'],env:settings})
  await once(server,'spawn')
  for(let i=0;i<900;i++){
    if(server.exitCode!==null||server.signalCode!==null)throw Error('Temporary server stopped')
    try{
      const r=await fetch(api+'/session',{redirect:'error',signal:AbortSignal.timeout(1000)})
      await r.text()
      if(r.status===401)break
    }catch{}
    await wait(100)
  }
  // Use the same original login even after moving the instance to a different path.
  password??=readFileSync(resolve(dir,'private/owner.key'),'utf8')
  await request('session',{username:'owner',password})
}
async function stop(){
  if(!server?.pid||server.exitCode!==null||server.signalCode!==null)return
  const done=once(server,'exit')
  server.kill()
  await done
}

async function seed(){
  const settings=await request('integrations',{provider:'deepseek',action:'save',key:dummy})
  assert.equal(settings.deepseek.configured,true)
  const {date,release_id,rows}=await request('screens')
  assert.deepEqual(rows.map(r=>r.code),[code])
  const period='2025-09-30'
  const metrics=Object.fromEntries(['pe','pb','yield','dps_yield','roe','roic','fcf','debt_ratio',
    'cash_conversion_5y','interest_coverage'].map(k=>[k,{op:'≥',value:''}]))
  const filters={metrics,board:'',industry:'',query:'',only_favorites:false,favorites:[],status:0,
    sort:'code',direction:1,finance_view:false,page_size:10}
  const saved=await request('saved-screens',{name:'长江电力备份样本',release_id,date,basis:'rolling',view:'a',
    universe:'all',filters,codes:[code]})
  const shifts=n=>({eps_pct:n,pe_pct:n,dividend_pct:n})
  const flows={flows:Array(20).fill(''),growth_pct:0}
  await request('valuation/plans?code='+code,{date,release_id,memo:'保留多年度假设',
    inputs:{price:15,eps:2,terminal_eps:2.3,pe:12,required_pct:10,margin_pct:20,dividends:Array(5).fill(0.6),
      review_pct:6,exit_pct:3,bear:shifts(-20),bull:shifts(20)},
    methods:{enabled:{yield:true,pe:true,ddm:true,fcfe:false,pb:false,justified:false},
      yield:{dps:'',yield_pct:5},pe:{eps:'',pe:''},ddm:flows,fcfe:flows,
      pb:{bvps:'',roe_pct:'',growth_pct:0},justified:{eps:'',payout_pct:'',growth_pct:0}}},201)
  const note=await request('admin/notes',{title:'长江电力观察',content:'未发布，等待年报。',
    category:'learning',status:'draft',format:'markdown'},201)
  const form=new FormData()
  const evidence='长江电力，隔离测试四季度收入假设 20 亿元。'
  form.append('file',new Blob([evidence]),'revenue.txt')
  const doc=await request('documents',form)
  const identity={code,date,period,release_id,materials:[{id:doc.id,period,pub:'2025-10-30',indices:[0]}]}
  const context=await request('fiscal/context',identity)
  const card=context.cards.find(c=>c.document_id===doc.id)
  assert.equal(card.body,evidence)
  const review={'base.revenue':{action:'manual',locked:true,reason:'采用选段中的教学假设',evidence_ids:[card.id]}}
  const base={method:'margin',revenue:20,parent_margin:11,shares_yi:245,preference:0,dividend_total:0}
  const draft={...identity,snapshot_id:context.snapshot_id,revision:context.revision,draft:{scenarios:{base},review}}
  const {review_hash}=await request('fiscal/evaluate',draft)
  const forecast=await request('fiscal/save',{...draft,review_hash,confirmed:true,request_id:'v16-fiscal'})
  const prices={target_date:'2026-10-31',return_pct:10,reduce_pct:6,exit_pct:3,safety_pct:20,
    ex_dividend:true,pe:{base:10},pe_reason:'隔离测试'}
  const valuation=await request('fiscal/price',{code,date,period,release_id,review_hash,prices,confirmed:true,
    request_id:'v16-price',id:forecast.id,review_id:forecast.review_id,snapshot_id:context.snapshot_id,
    listed:context.listed,share_class:context.share_class,target_year:context.target_year})
  assert(valuation.valuation.target_price>0)
  await request('fiscal/review',{code,id:forecast.id,cause:'待验证',lesson:'核对年报'})
  const add=async(path,fields)=>{
    const {revision}=await request(path)
    return request(path,{action:'add',code,revision,release_id,...fields})
  }
  const watch=await add('portfolio/watch',{buy:100})
  assert.equal(watch.unread,1)
  const ledger=await add('portfolio/ledger',{date,kind:'buy',shares:100,price:20,fee:5})
  assert.equal(ledger.summary.cost,2005)
  return {saved:saved.id,note:note.id,doc:doc.id,release_id,forecast:forecast.id,valuation:valuation.id}
}

async function snapshot(ids){
  const saved=await request('saved-screens/'+ids.saved)
  const replay=await request('screens?release_id='+ids.release_id+'&date='+saved.date)
  assert.deepEqual(replay.rows,saved.rows)
  const note=await request('admin/notes/'+ids.note)
  assert.equal(note.status,'draft')
  assert.equal((await request('notes')).notes.length,0)
  const document=await request('documents/'+ids.doc+'/preview')
  const fiscal=await request('fiscal/versions?code='+code)
  assert.equal(fiscal.versions[0].id,ids.forecast)
  assert.equal(fiscal.versions[0].evidence_warning,'')
  assert.equal(fiscal.valuations[0].id,ids.valuation)
  assert.equal(fiscal.reviews[0].notes.length,1)
  assert.equal((await request('budget')).spent,0)
  const {plans}=await request('valuation/plans?code='+code)
  assert.equal(plans[0].memo,'保留多年度假设')
  return {saved,note,document,fiscal,plans,screen:await request('screens'),
    watch:await request('portfolio/watch'),ledger:await request('portfolio/ledger')}
}

try{
  const sample=resolve(home,'batches','manual')
  cpSync(resolve('samples/real'),sample,{recursive:true})
  await start(home,sample)
  const ids=await seed()
  await request('recovery',undefined,404)
  if(process.argv[3]){
    // A second publication exercises both archived and partitioned releases.
    await stop()
    const full=resolve(home,'batches','full')
    cpSync(resolve(process.argv[3]),full,{recursive:true})
    await start(home,full)
  }
  const original=await snapshot(ids)
  const paths=['--home',home,'--output',backup]
  const plan=cli(true,'plan',...paths)
  assert(plan.estimated_bytes>plan.bytes)
  blocked(home,{},/实例正在运行/)
  cli(false,'create',...paths)
  assert(!existsSync(backup),'live instance backup published')
  await stop()
  const created=cli(true,'create',...paths)
  assert.equal(created.file_count,plan.file_count)
  assert.equal(created.summary.review_notes,1)
  const snapshotFile=resolve(home,'releases',original.screen.release_id+'.json')
  assert.equal(created.summary.securities,read(snapshotFile).batch.securities.length)
  for(const field of ['documents','forecasts','valuations','valuation_plans','screens','notes','watch','transactions'])
    assert.equal(created.summary[field],1,field)
  assert.equal(created.summary.unread,original.watch.unread)
  cli(false,'create',...paths)
  renameSync(home,resolve(root,'disconnected'))
  blocked(resolve(backup,'instance'),{},/不能直接启动备份/)
  cli(true,'verify','--backup',backup)
  const restore=['restore','--backup',backup,'--target']
  const report=cli(true,...restore,restored)
  assert.equal(report.checked_files,created.file_count)
  assert.deepEqual(report.original,created.summary)
  assert.deepEqual(report.restored,created.summary)
  assert.deepEqual(read(resolve(restored,'.restore-offline.json')).restored,created.summary)
  cli(false,...restore,restored)
  blocked(restored,{CS_BATCH:sample},/CS_BATCH/)
  blocked(restored,{CS_DATABASE_URL:'invalid-offline-test'},/CS_DATABASE_URL/)
  assert(!existsSync(home))
  const pointer=read(resolve(restored,'current.json'))
  assert.equal(pointer.id,original.screen.release_id)
  assert(existsSync(resolve(pointer.source,'manifest.json')),'source did not relocate')
  for(let i=0;i<2;i++){
    await start(restored)
    const session=await request('session')
    assert.equal(session.recovery,true)
    const shown=await request('recovery')
    assert.deepEqual(shown.original,report.original)
    assert.deepEqual(shown.restored,report.restored)
    assert.equal(shown.omitted,0)
    assert.equal(shown.checked_files,created.file_count)
    assert(!JSON.stringify(shown).includes(root))
    await request('recovery',{},405)
    assert.equal(session.deepseek_enabled,false)
    assert.equal((await request('integrations')).tushare.configured,false)
    assert.equal((await request('jobs/latest')).auto_refresh,false)
    for(const path of ['refreshes','history/jobs','jobs/0000000000000000/retry','integrations','budget/reconcile'])await request(path,{},403)
    await request('budget',{limit:500},403,'PUT')
    await request('research/statistics',{source:'tushare',action:'extract'},403)
    await request('research',{mode:'live'},403)
    await request('fiscal/ai',{mode:'live'},403)
    assert.deepEqual(await snapshot(ids),original)
    await stop()
  }
  assert(!existsSync(home))
  const release=read(resolve(backup,'instance/releases',pointer.id+'.json'))
  const part=Object.values(release.quotes||{})[0]
  const missing=part?'releases/parts/'+part+'.json':'private/'+ids.doc+'.parts.json'
  assert.match(missing,/^(releases\/parts\/[a-f0-9]{64}|private\/doc-[a-f0-9]+\.parts)\.json$/)
  unlinkSync(resolve(backup,'instance',missing))
  cli(false,'verify','--backup',backup)
  const damaged=resolve(root,'damaged')
  cli(false,...restore,damaged)
  assert(!existsSync(damaged),'damaged backup published')
  console.log('PASS: offline backup, owner login, release, evidence, fiscal review, valuation, saved screen,',
    'draft, watch, ledger, restart, recovery isolation and missing file rejection',pointer.id,original.screen.rows.length)
}finally{
  await stop()
  if(dirname(root)===resolve(tmpdir())&&root.startsWith(resolve(tmpdir(),'cs-v16-')))
    rmSync(root,{recursive:true,force:true,maxRetries:5})
}
