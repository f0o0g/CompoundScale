// Offline V1.7 owner round trip. Every issuer, disclosure and price is synthetic.
import assert from 'node:assert/strict'
import {createHash,randomBytes} from 'node:crypto'
import {spawn,spawnSync} from 'node:child_process'
import {once} from 'node:events'
import {mkdirSync,mkdtempSync,renameSync,rmSync,writeFileSync} from 'node:fs'
import {createServer} from 'node:net'
import {tmpdir} from 'node:os'
import {dirname,resolve} from 'node:path'
import {setTimeout as wait} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/compoundscale.exe':'build/compoundscale'))
const root=mkdtempSync(resolve(tmpdir(),'cs-v17-'))
const home=resolve(root,'home'),backup=resolve(root,'backup'),restored=resolve(root,'隔离 副本')
const env=Object.fromEntries(Object.entries(process.env).filter(([k])=>!/^CS_/i.test(k)))
Object.assign(env,{CS_AUTO_REFRESH:'0',CS_PYTHON:resolve(root,'no-collector'),CS_PASSWORD:randomBytes(18).toString('hex')})
const hydro='600900',alu='601600',other='600001'
const period='2025-09-30',initial='2025-10-31',cross='2025-11-03',late='2025-11-04',winter='2026-01-06'
const codes=[hydro,alu,other]
const securities=codes.map((code,i)=>{
  const profit=[240,85,50][i]*1e8,shares=[245,170,50][i]*1e8
  const q={period,pub:initial+' 14:15:00',revenue:640e8,profit,eps:null,net_profit:profit*1.1,source:'合成季报'}
  return {code,name:['长江电力','中国铝业','手填样本'][i],industry:['水电','铝业','其他'][i],
    has_h:code===alu,listed:'2003-11-18',earnings:[q,{...q,period:'2025-06-30',pub:'2025-08-21'}],
    filings:[],dividends:[],quotes:[{date:initial,close:[19,13,19][i]}],
    shares:[{date:'2025-01-01',pub:'2024-12-01',total:shares,a:i===1?130e8:shares,h:i===1?40e8:0}]}
})
function advance(date,closes){
  for(const [i,c] of securities.entries())c.quotes.push({date,close:closes[i]})
}
function batch(){
  const as_of=securities[0].quotes.at(-1).date
  const dest=resolve(home,'batches',as_of)
  mkdirSync(dest,{recursive:true})
  const data=JSON.stringify({as_of,complete:true,securities})
  writeFileSync(resolve(dest,'batch.json'),data)
  writeFileSync(resolve(dest,'manifest.json'),JSON.stringify({complete:true,files:[
    {path:'batch.json',sha256:createHash('sha256').update(data).digest('hex')}]}))
  return dest
}
let server,origin,cookie
async function request(path,body,expected=200){
  const r=await fetch(origin+'/api/v1/'+path,{method:body?'POST':'GET',headers:{Cookie:cookie,Origin:origin},
    redirect:'error',signal:AbortSignal.timeout(30000),body:body?JSON.stringify(body):undefined})
  const data=await r.json()
  assert.equal(r.status,expected,path+' '+(data.error||''))
  if(r.headers.get('set-cookie'))cookie=r.headers.get('set-cookie').split(';')[0]
  return data
}
async function start(path=home,source=''){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  origin='http://127.0.0.1:'+port
  cookie=''
  server=spawn(exe,[],{windowsHide:true,stdio:['ignore','ignore','inherit'],
    env:{...env,CS_HOME:path,CS_PORT:String(port),CS_BATCH:source}})
  await once(server,'spawn')
  for(let i=0;i<300;i++){
    if(server.exitCode!==null)throw Error('Temporary server failed')
    try{if((await fetch(origin+'/api/v1/session')).status===401)break}catch{}
    await wait(50)
  }
  await request('tracking?code='+hydro,undefined,401)
  await request('decisions',{},401)
  await request('session',{username:'owner',password:env.CS_PASSWORD})
}
async function stop(){
  if(!server||server.exitCode!==null||server.signalCode!==null)return
  const done=once(server,'exit')
  server.kill()
  await done
}
function cli(...args){
  const result=spawnSync(win?'python':'python3',['-X','utf8','-m','collector.backup',...args],
    {env,encoding:'utf8',windowsHide:true,timeout:60000})
  assert.equal(result.status,0,result.stderr)
  return JSON.parse(result.stdout)
}
const getTrack=code=>request('tracking?code='+code)
const decisions=code=>request('decisions?code='+code)
const watch=()=>request('portfolio/watch')
const versions=code=>request('fiscal/versions?code='+code)
const pending=(book,code)=>book.alerts.filter(a=>a.code===code&&a.kind==='fiscal_pending')
const token=t=>({revision:t.revision,release_id:t.release_id})
const move=(t,action,extra={},status=200)=>request('tracking',{action,code:t.code,valuation_id:t.current?.valuation_id,
  ...token(t),...extra},status)
