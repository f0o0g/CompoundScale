// node --experimental-strip-types --test tests/sourceTrial.mjs
import {test} from 'node:test'
import assert from 'node:assert/strict'
import {canExport,drillRestored,matchesRequest,matchingRows,readCandidate,reportFile} from '../web/src/sourceTrial.ts'

const terms={personal:true,retention:true,cloud:null,export:null,multi_user:false,reference:'仅用于合成试验',
  annual_cny:0,saved_minutes:null,delay_minutes:10,requests_per_minute:5}
const code='600900',hash='c'.repeat(64),raw_path='private/archive.json'
const record={period:'2025-09-30',pub:'2025-10-30',profit:100,source:'演练',locator:'第 2 页',raw_path}
const stock={code,listed:'2003-11-18',filings:[record]}
const candidate={schema:1,provider:'合成样本',terms,captured_at:'2025-11-01 12:00:00',
  units:{amount:'CNY',price:'CNY/share',shares:'shares',fx:'CNY/HKD',h_price:'HKD/share'},
  originals:{[raw_path]:hash},securities:[stock]}
const file=changes=>new File([JSON.stringify({...candidate,...changes})],'trial.json')
const request={release_id:'v1',date:'2025-10-31',period:'',sample:'20',candidate}
const {provider,captured_at}=candidate
const coverage={roster_days:2,member_sessions:2,priced:1,suspended:0,untraded:0,missing:1}
const history={sessions:2,base:coverage,candidate:{...coverage,priced:2,missing:0}}
const report={...request,candidate:undefined,cutoff_at:'2025-10-31 15:00:00',provider,captured_at,terms,
  rows:[{code,raw_path,base:null,candidate:100,status:'added',candidate_unit:'元',candidate_source:'演练'}],
  decision:'继续使用免费源。',history,originals:candidate.originals,source_index:{source:raw_path}}
const drill={before:{release_id:'v1',digest:hash,source_index:report.source_index},activated_digest:'b'.repeat(64),group:'filings',switched:1,restored:true,
  failures:['权限失效','额度耗尽','收盘价异常'].map(reason=>({reason,restored:true,digest:hash,missing:2}))}

test('permissions are explicit before uploading, including on cloud servers',async()=>{
  assert.deepEqual(await readCandidate(file(),false),candidate)
  await assert.rejects(readCandidate(file(),true),/云端/)
  await readCandidate(file({terms:{...terms,cloud:true}}),true)
  for(const changed of [{personal:'true'},{retention:false},{personal:null}])
    await assert.rejects(readCandidate(file({terms:{...terms,...changed}}),false),/文件未上传/)
})

test('malformed, oversized or raw provider files are not sent to the server',async()=>{
  await assert.rejects(readCandidate({size:10*1024*1024+1},false),/10 MiB/)
  await assert.rejects(readCandidate(new File(['{'],'bad.json'),false),/JSON/)
  for(const invalid of [{token:'bad'},{schema:0},{provider:''},{originals:undefined},{securities:null},{securities:[]},
    {terms:{...terms,reference:''}},{terms:{...terms,token:'bad'}},{units:{...candidate.units,amount:'万元'}},
    {originals:{[raw_path]:'raw data'}},{securities:[{...stock,responses:[]}]}])
    await assert.rejects(readCandidate(file(invalid),false),/候选 JSON/)
  const filing=changes=>file({securities:[{...stock,filings:[{...record,...changes}]}]})
  for(const change of [{locator:{token:'bad'}},{source:'test?api_key=secret'},{raw_sha256:'bad'},{verified:true},
                        {raw_path:'wrong.json'},{token:'bad'}])
    await assert.rejects(readCandidate(filing(change),false),/候选 JSON/)
  await readCandidate(filing({verified:true,raw_sha256:hash}),false)
})

test('only free reports or expressly exportable candidates can be downloaded',()=>{
  assert.equal(canExport({provider:''}),true)
  const approved={...candidate,terms:{...terms,export:true}}
  for(const permission of [undefined,null,false,'true',true]){
    const trial={...report,terms:{...terms,export:permission}}
    assert.equal(canExport(trial,approved),permission===true)
    assert.equal(canExport(trial,candidate),false)
    assert.equal(canExport(trial),false)
    assert.throws(()=>reportFile(trial,candidate),/授权/)
  }
})

test('a response must match the original version, close, period, provider, authorization and rehearsal',()=>{
  assert.equal(matchesRequest(report,request),true)
  const base={...request,candidate:undefined}
  assert.equal(matchesRequest({...report,provider:'',captured_at:undefined},base),true)
  for(const changed of [{release_id:'v2'},{date:'2025-10-30'},{period:'2024-12-31'},{sample:'all'},
    {cutoff_at:'2025-10-31 15:00:01'},{provider:'另一个来源'},{captured_at:''},{terms:{...terms,export:true}},{drill}])
    assert.equal(matchesRequest({...report,...changed},request),false)
  assert.equal(matchesRequest({...report,drill},{...request,drill:'filings'}),true)
})

test('rollback requires three independent failures and restoration of the same snapshot',()=>{
  assert.equal(drillRestored({...report,drill:{...drill,activated_digest:hash}}),false)
  assert.equal(drillRestored({...report,drill}),true)
  for(const changes of [{restored:false},{failures:drill.failures.slice(1)},{failures:Array(3).fill(drill.failures[0])},
    {before:{...drill.before,digest:'mismatch'}},{before:{...drill.before,release_id:'other'}}])
    assert.equal(drillRestored({...report,drill:{...drill,...changes}}),false)
})

test('both downloads omit raw paths, indexes, unexpected fields and nested drill manifests',()=>{
  const approved={...candidate,terms:{...terms,export:true}}
  const trial={...report,terms:approved.terms,drill,raw_response:{token:'bad'},rows:[...report.rows,{code:'601600'}]}
  for(const filtered of [undefined,report.rows]){
    const text=reportFile(trial,approved,filtered)
    assert.doesNotMatch(text,/archive.json|originals|source_index|raw_|token/)
    const output=JSON.parse(text)
    assert.equal(output.rows.length,filtered?1:2)
    assert.equal(output.rows[0].candidate,100)
    assert.equal(output.rows[0].candidate_unit,'元')
    assert.equal(output.terms.reference,terms.reference)
    assert.equal(output.drill?.before.digest,filtered?undefined:hash)
    assert.deepEqual(output.history,filtered?undefined:history)
  }
})

test('category, field, discrepancy and search filters apply to every page',()=>{
  const row={code:'600900',name:'长江电力',group:'dividends',field:'cash_a',key:'FY2025',status:'added'}
  const other={...row,status:'conflict'}
  const rows=[...Array(20).fill(other),row,{...row,field:'base_a'},{...row,group:'shares'}]
  for(const text of ['长江','600','fy2025'])
    assert.deepEqual(matchingRows(rows,'dividends','cash_a','added',text),[row])
  assert.equal(matchingRows(rows,'','','conflict','').length,20)
  assert.equal(matchingRows(rows,'','','','').length,rows.length)
})
