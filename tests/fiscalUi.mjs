// node --experimental-strip-types --test tests/fiscalUi.mjs
import {test} from 'node:test'
import assert from 'node:assert/strict'
import {addShareChange,cases,choose,cleanPrices,copy,decision,draftRequest,fields,identity,linked,matches,newDraft,newPrices,
  prefill,priceIssue,priceRequest,quoteMatches,reviewRecord,savedForecast,snapshot,sources,suggestedPrices,
  newReview,operatingConflict,reviewInput,switchMethod,unlistedPayments,windowName,fiscalYears} from '../web/src/fiscal.ts'

test('fiscal years group the preceding annual report with up to three in-year reports',()=>{
  const periods=['2026-03-31','2026-09-30','2025-12-31','2026-06-30','2026-03-31','2026-12-31','2024-12-31']
  const years=fiscalYears(periods)
  assert.deepEqual([...years.keys()],[2027,2026,2025])
  assert.deepEqual(years.get(2026).map(p=>p.period),['2026-09-30','2026-06-30','2026-03-31','2025-12-31'])
  assert.deepEqual(years.get(2026).map(p=>p.months),['10–12 月','7–12 月','4–12 月','1–12 月'])
  assert.deepEqual(years.get(2027),[{period:'2026-12-31',year:2027,report:'2026 年报',forecast:'全年',months:'1–12 月'}])
})

test('a partial history offers only supplied periods and skips absent years',()=>{
  const years=fiscalYears(['2018-06-30','2025-03-31','2024-12-31'])
  assert.deepEqual([...years.keys()],[2025,2018])
  assert.deepEqual(years.get(2025).map(p=>p.report),['2025 一季报','2024 年报'])
  assert.equal(years.get(2018).length,1)
  assert.equal(fiscalYears([]).size,0)
})

const code='600900',date='2025-10-31',period='2025-09-30',release_id='sample',snapshot_id='snapshot-1'
const listed='2003-11-18',share_class='A',request_id='save-3',review_id='review-3',review_hash='hash-3'
const context={code,date,period,release_id,snapshot_id,listed,share_class,target_year:2025,revision:2}
const link={code,date,release_id,id:'forecast-3'}
const version={...link,period,listed,context,snapshot_id,target_year:2025,revision:3,request_id,review_hash,review_id}
const suggestion={scenario:'base',field:'revenue',unit:'亿元',value:42,status:'valid',
  refs:[{id:'a',quote:'销量'},{id:'b',quote:'单价'},{id:'a',quote:'同比'}]}
const analysis={purpose:'analysis',snapshot_id,method:'margin',suggestions:[suggestion]}
const prices={pe:{base:10,bear:9,bull:''},pe_reason:'合成试算',target_date:'2026-10-31',ex_dividend:true,
  return_pct:10,reduce_pct:6,exit_pct:0,safety_pct:20}

test('supplemental review keeps signed values and zero separately from blanks',()=>{
  const note=newReview()
  note.observed={cost:'',minority:-1,cash:0}
  assert.deepEqual(reviewInput(note).observed,{minority:-1,cash:0})
  assert.deepEqual(newReview().observed,{})
})

test('only add missing verified A distributions for the selected year, using participating shares',()=>{
  const event={id:'mid',year:2025,ex:'2025-08-20',paid:'2025-08-21',base_a:8e8,per_ten:2.5}
  const c={...context,cards:[{status:'verified',event},{status:'pending',event:{...event,id:'pending'}},
    {status:'verified',event:{...event,year:2024}},{status:'verified',event:{...event,share_class:'H'}}]}
  const rows=unlistedPayments(c,{shares_yi:10})
  assert.deepEqual(rows,[{id:'mid',share_class:'A',year:2025,status:'paid',amount:2,shares_yi:8,
    ex_date:event.ex,pay_date:event.paid}])
  assert.deepEqual(unlistedPayments(c,{dividends:rows}),[])
})

test('four reporting windows expose prior-year adjustments only for an annual starting point',()=>{
  const windows={'03-31':'第二至第四季度','06-30':'下半年','09-30':'第四季度','12-31':'次年全年'}
  for(const [end,name] of Object.entries(windows)){
    const c={...context,period:'2025-'+end}
    assert.equal(windowName(c.period),name)
    for(const method of ['margin','detail','industry']){
      const keys=fields(c,{method}).map(f=>f.key)
      assert.equal(keys.includes('prior_cost'),end==='12-31')
      assert.equal(keys.includes('prior_price'),end==='12-31'&&method==='industry')
      assert.equal(keys.includes('parent_margin'),method==='margin')
      assert.equal(keys.includes('minority'),method==='detail')
      assert.equal(keys.includes('known_power'),method==='industry')
      assert.equal(keys.includes('revenue'),method!=='industry')
    }
  }
})

