// Isolated, offline API smoke test. It never uses a real API key or user state.
import {spawn} from 'node:child_process'
import {mkdtempSync, writeFileSync, readFileSync, mkdirSync} from 'node:fs'
import {randomBytes} from 'node:crypto'
import assert from 'node:assert/strict'
import {once} from 'node:events'
import {setTimeout as delay} from 'node:timers/promises'
import {resolve} from 'node:path'
import {tmpdir} from 'node:os'
import {createServer} from 'node:net'

const dir = mkdtempSync(resolve(tmpdir(), 'cs-test-'))
const probe = createServer().listen(0, '127.0.0.1')
await once(probe, 'listening')
const port = probe.address().port
probe.close()
const password = randomBytes(16).toString('hex')
const exe = resolve(process.argv[2] || (process.platform==='win32' ? 'build/compoundscale.exe':'build/compoundscale'))
const url = 'http://127.0.0.1:'+port+'/api/v1'
let cookie = '', child
const env = {...process.env, CS_HOME:dir,CS_PORT:String(port),CS_PASSWORD:password,CS_AUTO_REFRESH:'0',
  CS_PYTHON: resolve(dir, 'absent-python'), CS_BATCH:'samples/real', CS_DEEPSEEK_KEY:'',CS_DATABASE_URL:'', CS_HTTPS:'0'}