async function makeQuote(code,t,trial){
  const {date,release_id}=t
  const identity={code,period,date,release_id}
  const c=await request('fiscal/context',identity)
  const snap={...identity,revision:c.revision,snapshot_id:c.snapshot_id}
  let base={method:'margin',revenue:150,parent_margin:10,shares_yi:50,preference:0,dividend_total:0}
  if(code!==other){
    base={method:'industry',mode:0,dividend_total:0}
    for(const f of c.modes[0].fields)if(!f.key.startsWith('ytd_')&&f.key!=='payout_pct')base[f.key]=f.example
    if(code===hydro)base.power=trial?570:600
  }
  const bear=code!==other
  const draft={scenarios:bear?{base,bear:{...base}}:{base},review:{}}
  const {review_hash}=await request('fiscal/evaluate',{...snap,draft})
  const confirm={...snap,draft,review_hash,confirmed:true,request_id:code+'-'+date,tracking:trial}
  if(trial){
    await request('fiscal/save',{...confirm,tracking:{...trial,revision:trial.revision-1}},422)
    await request('fiscal/save',{...confirm,tracking:{...trial,change_ids:['invented']}},422)
  }
  const v=await request('fiscal/save',confirm)
  if(trial)assert.deepEqual(v.tracking,trial)
  const prices={target_date:'2026-10-31',return_pct:10,reduce_pct:6,exit_pct:3,safety_pct:20,
    ex_dividend:true,pe:bear?{base:20,bear:17}:{base:14},pe_reason:'本地合成样本'}
  const q=await request('fiscal/price',{...identity,id:v.id,review_id:v.review_id,review_hash,prices,
    listed:c.listed,share_class:c.share_class,snapshot_id:c.snapshot_id,target_year:c.target_year,
    confirmed:true,request_id:code+'-price-'+date})
  return {valuation_id:q.id,forecast_id:v.id,review_hash,previous_id:t.current?.valuation_id||''}
}