test('prefill uses only active scenarios, accepts zero and keeps evidence separate for each decision',()=>{
  const d=newDraft(),values={bear:0,base:42,bull:56}
  assert.deepEqual(cases,['bear','base','bull'])
  const suggestions=cases.map(scenario=>({...suggestion,scenario,value:values[scenario]}))
  const run={...analysis,suggestions}
  prefill(context,d,run)
  assert.deepEqual(d.scenarios,{base:{method:'margin',revenue:42}})
  assert.deepEqual(Object.keys(d.review),['base.revenue'])
  d.scenarios.bear={method:'margin'}
  d.scenarios.bull={method:'margin'}
  prefill(context,d,run)
  for(const s of cases){
    assert.equal(d.scenarios[s].revenue,values[s])
    assert.deepEqual(d.review[s+'.revenue'],{action:'adopt',evidence_ids:['a','b'],locked:false,reason:''})
  }
  d.review['bear.revenue'].evidence_ids.pop()
  assert.deepEqual(d.review['bull.revenue'].evidence_ids,['a','b'])
  assert.equal(suggestion.refs.length,3)
})

test('stale snapshots, search plans, incompatible paths and unverified fields cannot fill a draft',()=>{
  const d=newDraft()
  for(const change of [{snapshot_id:'old'},{purpose:'plan'},{method:'detail'}])
    prefill(context,d,{...analysis,...change})
  for(const change of [{field:'cost'},{unit:'万元'},{value:null},{value:'42'},{value:Infinity},{refs:[]},
    {status:'missing'},{status:'review'},{status:'invalid'}])
    prefill(context,d,{...analysis,suggestions:[{...suggestion,...change}]})
  for(const change of [{field:'cost'},{scenario:'bear'},{status:'invalid'},{value:null}])
    choose(d,'base','revenue','adopt','',{...suggestion,...change})
  assert.deepEqual(d,newDraft())
})

test('locked manual zero and locked blanks survive all actions until explicitly unlocked',()=>{
  const d=newDraft()
  choose(d,'base','revenue','manual',0)
  const row=decision(d,'base','revenue')
  row.locked=true
  decision(d,'base','net_margin').locked=true
  const before=copy(d)
  for(const action of ['clear','reject','manual','edit','adopt'])choose(d,'base','revenue',action,18,suggestion)
  prefill(context,d,{...analysis,suggestions:[suggestion,{...suggestion,field:'net_margin',unit:'%'}]})
  assert.deepEqual(d,before)
  row.locked=false
  decision(d,'base','net_margin').locked=false
  prefill(context,d,{...analysis,suggestions:[suggestion,{...suggestion,field:'net_margin',value:12,unit:'%'}]})
  assert.equal(d.scenarios.base.revenue,0)
  assert.equal(d.scenarios.base.net_margin,12)
  choose(d,'base','revenue','adopt','',suggestion)
  assert.equal(d.scenarios.base.revenue,42)
})

test('adoption retains citations and extra evidence, but moving a shared field to another method requires review',()=>{
  const d=newDraft()
  const row=decision(d,'base','revenue')
  row.evidence_ids=['manual','a']
  choose(d,'base','revenue','adopt','',suggestion)
  assert.deepEqual(row.evidence_ids,['a','b','manual'])
  row.locked=true
  row.reason='原方法依据'
  switchMethod(context,d,'base','detail')
  assert.equal(d.scenarios.base.revenue,42)
  assert.deepEqual(d.review['base.revenue'],{action:'edit',reason:'',locked:true,evidence_ids:['a','b','manual']})
})