const start = async () => {
  child = spawn(exe,[],{env,windowsHide:true,stdio:['ignore','ignore','pipe']})
  child.stderr.on('data',d=>{ if(!String(d).includes('采集失败')) console.error(String(d)) })
  for(let n=0;n<80;n++){
    if(child.exitCode!=null)throw Error('unexpected exit '+child.exitCode)
    try {if ((await fetch(url+'/session')).status===401)return} catch {}
    await delay(100)
  }
  throw Error('startup timed out')
}
async function stop(){
  if(!child || child.exitCode!=null || child.signalCode!=null)return
  const done=once(child,'exit')
  child.kill()
  await done
}
async function req(path,method='GET',value,expected=200,extra={}){
  const form=value instanceof FormData
  const r=await fetch(url+path,{method,body:form?value:JSON.stringify(value),
    headers:{...(!form?{'Content-Type':'application/json'}:{}), Cookie:cookie,...extra}})
  assert.equal(r.status,expected,path+' status '+r.status)
  if(r.headers.has('Set-Cookie'))cookie=r.headers.get('Set-Cookie').split(';')[0]
  return await r.json()
}
async function login(){await req('/session','POST',{username:'owner',password})}
try{
  await start()
  await req('/screens','GET',undefined,401)
  await req('/history/coverage','GET',undefined,401)
  await req('/history/jobs','GET',undefined,401)
  await req('/history/jobs','POST',{action:'start'},401)
  const watchPath='/portfolio/watch',ledgerPath='/portfolio/ledger'
  for(const path of [watchPath,ledgerPath]){
    await req(path,'GET',undefined,401)
    await req(path,'POST',{action:'add'},401)
  }
  await req('/valuation/forecast','POST',{},401)
  await req('/valuation/models','POST',{},401)
  await req('/valuation/plans?code=600900','GET',undefined,401)
  await req('/valuation/liquidity','POST',{},401)
  const context='/industry/context?code=600900&date=2025-10-30'
  const versions='/industry/versions?code=600900'
  const reviews='/industry/reviews?code=600900'
  const evidence='/research/evidence?code=600900&date=2025-10-30'
  for(const path of ['/skills','/research',evidence,reviews])await req(path,'GET',undefined,401)
  await req('/research','POST',{kind:'lens'},401)
  await req('/industry/reviews','POST',{},401)
  await req(context,'GET',undefined,401)
  await req('/industry/evaluate','POST',{},401)
  await req(versions,'GET',undefined,401)
  await req('/industry/versions','POST',{},401)
  await req('/session','POST',{username:'owner',password:'wrong'},401)
  await login()
  assert.equal((await req('/history/jobs')).status,'idle')
  await req('/history/jobs','POST',{action:'start'},403,{Origin:'https://invalid.example'})
  await req('/history/jobs','POST',{action:'start'},422)
  await req('/history/coverage?start=2025-11-01&end=2025-10-30','GET',undefined,422)
  const coverage=await req('/history/coverage?start=2025-10-30')
  assert.equal(coverage.rows[0].priced,2)
  assert.equal(coverage.rows[0].expected,0)
  assert.equal(coverage.rows[0].outside_calendar,2)
  assert.equal(coverage.rows[0].missing,0)
  for(const path of [watchPath,ledgerPath]){
    await req(path,'POST',{},403,{Origin:'https://invalid.example'})
    await req(path,'POST',{action:'add'},422)
  }
  await req('/budget','PUT',{limit:999},403,{Origin:'https://invalid.example'})
  const first=await req('/screens?date=2025-10-30')
  assert.equal(first.rows[0].period,'2025-06-30')
  const current=await req('/screens?date=2025-10-31')
  assert.equal(current.rows[0].period,'2025-09-30')
  assert.equal(current.rows[0].pe.toFixed(6),'21.049299')
  const proof=await req('/metrics/'+current.rows[0].metric_ids.pe+'/evidence?release_id='+current.release_id)
  assert.equal(proof.metric.value,current.rows[0].pe)
  const hist=await req('/securities/600900/history?date=2025-10-30')
  assert(!hist.filings.some(f=>f.period==='2025-09-30'))
  assert.equal(hist.history.length,1)
  assert.equal(hist.percentiles.rolling.all.days,1)
  assert.equal(hist.percentiles.rolling.all.pe.current,first.rows[0].pe)
  assert.equal(hist.financials.count,1)
  assert.equal(hist.financials.rows[0].period,'2024-12-31')
  assert.equal(hist.financials.rows[0].fcf,null)
  for(const [key,value] of Object.entries(first.rows[0].finance))assert.equal(value,hist.financials.rows[0][key],key)
  const plan={cash:12,months:Array(12).fill({principal:2,interest:0,capex:0,ocf:0})}
  const stress=await req('/valuation/liquidity','POST',plan)
  assert.equal(stress.first_gap,7)
  assert.equal(stress.peak_gap,12)
  await req('/valuation/liquidity','POST',{...plan,months:plan.months.slice(1)},422)
  await req('/valuation/liquidity','POST',plan,403,{Origin:'https://invalid.example'})
  const valuation={price:15,eps:2,terminal_eps:2.3,pe:12,required_pct:10,margin_pct:20,dividends:Array(5).fill(0.6)}
  const model=await req('/valuation/forecast','POST',valuation)
  const pv=0.6*(1-1.1**(-5))/0.1+2.3*12/1.1**5
  assert(Math.abs(model.scenarios.base.max_price-pv)<1e-9)
  assert(Math.abs(model.scenarios.base.buy_price-pv*0.8)<1e-9)
  assert(Math.abs(model.reverse.terminal_eps-(15*1.1**5-0.6*(1.1**5-1)/0.1)/12)<1e-9)
  await req('/valuation/forecast','POST',{...valuation,dividends:[-1]},422)
  await req('/valuation/forecast','POST',valuation,403,{Origin:'https://invalid.example'})
  assert.equal(model.sensitivity.length,25)
  assert(model.discipline.base_ok&&!model.discipline.bear_ok)
  assert(Math.abs(model.discipline.ceiling-12.78753189983297)<1e-9)
  assert(model.scenarios.base.exit_price>model.scenarios.base.review_price)
  assert(model.scenarios.base.review_price>model.scenarios.base.max_price)
  const methods={price:15,required_pct:10,margin_pct:20,models:{yield:{dps:1,yield_pct:5},fcfe:{flows:[1,1],growth_pct:0}}}
  const priced=await req('/valuation/models','POST',methods)
  assert.equal(priced.models.yield.buy_price,16)
  assert(Math.abs(priced.models.fcfe.value-10)<1e-9)
  await req('/valuation/models','POST',{...methods,required_pct:0},422)
  await req('/valuation/models','POST',methods,403,{Origin:'https://invalid.example'})
  const archive='/valuation/plans?code=600900'
  const moves=n=>({eps_pct:n,pe_pct:n,dividend_pct:n})
  const flows={flows:Array(20).fill(''),growth_pct:0}
  const record={date:first.date,release_id:first.release_id,base:{buy_price:999},memo:'历史核对',
    inputs:{...valuation,review_pct:6,exit_pct:3,bear:moves(-20),bull:moves(20),shares_yi:5,parent_margin_pct:10,revenue_yi:115},
    methods:{enabled:{yield:true,pe:true,ddm:true,fcfe:false,pb:false,justified:false},
      yield:{dps:'',yield_pct:5},pe:{eps:'',pe:''},ddm:flows,fcfe:flows,
      pb:{bvps:'',roe_pct:'',growth_pct:0},justified:{eps:'',payout_pct:'',growth_pct:0}}}
  await req(archive,'POST',record,403,{Origin:'https://invalid.example'})
  await req(archive,'POST',{...record,date:'2020-01-01'},422)
  await req(archive,'POST',{...record,inputs:{...record.inputs,exit_pct:8}},422)
  await req(archive,'POST',{...record,methods:{}},422)
  await req('/valuation/plans?code=..','GET',undefined,422)
  const saved=(await req(archive,'POST',record,201)).plans[0]
  assert.equal(saved.base.buy_price,model.scenarios.base.buy_price)
  assert.equal(saved.close,first.rows[0].close)
  assert.deepEqual(saved.inputs,record.inputs)
  assert(Math.abs(saved.discipline.revenue_yi-110.55834375)<1e-8)
  assert(Math.abs(saved.discipline.parent_margin_pct-9.613769)<1e-6)
  assert.equal((await req('/valuation/plans?code=601600')).plans.length,0)
  assert.equal((await req(archive,'POST',{...record,memo:'第二版'},201)).plans.length,2)
  const stock='600900'
  let watchBook=await req(watchPath),ledgerBook=await req(ledgerPath)
  assert.equal(watchBook.items.length,0)
  assert.equal(ledgerBook.positions.length,0)
  const changeWatch=async(body,status=200)=>{
    const result=await req(watchPath,'POST',{revision:watchBook.revision,release_id:watchBook.release_id,code:stock,...body},status)
    if(status===200)watchBook=result
  }
  await changeWatch({action:'add',buy:100,review:90},422)
  await changeWatch({action:'add',release_id:'obsolete'},422)
  await changeWatch({action:'add',buy:100})
  assert.equal(watchBook.unread,1)
  assert.equal(watchBook.alerts[0].kind,'buy')
  assert.deepEqual(await req(watchPath),watchBook)
  await changeWatch({action:'update',revision:watchBook.revision-1},422)
  await changeWatch({action:'read',id:watchBook.alerts[0].id})
  assert.equal(watchBook.unread,0)
  await changeWatch({action:'update',plan_id:'invalid',plan:saved},422)
  await changeWatch({action:'update',plan_id:saved.id,plan:{...saved,inputs:{price:1}},buy:100,pe_max:100})
  const linked=watchBook.items[0]
  assert.equal(linked.buy,saved.discipline.ceiling)
  assert.equal(linked.exit,saved.base.exit_price)
  assert.equal(linked.plan_id,saved.id)
  assert(!('_inputs' in linked||'_state' in linked))
  const latestForecast=await req('/valuation/forecast','POST',{...saved.inputs,price:current.rows[0].close})
  assert.equal(linked.irr_pct,latestForecast.scenarios.base.irr_pct)
  assert(watchBook.unread>0)
  assert.deepEqual(await req(watchPath),watchBook)
  const changeLedger=async(body,status=200)=>{
    const result=await req(ledgerPath,'POST',{revision:ledgerBook.revision,release_id:ledgerBook.release_id,action:'add',code:stock,date:current.date,...body},status)
    if(status===200)ledgerBook=result
  }
  const buy={kind:'buy',date:first.date,shares:100,price:20,fee:5}
  await changeLedger(buy)
  const buyId=ledgerBook.transactions[0].id
  await changeLedger({...buy,revision:ledgerBook.revision-1},422)
  await changeLedger({kind:'sell',shares:40,price:25,fee:2})
  await changeLedger({kind:'dividend',amount:10})
  assert.equal(ledgerBook.summary.cost,1203)
  assert.equal(ledgerBook.summary.realized,196)
  assert.equal(ledgerBook.summary.profit,196+10+60*current.rows[0].close-1203)
  await changeLedger({kind:'adjust',shares:20})
  await changeLedger({action:'update',id:buyId,...buy,price:21})
  assert.equal(ledgerBook.positions[0].shares,80)
  assert.equal(ledgerBook.summary.cost,1263)
  assert.equal(ledgerBook.summary.realized,156)
  await changeLedger({action:'delete',id:buyId},422)
  await changeLedger({action:'risk',risk:'来水'})
  await changeLedger({action:'limits',stock:30,industry:50,risk:40})
  assert(ledgerBook.groups.some(g=>g.kind==='risk'&&g.label==='来水'&&g.exceeded))
  assert.deepEqual(await req(ledgerPath),ledgerBook)
  const form=new FormData()
  form.append('file',new Blob(['100,200\n300,400']),'check.csv')
  const doc=await req('/documents','POST',form)
  assert.equal(doc.count,2)

  const lenses=(await req('/skills')).skills.filter(s=>s.kind==='lens')
  assert.deepEqual(lenses.map(s=>s.id).sort(),
    ['buffett','cycle','devil','dividend','forensic','graham','lynch','munger','schloss'])
  assert(lenses.every(s=>s.content&&s.focus&&s.questions.length===3))
  const facts=await req(evidence)
  assert.equal(facts.release_id,first.release_id)
  assert.equal(facts.date,first.date)
  assert.equal(facts.cards.find(c=>c.id==='income').period,'2025-06-30')
  assert.deepEqual(await req(evidence+'&release_id='+first.release_id),facts)
  await req('/research/evidence?code=600900&date=2025-10-29','GET',undefined,422)
  const dividend=facts.cards.find(c=>c.id==='dividend')
  const investigation={kind:'lens',code:'600900',cutoff:first.date,year:2025,skill_id:'buffett',
    thesis:'派现能由经营现金流持续覆盖吗？',release_id:first.release_id,card_ids:[dividend.id]}
  for(const invalid of [{card_ids:['unknown']},{card_ids:['income','income']},{industry_mode:0},
                         {skill_id:'devil',thesis:'  '},{skill_id:'hydro'},{parent_id:'missing'}]){
    await req('/research','POST',{...investigation,...invalid},422)
  }
  const lens=await req('/research','POST',{...investigation,cards:[{id:dividend.id,body:'untrusted override'}]})
  const lensPath='/research/'+lens.id
  assert.deepEqual(lens.cards,[dividend])
  const select={mode:'mock',selections:[{id:doc.id,indices:[1]}]}
  const lensPreview=await req(lensPath+'/preview','POST',select)
  assert.equal(lensPreview.estimate,0)
  assert(lensPreview.prompt.includes(investigation.thesis)&&lensPreview.prompt.includes(dividend.body))
  for(const skipped of facts.cards.filter(c=>c.id!==dividend.id))assert(!lensPreview.prompt.includes(skipped.body))
  assert(lensPreview.prompt.includes('300,400')&&!lensPreview.prompt.includes('100,200'))
  const lensConsent={request_id:'lens-test-1',fingerprint:lensPreview.fingerprint,confirmed:true}
  await req(lensPath+'/send','POST',{...lensConsent,confirmed:false},422)
  const analysis=await req(lensPath+'/send','POST',lensConsent)
  assert.deepEqual(await req(lensPath+'/send','POST',lensConsent),analysis)
  assert.equal(analysis.mode,'mock')
  assert.equal(analysis.status,'review')
  assert(!('assumptions' in analysis))
  assert.deepEqual(analysis.evidence.map(e=>e.text),[dividend.body,'300,400'])
  assert(analysis.arguments.some(a=>a.evidence_id==='E1'&&a.quote&&dividend.body.includes(a.quote)))
  assert(analysis.arguments.every(a=>a.side==='unknown'))
  await req(lensPath+'/preview','POST',select,422)
  await req(lensPath+'/calculate','POST',{confirmed:true},422)
  await req(lensPath,'DELETE',undefined,422)
  const verdict={revision:0,stance:'watch',conclusion:'暂缺现金流量表',next:'补充年报',checks:analysis.arguments.map(()=>'pending')}
  await req(lensPath+'/verdict','POST',{...verdict,checks:[]},422)
  const initialVerdict=await req(lensPath+'/verdict','POST',verdict)
  assert.equal(initialVerdict.revision,1)
  await req(lensPath+'/verdict','POST',verdict,422)
  const changedVerdict=await req(lensPath+'/verdict','POST',{...verdict,revision:1,stance:'unknown',
    checks:analysis.arguments.map(()=>'insufficient'),conclusion:'追加少数股东权益资料后再判断'})
  assert.equal(changedVerdict.revision,2)
  const challenge={...investigation,skill_id:'devil',parent_id:lens.id,card_ids:['valuation']}
  await req('/research','POST',{...challenge,cutoff:current.date},422)
  const counter=await req('/research','POST',challenge)
  assert.equal(counter.parent_id,lens.id)
  const counterPath='/research/'+counter.id
  const counterDraft=await req(counterPath+'/preview','POST',{mode:'mock',selections:[]})
  assert(!counterDraft.prompt.includes(dividend.body)&&!counterDraft.prompt.includes('300,400'))
  assert(!counterDraft.prompt.includes(changedVerdict.conclusion))
  assert.equal((await req('/research')).runs.find(r=>r.id===lens.id).stance,'unknown')

  const run=await req('/research','POST',{code:'600900',year:2025,quarters:2,cutoff:'2025-10-30',skill_id:'hydro'})
  const sub='/research/'+run.id
  const preview=await req(sub+'/preview','POST',{selections:[{id:doc.id,indices:[0]}]})
  assert(preview.prompt.includes('100,200')&&!preview.prompt.includes('300,400'))
  const body={fingerprint:preview.fingerprint,request_id:'test-1'}
  await req(sub+'/send','POST',body,422)
  const ans=await req(sub+'/send','POST',{...body,confirmed:true})
  assert.equal(ans.mode,'mock')
  const calc=await req(sub+'/calculate','POST',{confirmed:true,inputs:ans.assumptions})
  assert.equal(calc.results.annual_parent,102)
  assert(calc.report.includes('下半年'))
  const hydro=await req(context+'&release_id='+first.release_id)
  assert.equal(hydro.date,first.date)
  assert.equal(hydro.release_id,first.release_id)
  assert.equal(hydro.modes.length,3)
  assert.deepEqual(hydro.modes[2].drivers,['rainfall','tariff'])
  await req('/industry/context?code=600519','GET',undefined,422)
  await req('/industry/context?code=600900&date=2020-01-01','GET',undefined,422)
  const study={code:'600900',year:2025,quarters:3,cutoff:first.date,skill_id:'hydro',industry_mode:2}
  await req('/research','POST',{...study,industry_mode:3},422)
  await req('/research','POST',{...study,year:2026},422)
  await req('/research','POST',{...study,cutoff:'2025-10-25'},422)
  const waterRun=await req('/research','POST',study)
  const waterPath='/research/'+waterRun.id
  const draft=await req(waterPath+'/preview','POST',{mode:'mock',selections:[{id:doc.id,indices:[1]}]})
  assert.equal(draft.estimate,0)
  assert(draft.prompt.includes('rainfall')&&draft.prompt.includes('300,400')&&!draft.prompt.includes('100,200'))
  const consent={fingerprint:draft.fingerprint,request_id:'industry-test-1'}
  await req(waterPath+'/send','POST',consent,422)
  const mock=await req(waterPath+'/send','POST',{...consent,confirmed:true})
  assert.equal(mock.mode,'mock')
  assert.deepEqual(mock.assumptions,Object.fromEntries(hydro.modes[2].fields.map(f=>[f.key,f.example])))
  await req(waterPath+'/calculate','POST',{confirmed:true,inputs:mock.assumptions},422)
  const manualInputs={mode:2,...mock.assumptions,rainfall:120,ytd_parent:221}
  const projection={code:study.code,inputs:manualInputs,shock_a:10,shock_b:5}
  const output=await req('/industry/evaluate','POST',projection)
  assert.equal(output.grid.length,9)
  assert.deepEqual(output.grid[4].annual,output.annual)
  assert(output.grid[1].annual.profit<output.grid[7].annual.profit)
  assert.equal(output.annual.profit,manualInputs.ytd_parent+output.remaining.profit)
  await req('/industry/evaluate','POST',{...projection,inputs:{...manualInputs,shares_yi:0}},422)
  const forecast={...projection,date:first.date,year:study.year,quarters:study.quarters,
    release_id:first.release_id,source:'isolated HTTP test',confirmed:true,annual:{profit:999}}
  await req('/industry/versions','POST',forecast,403,{Origin:'https://invalid.example'})
  for(const invalid of [{confirmed:false},{example:true},{source:' '},{run_id:waterRun.id},{year:2026}]){
    await req('/industry/versions','POST',{...forecast,...invalid},422)
  }
  assert.deepEqual((await req(versions)).versions,[])
  const stored=await req('/industry/versions','POST',forecast,201)
  assert.deepEqual(stored.annual,output.annual)
  assert.equal(stored.version,1)
  assert.equal(stored.period,'2025-09-30')
  assert.equal(stored.manual,true)
  const later=await req('/industry/versions','POST',{...forecast,inputs:{...manualInputs,rainfall:140}},201)
  assert.equal(later.version,2)
  assert(later.annual.profit>stored.annual.profit)
  const beforeReview=await req(reviews)
  assert.deepEqual(beforeReview.reviews,{})
  assert.deepEqual(beforeReview.stats.ids,[])
  assert.equal(beforeReview.stats.metrics.profit.mae,null)
  const note={code:'600900',version_id:stored.id,revision:0,release_id:first.release_id,cause:'  来水变化  ',
    lesson:'核对水头',trigger:'公告披露后再看',source:'隔离资料',actual:{profit:12345}}
  await req('/industry/reviews','POST',note,403,{Origin:'https://invalid.example'})
  for(const invalid of [{version_id:'unknown'},{release_id:'stale'},{lesson:'',source:'',cause:' ',trigger:''}]){
    await req('/industry/reviews','POST',{...note,...invalid},422)
  }
  const savedNote=await req('/industry/reviews','POST',note)
  assert.equal(savedNote.revision,1)
  assert.equal(savedNote.cause,'来水变化')
  assert.equal(savedNote.actual,null)
  // Two independent browser tabs edit the same revision. Exactly one write can win.
  const attempts=await Promise.all(['修订甲','修订乙'].map(lesson=>fetch(url+'/industry/reviews',{
    method:'POST',headers:{'Content-Type':'application/json',Cookie:cookie},body:JSON.stringify({...note,revision:1,lesson})
  })))
  assert.deepEqual(attempts.map(r=>r.status).sort(),[200,422])
  assert((await attempts.find(r=>!r.ok).json()).error)
  const winner=await attempts.find(r=>r.ok).json()
  assert.equal(winner.revision,2)
  assert(['修订甲','修订乙'].includes(winner.lesson))
  assert.deepEqual((await req(reviews)).reviews,{[stored.id]:winner})
  assert.equal((await req('/budget')).spent,0)
  await req('/budget','PUT',{limit:8})
  await req('/refreshes','POST',{},202)
  for(let i=0;i<50 && (await req('/jobs/latest')).status==='running';i++)await delay(100)
  assert.equal((await req('/jobs/latest')).status,'failed')
  assert.equal((await req('/screens')).release_id,first.release_id)
  await req('/session','DELETE')
  await req(lensPath,'GET',undefined,401)
  await req(reviews,'GET',undefined,401)
  await req(versions,'GET',undefined,401)
  await req('/documents','GET',undefined,401)
  await stop()
  env.CS_BATCH=''
  await start();await login()
  assert.equal((await req('/budget')).limit,8)
  assert.deepEqual((await req(archive)).plans[1],saved)
  const left=(await req(archive+'&id='+saved.id,'DELETE')).plans
  assert.equal(left.length,1)
  assert.equal(left[0].memo,'第二版')
  await req(archive+'&id='+saved.id,'DELETE',undefined,404)
  assert.deepEqual(await req(watchPath),watchBook)
  assert.deepEqual(await req(ledgerPath),ledgerBook)
  const eventCount=watchBook.alerts.length
  await changeWatch({action:'remove'})
  assert.equal(watchBook.items.length,0)
  assert.equal(watchBook.alerts.length,eventCount)
  assert(watchBook.unread>0)
  await changeWatch({action:'read_all'})
  assert.equal(watchBook.unread,0)
  assert.deepEqual(await req(ledgerPath),ledgerBook)
  console.log('PASS: private watchlist, alert deduplication, plan binding, holdings, edits, stale writes and restart')
  assert.equal((await req(sub)).version,1)
  const reopened=await req(lensPath)
  assert.equal(reopened.status,'complete')
  assert.deepEqual(reopened.verdict,changedVerdict)
  assert.deepEqual(reopened.verdict_history,[initialVerdict])
  assert.deepEqual(reopened.arguments,analysis.arguments)
  assert.deepEqual(reopened.evidence,analysis.evidence)
  assert.equal((await req(counterPath)).parent_id,lens.id)
  assert.deepEqual((await req(reviews)).reviews,{[stored.id]:winner})
  assert.equal((await req(waterPath)).industry_mode,2)
  const history=(await req(versions)).versions
  assert.deepEqual(history.map(v=>v.id),[later.id,stored.id])
  assert.deepEqual(history[1].inputs,manualInputs)
  assert.equal(history[1].actual,null)
  assert.deepEqual((await req('/industry/evaluate','POST',history[1])).annual,stored.annual)
  assert.equal((await req('/screens')).release_id,first.release_id)
  assert.equal((await req('/documents/'+doc.id+'/preview')).parts.length,2)
  await stop()
  const invalid=resolve(dir,'bad-batch')
  mkdirSync(invalid)
  writeFileSync(resolve(invalid,'manifest.json'),readFileSync('samples/real/manifest.json'))
  writeFileSync(resolve(invalid,'batch.json'),'{}')
  const verify=spawn(exe,['--check',invalid],{env,windowsHide:true,stdio:'ignore'})
  assert.equal((await once(verify,'exit'))[0],1)
  console.log('PASS: session, origin policy, historical cutoff, evidence, forecast, models, percentiles, private valuation history, liquidity, industry forecasting, review races, nine lenses, counterarguments, verdict history, mock isolation, upload, consent, rollback, restart, checksum')
}finally{await stop()}
