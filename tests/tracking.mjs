// node --experimental-strip-types --test tests/tracking.mjs
import {test} from 'node:test'
import assert from 'node:assert/strict'
import {bindRequest,historicalTrack,selectedChanges,trialDraft,trialRequest,verifyTrial} from '../web/src/tracking.ts'

const code='600900',date='2025-10-31',period='2025-09-30',listed='2003-11-18'
const original={code,date,period,listed,share_class:'A',target_year:2025,release_id:'r1',cards:[
  {id:'unchanged',body:'原文',status:'verified'},{id:'correction',body:'原披露',status:'verified'},
  {id:'removed',body:'后续失效',status:'verified'}]}
const fresh={...original,date:'2026-01-09',release_id:'r2',cards:[
  original.cards[0],{...original.cards[1],body:'更正数据'},{...original.cards[2],status:'missing'}]}
const forecast={...original,id:'f1',context:original,draft:{
  scenarios:{base:{method:'industry',power:600,tariff:.25},bear:{method:'industry',power:500}},
  ai_id:'prior',note:'旧版',review:{
    'base.tariff':{action:'adopt',locked:true,reason:'原值',evidence_ids:['unchanged','correction','removed']},
    'base.power':{action:'edit',locked:false,reason:'手调',evidence_ids:['correction']}}}}
const operating={id:'power-change',field:'base.power',label:'售电量',kind:'operations',
  old:600,value:570,period:'2025-10~2025-12',unit:'亿千瓦时',scope:'合并口径 · 对外售电',
  old_period:'2025-10~2025-12',old_unit:'亿千瓦时',old_scope:'合并口径 · 对外售电',
  source:'合成公告，第 2 页',pub:'2026-01-08',missing:'',impact:true,invalid:false}
const reference={id:'quarter-price',field:'',kind:'operations',impact:false,missing:'口径不一致'}
const current={valuation_id:'v1',forecast_id:'f1',code,changes:[operating,reference]}
const track={current,date:fresh.date,release_id:'r2',revision:3,code,
  history:[{...current,valuation_id:'v0',forecast_id:'f0'}]}
const quote={id:'v2',forecast_id:'f2',date:fresh.date,review_hash:'h2',prices:{target_date:'2026-10-31'},code}

test('binding sends version identifiers, never browser-supplied prices or assumed limits',()=>{
  const input=bindRequest(track,{...quote,valuation:{buy_limit:999}})
  assert.deepEqual(input,{action:'bind',code,revision:3,release_id:'r2',valuation_id:'v2',previous_id:'v1',
    forecast_id:'f2',review_hash:'h2'})
  assert.equal(bindRequest({...track,current:null},quote).previous_id,'')
  for(const change of [{code:'601600'},{id:'v1'},{date:'2027-01-01'},{prices:{target_date:'2025-10-31'}}])
    assert.throws(()=>bindRequest(track,{...quote,...change}))
})

test('old notifications point only to the matching company and immutable valuation',()=>{
  assert.equal(historicalTrack(track,'v0').forecast_id,'f0')
  assert.equal(historicalTrack(track,'v1'),undefined)
  assert.equal(historicalTrack(track,'not-found'),undefined)
  assert.equal(historicalTrack({...track,code:'601600'},'v0'),undefined)
  assert.equal(historicalTrack({...track,current:null},'v0').forecast_id,'f0')
})

test('the requested change list must be nonempty, unambiguous and still available',()=>{
  for(const ids of [[],['unknown'],[operating.id,operating.id]])assert.throws(()=>trialRequest(track,ids))
  const other={...operating,id:'another'}
  assert.throws(()=>selectedChanges({...current,changes:[operating,other]},[operating.id,other.id]),/同一假设/)
  assert.throws(()=>trialRequest({...track,current:null},[operating.id]))
})

test('opening a trial checks the complete binding and market revision again',()=>{
  const ids=[operating.id,reference.id],trial=trialRequest(track,ids)
  ids.length=0
  assert.deepEqual(verifyTrial(trial,track),[operating,reference])
  for(const change of [{current:null},{revision:4},{date:'2026-01-12'},{release_id:'r3'},{code:'601600'},
    ...[{code:'601600'},{forecast_id:'f2'},{valuation_id:'v2'},{changes:[]}].map(c=>({current:{...current,...c}}))])
    assert.throws(()=>verifyTrial(trial,{...track,...change}))
  assert.throws(()=>verifyTrial({...trial,source:{...trial.source,checked:false}},track))
})

test('selected like-for-like operations change only the base field in an independent trial',()=>{
  const before=JSON.stringify(forecast)
  const d=trialDraft(forecast,fresh,[operating,reference])
  assert.equal(d.scenarios.base.power,570)
  assert.equal(d.scenarios.base.tariff,.25)
  assert.equal(d.scenarios.bear.power,500)
  assert.equal(d.ai_id,undefined)
  assert.equal(d.review['base.power'].action,'manual')
  assert.match(d.review['base.power'].reason,/合成公告/)
  assert.deepEqual(d.review['base.tariff'].evidence_ids,['unchanged'])
  assert.equal(d.review['base.tariff'].action,'manual')
  assert.equal(d.review['base.tariff'].locked,true)
  assert.equal(JSON.stringify(forecast),before)
  assert.equal(trialDraft(forecast,fresh,[reference]).scenarios.base.power,600)
})

test('changed units, tax basis, scope, periods and missing values can never be pasted',()=>{
  for(const change of [{scope:'含税参考价'},{period:'2025-10'},{unit:'千瓦时'},{missing:'缺十一月'},
    {impact:false},{kind:'filing'},{invalid:true},{old:601},{value:null},{value:NaN},{field:'bear.power'}])
    assert.throws(()=>trialDraft(forecast,fresh,[{...operating,...change}]))
  assert.equal(trialDraft(forecast,fresh,[{...operating,value:0}]).scenarios.base.power,0)
})

test('a changed listing, period or share class blocks carry-forward into a new snapshot',()=>{
  for(const c of [{listed:'2026-01-01'},{date:'2025-10-30'},{period:'2025-06-30'},{target_year:2026},
    {share_class:'H'},{code:'601600'}])assert.throws(()=>trialDraft(forecast,{...fresh,...c},[operating]))
})

test('legacy manual forecasts without an audit map remain available for trial',()=>{
  const v={...forecast,draft:{scenarios:{base:{method:'margin',revenue:20}}}}
  const d=trialDraft(v,fresh,[reference])
  assert.deepEqual(d.review,{})
  assert.equal(d.scenarios.base.revenue,20)
  assert.equal(v.draft.review,undefined)
})