test('full-window operating suggestions cannot be added to known monthly sales',()=>{
  for(const key of ['power','inflow','rainfall','base_inflow','storage_start','water_loss','volume']){
    const c={...context,code:key==='volume'?'601600':'600900',modes:[{fields:[{key,unit:'单位'},{key:'tariff',unit:'单位'}]}]}
    const qty={...suggestion,field:key,unit:'单位'}
    const ai={...analysis,method:'industry',industry_mode:0,suggestions:[qty,{...qty,field:'tariff'}]}
    const d=newDraft()
    switchMethod(c,d,'base','industry',0)
    choose(d,'base','known_months','manual',1)
    prefill(c,d,ai)
    const x=d.scenarios.base
    assert.equal(x[key],undefined,key)
    assert.equal(x.tariff,42)
    choose(d,'base',key,'adopt','',qty)
    assert.equal(x[key],undefined)
    choose(d,'base','known_months','manual',0)
    choose(d,'base',key,'adopt','',qty)
    assert.equal(x[key],42)
    assert.equal(operatingConflict(c,d),undefined)
    const row=decision(d,'base',key)
    row.locked=true
    choose(d,'base','known_months','manual',1)
    assert.deepEqual(operatingConflict(c,d),{scenario:'base',field:key})
    assert.equal(x[key],42)
    assert.deepEqual(row.evidence_ids,['a','b'])
    d.scenarios.bear=copy(x)
    d.review['bear.'+key]=copy(row)
    assert.deepEqual(operatingConflict(c,d,['base']),{scenario:'base',field:key})
    row.locked=false
    choose(d,'base',key,'edit',32)
    assert.equal(operatingConflict(c,d,['base']),undefined)
    assert.deepEqual(operatingConflict(c,d),{scenario:'bear',field:key})
  }
})

test('a suggested annual average cannot be used directly as the opening share count',()=>{
  const d=newDraft()
  const shares={...suggestion,field:'shares_yi',unit:'亿股',value:50}
  const run={...analysis,suggestions:[shares]}
  prefill(context,d,run)
  assert.equal(d.review['base.shares_yi'].action,'adopt')
  addShareChange(d,'base')
  assert.deepEqual(d.scenarios.base.share_changes,[{date:'',delta:''}])
  assert.deepEqual(d.review['base.shares_yi'],{action:'edit',reason:'',locked:false,evidence_ids:['a','b']})
  choose(d,'base','shares_yi','edit',45)
  decision(d,'base','shares_yi').reason='填写年初股数，年内增发单列'
  choose(d,'base','shares_yi','adopt','',shares)
  assert.equal(d.scenarios.base.shares_yi,45)
  const fresh=newDraft()
  addShareChange(fresh,'base')
  prefill(context,fresh,run)
  assert.equal(fresh.scenarios.base.shares_yi,undefined)
})

test('editing retains provenance, rejection and clearing remove the value and block later prefill',()=>{
  for(const action of ['reject','clear']){
    const d=newDraft()
    prefill(context,d,analysis)
    choose(d,'base','revenue','edit',0)
    decision(d,'base','revenue').reason='尚未实现收入'
    const reviewed=draftRequest(d)
    assert.equal(reviewed.scenarios.base.revenue,0)
    assert.deepEqual(reviewed.review['base.revenue'],{action:'edit',reason:'尚未实现收入',locked:false,evidence_ids:['a','b']})
    choose(d,'base','revenue',action)
    prefill(context,d,analysis)
    assert.equal('revenue' in d.scenarios.base,false)
    assert.equal(d.review['base.revenue'].action,action)
    assert.deepEqual(d.review['base.revenue'].evidence_ids,[])
    assert.equal(reviewed.scenarios.base.revenue,0)
    assert.equal(suggestion.value,42)
  }
})

test('an EPS override stays in its copy, and resetting to manual starts with no prior choices',()=>{
  const original=newDraft()
  original.scenarios.base.shares_yi=100
  const d=copy(original)
  d.ai_id='run-1'
  decision(d,'base','eps_override').reason='校对股本变动'
  choose(d,'base','eps_override','edit',-0.5)
  assert.equal(d.scenarios.base.eps_reason,'校对股本变动')
  assert.equal(d.scenarios.base.eps_override,-0.5)
  choose(d,'base','eps_override','clear')
  assert.deepEqual(draftRequest(d).scenarios.base,{method:'margin',shares_yi:100})
  assert.deepEqual(original,{scenarios:{base:{method:'margin',shares_yi:100}},review:{},note:''})
  assert.deepEqual(newDraft(),{scenarios:{base:{method:'margin'}},review:{},note:''})
})

test('switching from margins to expenses discards only incompatible inputs and reviews in that scenario',()=>{
  const d=newDraft()
  d.scenarios.bear={method:'margin'}
  choose(d,'base','parent_margin','manual',11)
  choose(d,'base','revenue','manual',80)
  decision(d,'base','revenue').locked=true
  choose(d,'bear','parent_margin','manual',5)
  switchMethod(context,d,'base','detail')
  assert.deepEqual(d.scenarios,{base:{method:'detail',revenue:80},bear:{method:'margin',parent_margin:5}})
  assert.equal(d.review['base.revenue'].locked,true)
  assert.equal(d.review['base.parent_margin'],undefined)
  assert.equal(d.review['bear.parent_margin'].action,'manual')
  choose(d,'base','minority','manual',-3)
  switchMethod(context,d,'base','margin')
  assert.deepEqual(d.scenarios.base,{method:'margin',revenue:80})
  assert.equal(d.review['base.minority'],undefined)
})

