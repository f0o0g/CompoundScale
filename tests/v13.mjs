// Run from the repository root, optionally passing an archived full batch as argv[3].
// Use a separate local service without network collectors, secrets or user storage.
import assert from 'node:assert/strict'
import {createHash,randomBytes} from 'node:crypto'
import {mkdtempSync,rmSync,writeFileSync,mkdirSync,readFileSync} from 'node:fs'
import {spawn,spawnSync} from 'node:child_process'
import {tmpdir} from 'node:os'
import {resolve,dirname} from 'node:path'
import {once} from 'node:events'
import {createServer} from 'node:net'
import {setTimeout as wait} from 'node:timers/promises'

const win=process.platform==='win32'
const exe=resolve(process.argv[2]||(win?'build/compoundscale.exe':'build/compoundscale'))
const env=Object.fromEntries(Object.entries(process.env).filter(([k])=>!/^CS_/i.test(k)))
const home=mkdtempSync(resolve(tmpdir(),'cs-v13-'))
const password=randomBytes(16).toString('hex')
const hash=b=>createHash('sha256').update(b).digest('hex')
const write=(file,data)=>writeFileSync(file,JSON.stringify(data))
const metrics=Object.fromEntries(['pe','pb','yield','dps_yield','roe','roic','fcf','debt_ratio','cash_conversion_5y',
  'interest_coverage'].map(k=>[k,{op:'≥',value:''}]))
const filters={metrics,board:'',industry:'',query:'',only_favorites:false,favorites:[],status:0,
  sort:'code',direction:1,finance_view:false,page_size:10}

function candidate(){
  const old=resolve(home,'old'),batch=resolve(home,'checked'),input=resolve(home,'input.json')
  const as_of='2025-10-31',listed='2000-01-01',code='600010'
  const quote={code,listed,name:'合成测试',quotes:[{date:'2025-10-30',close:10},{date:as_of,close:12}],
    shares:[],filings:[],dividends:[]}
  mkdirSync(old)
  const raw=JSON.stringify({as_of,complete:true,securities:[quote]})
  writeFileSync(resolve(old,'batch.json'),raw)
  write(resolve(old,'manifest.json'),{complete:true,files:[{path:'batch.json',sha256:hash(raw)}]})
  const notice='Synthetic test only. Shares 10000, excluded 100, dividend 1188.'
  writeFileSync(resolve(home,'notice.txt'),notice)
  const ref={raw_path:'notice.txt',raw_sha256:hash(notice),locator:'第 1 行',source:'https://example.invalid/notice'}
  const annual={...ref,period:'2024-12-31',profit:6000,equity:50000,pub:'2025-03-01'}
  write(input,{reviewed:true,units:{amount:'CNY',shares:'shares'},securities:[{code,listed,
    filings:[annual,{...annual,profit:12000,pub:'2025-10-30 15:00:01'}],
    shares:[{...ref,date:'2025-01-02',total:10000,a:10000,h:0,other:0,pub:'2025-01-01'}],
    dividends:[{...ref,id:'event',year:2024,pub:'2025-05-05',ex:'2025-05-07',paid:'2025-05-07',
      record_a:10000,buyback_a:100,base_a:9900,per_ten:1.2,cash_a:1188}],
    dividend_reviews:[{...ref,since:'2024-01-01',until:as_of,ids:['event'],zero:false,pub:'2025-10-31 14:59'}]
  }]})
  const proc=spawnSync(process.argv[4]||(win?'python':'python3'),
    ['-m','collector.evidence','--previous',old,'--input',input,'--output',batch],{encoding:'utf8',env,windowsHide:true})
  assert.equal(proc.status,0,proc.stderr)
  assert.equal(JSON.parse(proc.stdout).reviews,1)
  return batch
}