try{
  await start(home,batch())
  const quotes={}
  for(const code of codes){
    const t=await getTrack(code)
    const q=quotes[code]=await makeQuote(code,t)
    await move(t,'bind',{...q,review_hash:'stale'},422)
    const bound=await move(t,'bind',{...q,buy:999})
    await move(t,'bind',q,422)
    assert.equal(bound.current.pending,false)
    if(code===other)assert.equal(bound.current.buy,null)
    else assert(bound.current.buy>2&&bound.current.buy<securities[codes.indexOf(code)].quotes[0].close,
      'invalid initial threshold '+code+' '+bound.current.buy)
  }
  const opts=await decisions(hydro)
  const decision={code:hydro,...token(opts),action:'watch',date:initial,request_id:'wait-annual',
    valuation_id:quotes[hydro].valuation_id,judgment:'关注来水',reason:'等待年报核实，未成交',
    counter:'售电量低于预期',next:'核对年度售电量',simulated:true}
  const first=await request('decisions',decision)
  assert.equal(first.decisions[0].timing,'simulation')
  assert.deepEqual(await request('decisions',decision),first)
  await request('decisions',{...decision,request_id:'stale'},422)
  assert.deepEqual((await request('notes')).notes,[])
  assert.equal((await request('portfolio/ledger')).transactions.length,0)
  // Exercise an actual (offline mock) research verdict and the original
  // transaction schema. Later changes must not rewrite the private decision.
  const run=await request('research',{kind:'lens',code:other,cutoff:initial,year:2025,skill_id:'buffett',
    thesis:'合成测试，利润能否持续？',release_id:opts.release_id,card_ids:['income']})
  const route='research/'+run.id+'/'
  const preview=await request(route+'preview',{mode:'mock',selections:[]})
  const analysis=await request(route+'send',{request_id:'mock-v17',confirmed:true,fingerprint:preview.fingerprint})
  assert.equal(analysis.mode,'mock')
  const verdict={revision:0,stance:'watch',conclusion:'原始判断',next:'利润与现金流',
    checks:analysis.arguments.map(()=>'pending')}
  await request(route+'verdict',verdict)
  const trade={code:other,kind:'buy',date:initial,shares:100,price:19,fee:5}
  const ledger=await request('portfolio/ledger',{...trade,...token(await request('portfolio/ledger')),action:'add'})
  const id=ledger.transactions[0].id
  const executed={...decision,code:other,action:'buy',simulated:false,reason:'合成测试入账',run_id:run.id,
    verdict_revision:1,valuation_id:quotes[other].valuation_id,request_id:'linked',transaction_id:id,
    ...token(await decisions(other))}
  const linked=await request('decisions',executed)
  assert.equal(linked.decisions[0].judgment,'原始判断')
  assert.equal(linked.decisions[0].transaction.amount_fen,190000)
  await request(route+'verdict',{...verdict,revision:1,conclusion:'后续判断'})
  await request('portfolio/ledger',{...trade,...token(ledger),action:'update',id,price:18})
  const after=(await decisions(other)).decisions[0]
  assert.equal(after.judgment,'原始判断')
  assert.equal(after.transaction_status,'流水已变更')
  assert.equal(after.transaction.amount_fen,190000)
  await request('portfolio/watch',{action:'update',code:hydro,buy:3,...token(await watch())})
  await stop()
  // One restart processes all three trading dates. The correction arrives
  // exactly at the close, one second late, or with only a publication date.
  for(const [i,c] of securities.entries())c.earnings.push({...c.earnings[0],profit:c.earnings[0].profit-10e8,
    source:'合成更正',pub:cross+[' 15:00:00',' 15:00:01',''][i]})
  securities[1].earnings.push({...securities[1].earnings[1],profit:66e8,pub:cross+' 14:00:00'})
  advance(cross,[5,2,5])
  advance(late,[2,2,5])
  advance(winter,[19,13,19])
  await start(home,batch())
  let book=await watch()
  for(const code of codes){
    assert.deepEqual(pending(book,code).map(x=>x.date),[code===hydro?cross:late])
    const item=book.items.find(it=>it.code===code)
    assert(item.fiscal.pending)
    assert.deepEqual(item.fiscal.active,[])
  }
  assert.deepEqual(book.alerts.filter(a=>a.code===hydro&&a.date===cross).map(a=>a.kind),['fiscal_pending'])
  assert(book.alerts.some(a=>a.code===alu&&a.kind==='report'&&a.date===cross))
  assert(book.alerts.some(a=>a.code===alu&&a.kind==='fiscal_buy'&&a.date===cross))
  assert(book.alerts.some(a=>a.code===hydro&&a.kind==='buy'&&a.date===late))
  assert(!book.alerts.some(a=>a.code===hydro&&a.kind==='fiscal_buy'))
  const a=await getTrack(alu)
  let al=await move(a,'observe',{field:'base.price',period:'2025-10',unit:'美元/吨',scope:'单月含税现货',
    value:1990,pub:'2025-11-12',source:'合成月报'})
  const mismatch=al.current.changes.at(-1)
  assert.equal(mismatch.delta,null)
  assert.match(mismatch.missing,/2025-11.*2025-12.*不可直接比较/)
  al=await move(al,'confirm',{reason:'区分现货与结算，复核后沿用原预测'})
  assert.equal(al.current.pending,false)
  assert.equal((await watch()).alerts.filter(a=>a.code===alu&&a.kind==='fiscal_buy').length,1)
  const h=await getTrack(hydro)
  const field=h.current.fields.find(x=>x.field==='base.power')
  const evidence={...field,value:570,pub:'2026-01-05',source:'合成公告 · 表一'}
  await move(h,'observe',{...evidence,pub:winter},422)
  let t=await move(h,'observe',evidence)
  const delta=t.current.changes.at(-1)
  assert.deepEqual([delta.old,delta.value,delta.delta,delta.pct,delta.source],[600,570,-30,-5,evidence.source])
  await move(t,'observe',evidence,422)
  assert.equal((await versions(hydro)).versions.length,1)
  assert.equal((await versions(hydro)).valuations.length,1)
  book=await request('portfolio/watch',{action:'read_all',...token(await watch())})
  assert.equal(book.unread,0)
  assert.equal(pending(book,hydro).length,2)
  await stop()
  await start()
  assert.deepEqual(await watch(),book)
  t=await getTrack(hydro)
  assert(t.current.pending)
  const trial={valuation_id:t.current.valuation_id,revision:t.revision,change_ids:[delta.id],checked:true}
  const replacement=await makeQuote(hydro,t,trial)
  assert.deepEqual(await getTrack(hydro),t)
  await move(t,'bind',{...replacement,previous_id:'other'},422)
  const fresh=await move(t,'bind',replacement)
  assert.equal(fresh.history[0].valuation_id,quotes[hydro].valuation_id)
  assert.equal(fresh.history[0].pending,true)
  assert.equal(fresh.current.pending,false)
  assert.equal((await versions(hydro)).versions.length,2)
  await stop()
  securities[0].earnings.push({...securities[0].earnings[0],period:'2025-12-31',pub:'2026-03-24',
    source:'合成年报',profit:275e8})
  advance('2026-03-25',[10,13,19])
  await start(home,batch())
  const reviewed=await decisions(hydro)
  assert.equal(reviewed.reports[0].period,'2025-12-31')
  assert.deepEqual(reviewed.decisions,first.decisions)
  assert.equal((await getTrack(hydro)).current.pending,true)
  const before=await watch(),track=await getTrack(hydro)
  await stop()
  const created=cli('create','--home',home,'--output',backup)
  assert.equal(created.summary.decisions,2)
  assert.equal(created.summary.tracked_valuations,3)
  assert.equal(created.summary.pending_reviews,2)
  // Exercise terminal expiration after the frozen backup point, including
  // a temporarily muted stock. Neither a read nor a reason can revive it.
  await start()
  await request('portfolio/watch',{action:'update',code:alu,enabled:false,...token(await watch())})
  await stop()
  advance('2026-11-02',[5,2,5])
  await start(home,batch())
  for(const code of codes){
    const expired=await getTrack(code)
    assert(expired.current.pending&&expired.current.invalid)
    await move(expired,'confirm',{reason:'不可复用的过期版本'},422)
  }
  assert(!pending(await watch(),alu).some(a=>a.date==='2026-11-02'))
  await stop()
  renameSync(home,resolve(root,'disconnected'))
  cli('verify','--backup',backup)
  const report=cli('restore','--backup',backup,'--target',restored)
  assert.deepEqual(report.original,report.restored)
  await start(restored)
  assert.deepEqual((await request('recovery')).restored,created.summary)
  assert.deepEqual(await decisions(hydro),reviewed)
  assert.equal((await decisions(other)).decisions[0].transaction.amount_fen,190000)
  assert.deepEqual(await getTrack(hydro),track)
  assert.deepEqual(await watch(),before)
  await stop()
  console.log('PASS V1.7: cutoff, independent rules, operating data, review, repricing, decisions, restart and isolated restore',track.release_id)
}finally{
  await stop()
  if(dirname(root)===resolve(tmpdir())&&root.startsWith(resolve(tmpdir(),'cs-v17-')))
    rmSync(root,{recursive:true,force:true,maxRetries:5})
}