test('aluminum pricing routes are mutually exclusive and cumulative figures never become forecast inputs',()=>{
  const keys=['price','shfe_price','lme_price']
  const modes=keys.map(key=>({fields:[{key,unit:key==='lme_price'?'美元/吨':'元/吨'},
    ...['volume','shares_yi','preference','payout_pct','ytd_profit'].map(key=>({key}))]}))
  const c={...context,code:'601600',modes},d=newDraft()
  for(const [mode,key] of keys.entries()){
    switchMethod(c,d,'base','industry',mode)
    const x=d.scenarios.base,form=fields(c,x).map(f=>f.key)
    assert.equal(new Set(form).size,form.length)
    assert.deepEqual(form.filter(k=>keys.includes(k)),[key])
    assert.ok(form.includes('known_volume')&&!form.includes('known_power'))
    assert.ok(!form.includes('ytd_profit')&&!form.includes('payout_pct'))
    for(const k of keys){
      assert.equal(x[k],undefined)
      assert.equal(d.review['base.'+k],undefined)
    }
    if(mode===0)choose(d,'base','volume','manual',100)
    assert.equal(x.volume,100)
    const run={...analysis,method:'industry',suggestions:[{...suggestion,field:key,unit:modes[mode].fields[0].unit}]}
    prefill(c,d,{...run,industry_mode:(mode+1)%3})
    assert.equal(x[key],undefined)
    prefill(c,d,{...run,industry_mode:mode})
    assert.equal(x[key],42)
  }
})

test('submission omits blank dividend inputs while retaining zero, explicit entitlement and share changes',()=>{
  const d=newDraft(),cash={id:'a',year:2025,status:'forecast',share_class:'A',entitled:false}
  const changes=[{date:'2025-11-02',delta:-2}]
  Object.assign(d.scenarios.base,{dividend_total:0,all_classes:false,eps_reason:'',share_changes:changes,
    dividends:[{...cash,amount:0,shares_yi:'',ex_date:'',pay_date:''}]})
  d.scenarios.bear={method:'margin',dividends:[],share_changes:[]}
  const before=copy(d)
  switchMethod(context,d,'base','detail')
  const request=draftRequest(d)
  assert.deepEqual(request.scenarios,{base:{method:'detail',dividend_total:0,all_classes:false,
    dividends:[{...cash,amount:0}],share_changes:changes},bear:{method:'margin'}})
  assert.deepEqual(d.scenarios.base.dividends,before.scenarios.base.dividends)
  assert.deepEqual(d.scenarios.bear,before.scenarios.bear)
})

test('snapshot binds revision and selected evidence without sharing mutable state or sending the library',()=>{
  const materials=[{id:'doc',indices:[1],period,pub:'2025-10-30'}],manual=[{field:'profit',value:0,unit:'亿元'}]
  const c={...context,materials,manual,project_ids:['p1'],documents:[{id:'unselected'}],cards:[{body:'private'}]}
  assert.deepEqual(identity(c),{code,date,release_id,period})
  assert.deepEqual(sources({}),{materials:[],manual:[],project_ids:[]})
  const body=snapshot(c)
  assert.deepEqual(body,{code,date,release_id,period,snapshot_id,revision:2,materials,manual,project_ids:['p1']})
  body.materials[0].indices.push(2)
  body.manual[0].value=8
  body.project_ids.pop()
  assert.deepEqual(c.materials[0].indices,[1])
  assert.equal(c.manual[0].value,0)
  assert.deepEqual(c.project_ids,['p1'])
})

test('replay checks the chosen forecast ID, company, date, release and consistency with its own snapshot',()=>{
  assert.equal(matches(context,{code,date,release_id,period:''}),true)
  assert.equal(linked(version,link),true)
  for(const change of [{id:'other'},{code:'601600'},{date:'2025-10-30'},{release_id:'other'}])
    assert.equal(linked(version,{...link,...change}),false)
  for(const change of [{period:'2024-12-31'},{snapshot_id:'other'},{listed:'2007-04-30'},{code:'601600'},
    {date:'2025-10-30'},{release_id:'other'}]){
    assert.equal(matches(context,change),false)
    assert.equal(linked({...version,...change},link),false)
  }
  assert.equal(linked({...version,target_year:2026},link),false)
})