async function verify(batch,synthetic){
  const probe=createServer().listen(0,'127.0.0.1')
  await once(probe,'listening')
  const port=probe.address().port
  await new Promise(done=>probe.close(done))
  const origin='http://127.0.0.1:'+port
  const api=origin+'/api/v1'
  const proc=spawn(exe,[],{windowsHide:true,stdio:['ignore','ignore','inherit'],env:{
    ...env,CS_BATCH:batch,CS_PORT:String(port),CS_PASSWORD:password,CS_AUTO_REFRESH:'0',
    CS_HOME:resolve(home,synthetic?'fixture':'snapshot')}})
  try{
    for(let tries=0;tries<450;tries++){
      if(proc.exitCode!=null)throw Error('Test service stopped')
      try{if((await fetch(api+'/session')).status===401)break}catch{}
      await wait(100)
    }
    const auth=await fetch(api+'/session',{method:'POST',body:JSON.stringify({username:'owner',password})})
    assert.equal(auth.status,200)
    const headers={Cookie:auth.headers.get('set-cookie').split(';')[0],'Content-Type':'application/json'}
    async function get(path,payload){
      const response=await fetch(api+path,{method:payload?'POST':'GET',headers,body:JSON.stringify(payload)})
      const data=await response.json()
      assert.equal(response.status,200,data.error||path)
      return data
    }
    const screen=await get('/screens')
    const {date,release_id,rows}=screen
    const coverage=await get('/history/coverage?release_id='+release_id)
    const stocks=new Map(coverage.rows.map(r=>[r.code,r]))
    for(const row of rows)assert.equal(stocks.get(row.code).strict_yield,row.yield)
    const codes=rows.map(r=>r.code).sort()
    const draft={name:'全量结果验证',date,release_id,basis:'rolling',view:'a',universe:'all',filters,codes}
    const summary=await get('/saved-screens',draft)
    const result=await get('/saved-screens/'+summary.id)
    assert.deepEqual(result.codes,codes)
    assert.deepEqual(result.rows,[...rows].sort((a,b)=>a.code.localeCompare(b.code)))
    const active={...filters,status:1,sort:'pe',direction:-1,metrics:{...metrics,pe:{op:'≥',value:10}}}
    // Resolve tied PE values using the original published order, which can differ from code order.
    const expected=rows.filter(r=>r.pe!=null&&r.pe>=10).sort((a,b)=>b.pe-a.pe).map(r=>r.code)
    const ordered=await get('/saved-screens',{...draft,name:'按 PE 排序',filters:active,codes:expected})
    assert.equal(ordered.count,expected.length)
    const code=synthetic?'600010':'600900'
    const detail=await get('/securities/'+code+'/disclosures?date='+date+'&release_id='+release_id)
    assert.equal(detail.release_id,release_id)
    if(synthetic){
      const before=await get('/screens?date=2025-10-30')
      assert.equal(before.rows[0].pe,100000/6000)
      assert.equal(before.rows[0].yield,null)
      assert.equal(rows[0].pe,10)
      assert(Math.abs(rows[0].yield-.99)<1e-9)
      assert.equal(detail.dividends[0].buyback_a,100)
      assert.equal(detail.rolling.amount_a,1188)
      assert.equal(detail.annual.amount_a,1188)
      assert.equal(detail.filings[1].state,'superseded')
    }else{
      assert(rows.length>=2000)
      assert.equal(screen.coverage_complete,true)
      assert.equal(detail.code,code)
    }
    console.log('PASS:',JSON.stringify({date,release_id,saved:result.count,ordered:ordered.count,
      checked:detail.code,roster_gaps:coverage.roster_gaps.length,strict:screen.status_counts.yield.valid}))
  }finally{
    if(proc.exitCode===null&&proc.signalCode===null){const done=once(proc,'exit');proc.kill();await done}
  }
}
try{
  const batch=candidate()
  await verify(batch,true)
  const index=JSON.parse(readFileSync(resolve(batch,'batch.json'),'utf8')).evidence_files
  writeFileSync(resolve(batch,Object.keys(index)[0]),'tampered')
  const bad=spawnSync(exe,['--check',batch],{env,windowsHide:true})
  assert.equal(bad.status,1,'altered raw document accepted')
  if(process.argv[3])await verify(resolve(process.argv[3]),false)
}finally{
  if(dirname(home)===resolve(tmpdir())&&home.startsWith(resolve(tmpdir(),'cs-v13-')))
    rmSync(home,{recursive:true,force:true,maxRetries:5})
}