test('a save response must match the submitted request, review, snapshot, class and next revision',()=>{
  const saved=v=>savedForecast(v,context,review_hash,request_id)
  assert.equal(saved(version),true)
  for(const change of [{request_id:'old'},{review_hash:'old'},{revision:2},{revision:4},{id:''},
    {context:{...context,share_class:'H'}},{snapshot_id:'old',context:{...context,snapshot_id:'old'}}])
    assert.equal(saved({...version,...change}),false)
})

test('export and replay include only matching valuations and the selected forecast review',()=>{
  const quote={code,date,period,release_id,snapshot_id,listed,share_class,review_id,review_hash,
    id:'price-1',forecast_id:version.id,target_year:2025,prices}
  const second={...quote,id:'price-2'}
  const wrong=[{forecast_id:'old'},{review_id:'other'},{review_hash:'other'},{snapshot_id:'other'},{code:'601600'},
    {target_year:2026},{date:'2025-10-30'},{release_id:'old'},{period:'2024-12-31'},{listed:'2001-02-20'},{share_class:'H'}]
  const unrelated=wrong.map(change=>({...quote,...change}))
  for(const row of unrelated)assert.equal(quoteMatches(version,row),false)
  const review={id:version.id,notes:[{cause:'复核当前版本'}]}
  const archive={as_of:date,release_id,valuations:[quote,...unrelated,second],reviews:[{id:'other'},review]}
  assert.deepEqual(reviewRecord(version,archive),{forecast:version,valuations:[second,quote],review,as_of:date,release_id})
  assert.equal(archive.valuations[0],quote)
  assert.equal(reviewRecord(version,{...archive,reviews:[]}).review,undefined)
})

test('PE suggestions only fill blank cells of matching active scenarios and leave personal rates intact',()=>{
  const d=newDraft(),p={...prices,pe:{base:0,bear:'',bull:''}}
  d.ai_id='run-1'
  d.scenarios.bear={method:'margin'}
  d.scenarios.bull={method:'detail'}
  const ai={...analysis,id:d.ai_id,pe:{status:'valid',low:8,base:11,high:14}}
  assert.deepEqual(suggestedPrices(context,d,ai,p),{bear:8})
  assert.equal(p.return_pct,10)
  assert.equal(p.pe.base,0)
  for(const change of [{id:'run-2'},{purpose:'plan'},{snapshot_id:'old'},{pe:{...ai.pe,status:'review'}}])
    assert.deepEqual(suggestedPrices(context,d,{...ai,...change},p),{})
  delete d.scenarios.bear
  assert.deepEqual(suggestedPrices(context,d,ai,p),{})
})

test('a trial can omit the date, but confirmation needs a future target, ex-dividend basis and ordered rates',()=>{
  assert.deepEqual(cleanPrices({...prices,target_date:''}),{pe:{base:10,bear:9},pe_reason:prices.pe_reason})
  assert.equal(priceIssue(context,prices),'')
  assert.equal(priceIssue(context,{...prices,return_pct:0,reduce_pct:0,exit_pct:0,safety_pct:0}),'')
  for(const change of [{target_date:''},{target_date:date},{target_date:'2025-10-30'},{ex_dividend:false},
    {pe:{bear:9}},{pe:{base:0}},{pe:{base:-2}},{pe_reason:'  '},{return_pct:''},{reduce_pct:''},
    {safety_pct:''},{exit_pct:''},{exit_pct:-1},{exit_pct:7},{reduce_pct:11},{safety_pct:-1},{safety_pct:100},
    {return_pct:101},{reduce_pct:NaN},{pe:{base:10,bear:0}},{pe:{base:1000001}}])
    assert.ok(priceIssue(context,{...prices,...change}),JSON.stringify(change))
})

test('PE confirmation sends only the bound version, request key and price inputs, retaining zero thresholds',()=>{
  const v={...version,draft:newDraft(),ai:analysis,result:{scenarios:{base:{eps:1.02}}}}
  const request=priceRequest(v,prices,'save-price')
  assert.deepEqual(request,{...link,target_year:2025,review_hash,review_id,snapshot_id,period,listed,share_class,
    request_id:'save-price',confirmed:true,prices:{...prices,pe:{base:10}}})
  assert.deepEqual(priceRequest(v,prices,'save-price'),request)
  v.draft.scenarios.bear={method:'margin'}
  assert.deepEqual(priceRequest(v,prices,'save-with-bear').prices.pe,{base:10,bear:9})
  request.prices.pe.base=99
  assert.equal(prices.pe.base,10)
  assert.deepEqual(newPrices().pe,{})
  assert.equal(newPrices().ex_dividend,false)
})
