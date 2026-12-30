import type {Field,Entry} from './industry'
import type {TrackingSource} from './tracking'

export const labels={bear:'悲观',base:'基准',bull:'乐观'}
export type Case=keyof typeof labels
export const cases=Object.keys(labels) as Case[]
export type Method='margin'|'detail'|'industry'
export const metrics={revenue:'营业收入',net_profit:'合并净利润',profit:'归母净利润',net_margin:'合并净利率',parent_margin:'归母净利率',eps:'基本 EPS',dps:'每股股息',cash:'分红总额'}
export const units=(key:string)=>['dps','eps'].includes(key)?'元/股':key.endsWith('_margin')?'%':'亿元'
export const actions={manual:'手填',adopt:'采纳',edit:'改写',reject:'拒绝',clear:'清空'}
export const stages={Q1:'一季报',H1:'半年报',Q3:'三季报',FY:'年报'}
const windows:Record<string,{stage:keyof typeof stages;label:string;months:string}>={
  '03-31':{stage:'Q1',label:'第二至第四季度',months:'4–12 月'},
  '06-30':{stage:'H1',label:'下半年',months:'7–12 月'},
  '09-30':{stage:'Q3',label:'第四季度',months:'10–12 月'},
  '12-31':{stage:'FY',label:'次年全年',months:'1–12 月'}
}
export function windowName(period:string){
  return windows[period.slice(-5)]?.label
}
export function fiscalPeriod(period:string){
  const {stage,label,months}=windows[period.slice(-5)]
  const year=Number(period.slice(0,4))
  return {period,year:stage==='FY'?year+1:year,report:year+' '+stages[stage],
    forecast:stage==='FY'?'全年':label,months}
}
export function fiscalYears(periods:readonly string[]){
  const years=new Map<number,ReturnType<typeof fiscalPeriod>[]>()
  for(const period of [...new Set(periods)].sort().reverse()){
    const option=fiscalPeriod(period)
    if(!years.has(option.year))years.set(option.year,[])
    years.get(option.year)!.push(option)
  }
  return years
}
type Numbers=Partial<Record<keyof typeof metrics,number|null>>
export interface FiscalLink{code:string;date:string;release_id:string;id:string}
export interface Material{id:string;indices:number[];pub:string;period:string}
export interface Manual{field:string;value:Entry;period:string;pub:string;source:string;locator:string;reason:string;unit:string}
export interface Sources{materials:Material[];manual:Manual[];project_ids:string[]}
interface Distribution{id:string;year:number;share_class?:string;paid?:string;ex?:string;cash_a?:number;base_a?:number;dps_a?:number;per_ten?:number}
export interface Card{id:string;title:string;body:string;source:string;pub:string;period:string;status:string;group:string;locator?:string;reason?:string;raw_sha256?:string;sha256?:string;captured_at?:string;event?:Distribution}
export interface Context extends Sources {
  code:string;name:string;listed:string;date:string;dates:string[];period:string;periods:string[];reported_periods?:string[]
  release_id:string;snapshot_id:string;target_year:number;revision:number;share_class?:string
  actual:Numbers;baseline:Numbers;close:number|null;cards:Card[];gaps:string[]
  documents?:{id:string;filename:string}[];projects?:{id:string;title:string}[]
  modes:{fields:Field[]}[];pe_history?:{median?:number;q25?:number;q75?:number;count:number};whole?:{pe?:number;pb?:number;reason:string}
}
export interface Decision{action:keyof typeof actions;reason:string;locked:boolean;evidence_ids:string[]}
interface Cash{id:string;share_class:string;year:number;status:string;amount:Entry;shares_yi:Entry;ex_date:string;pay_date:string;entitled?:boolean;dps?:number}
interface ShareChange{date:string;delta:Entry}
export interface Inputs{
  method:Method;mode?:number;dividends?:Cash[];share_changes?:ShareChange[]
  all_classes?:boolean;eps_reason?:string
  [key:string]:string|number|boolean|Cash[]|ShareChange[]|undefined
}
export interface Draft{scenarios:{base:Inputs;bear?:Inputs;bull?:Inputs};review:Record<string,Decision>;note:string;ai_id?:string}
export interface Prices{
  pe:Partial<Record<Case,Entry>>;pe_reason:string;target_date:string;return_pct:Entry
  reduce_pct:Entry;exit_pct:Entry;safety_pct:Entry;ex_dividend:boolean
}
export interface Checklist{field:string;source:string;period:string;known:string[];status:string;reason?:string}
export interface Suggestion{
  scenario:Case;field:string;value:number|null;unit:string;period:string;reason:string;counter:string;invalid_if:string
  refs:{id:string;quote:string}[];status:string;errors:string[]
}
export interface Analysis{
  id:string;mode:string;purpose:string;model:string;skill_version:string;snapshot_id:string;saved_at:string;analysis:string
  suggestions:Suggestion[];items:Checklist[];valid:boolean;errors:string[];charged:number;method:Method;industry_mode:number
  pe?:{low:number;base:number;high:number;history:string;peers:string;quality:string;cycle:string;deviation:string;differences:string;reason:string;status:string;errors:string[];refs:Suggestion['refs']}
}
export interface Projection extends Numbers{
  weighted_shares?:number;eps_formula?:number;eps_delta?:number;company_cash?:number;warnings:string[]
  cash_review?:{available:number;surplus:number;payout_pct:number;payout_delta:number}
  share_changes?:{date:string;days:number;weighted_delta:number}[]
  remaining?:Numbers&{cost?:number;gross?:number;tax?:number;pretax?:number}
  operations?:{lines?:{label:string;unit:string;value:number}[]};bridge?:Record<string,number>;dividends?:Cash[]
}
export interface Results{scenarios:Partial<Record<Case,Projection>>;formula?:string}
export interface Valuation{
  close?:number;discount_pct?:number;irr_pct?:number
  target_price?:number;base_price?:number;bear_price?:number;buy_limit?:number;reduce_price?:number;exit_price?:number
  scenarios:Partial<Record<Case,{target_price?:number;pv?:number;terminal_pv?:number;dividend_pv?:number;sensitivity?:{eps_cent:number;pe_turn:number;dividend_pct:number|null};flows?:(Cash&{pv?:number;receivable:boolean;included:boolean;reason:string})[]}>>
  warnings:string[];days:number;formula?:string
}
export interface Evaluation{result:Results;valuation?:Valuation;review_hash:string}
export interface Forecast extends FiscalLink{
  tracking?:TrackingSource
  period:string;target_year:number;draft:Draft;context:Context;result:Results;review_hash:string
  listed:string;snapshot_id:string;request_id:string;revision:number;saved_at:string;ai?:Analysis;review_id:string;evidence_warning?:string
}
export interface Quote extends FiscalLink{
  forecast_id:string;review_id:string;target_year:number;snapshot_id:string;request_id:string;share_class:string
  listed:string;period:string;review_hash:string
  prices:Prices;valuation:Valuation;saved_at:string
}
export const methods={baseline:'简单基线',ai:'首份 AI 原稿',manual:'人工确认稿'}
interface Driver{key:string;label:string;unit:string;forecast:number;observed?:number;difference?:number;revenue_effect?:number}
export interface ReviewInput{cause:string;lesson:string;source:string;observed:Record<string,Entry>}
export const newReview=():ReviewInput=>({cause:'',lesson:'',source:'',observed:{}})
export function reviewInput(note:ReviewInput){
  return {...note,observed:Object.fromEntries(Object.entries(note.observed).filter(([,v])=>typeof v==='number'))}
}
export interface Review{
  score_date?:string;score_release_id?:string
  id:string;stage:keyof typeof stages;status:string;first_pub:string;actual?:Numbers;revisions:(Numbers&{pub:string;cancelled:boolean;sources:string[]})[]
  errors:Record<keyof typeof methods,Numbers>;drivers?:Driver[]
  notes:{cause:string;lesson:string;saved_at:string;source?:string;drivers?:Driver[]}[]
  dividend_status:string;paired:Partial<Record<keyof typeof metrics,{ai_minus_baseline:number;manual_minus_ai:number}>>
}
export interface Archive{
  as_of:string;release_id:string
  quality?:unknown
  versions:Forecast[];valuations:Quote[];reviews:Review[]
  stats:{industry:string;stage:keyof typeof stages;method:keyof typeof methods;field:string;label:string;count:number;total:number;mae:number;bias:number;coverage:number|null;width:number;range_count:number;higher:number;lower:number}[]
}
export const newDraft=():Draft=>({scenarios:{base:{method:'margin'}},review:{},note:''})
export function unlistedPayments(c:Context,x:Inputs):Cash[]{
  const available:Cash[]=[]
  for(const card of c.cards){
    const e=card.event
    if(card.status!=='verified'||!e||e.year!==c.target_year||(e.share_class??'A')!=='A'||
      x.dividends?.some(d=>d.share_class==='A'&&d.id===e.id))continue
    const per=e.dps_a??(e.per_ten==null?null:e.per_ten/10)
    const total=e.cash_a??(per!=null&&e.base_a!=null?Math.round(per*e.base_a*100)/100:null)
    available.push({id:e.id,year:e.year,share_class:'A',status:e.paid&&e.paid<=c.date?'paid':'announced',
      amount:total==null?'':total/1e8,shares_yi:e.base_a==null?'':e.base_a/1e8,ex_date:e.ex??'',pay_date:e.paid??''})
  }
  return available
}
export const newPrices=():Prices=>({pe:{},pe_reason:'',target_date:'',return_pct:'',reduce_pct:'',exit_pct:'',safety_pct:'',ex_dividend:false})
export const copy=<T,>(value:T):T=>JSON.parse(JSON.stringify(value))
export const requestId=()=>Array.from(crypto.getRandomValues(new Uint32Array(4)),n=>n.toString(16).padStart(8,'0')).join('')
export function sources(c:Partial<Sources>):Sources{
  return copy({materials:c.materials||[],manual:c.manual||[],project_ids:c.project_ids||[]})
}
export function identity(c:Context){
  return {code:c.code,date:c.date,release_id:c.release_id,period:c.period}
}
export function snapshot(c:Context){
  return {...identity(c),...sources(c),snapshot_id:c.snapshot_id,revision:c.revision}
}
export function matches(c:Context,q:Partial<Context>){
  return (['code','date','release_id','period','listed','snapshot_id','target_year','share_class'] as const).every(k=>!q[k]||c[k]===q[k])
}
export function linked(v:Forecast,q:FiscalLink){
  return !!v.id&&q.id===v.id&&q.code===v.code&&q.date===v.date&&q.release_id===v.release_id&&
    !!v.snapshot_id&&!!v.listed&&!!v.period&&!!v.target_year&&matches(v.context,v)
}
export function savedForecast(v:Forecast,c:Context,review_hash:string,request_id:string){
  return linked(v,{...identity(c),id:v.id})&&matches(v.context,c)&&v.revision===c.revision+1&&
    v.review_hash===review_hash&&v.request_id===request_id
}
export function quoteMatches(v:Forecast,q:Quote){
  return q.forecast_id===v.id&&q.review_id===v.review_id&&q.snapshot_id===v.context.snapshot_id&&
    q.code===v.code&&q.date===v.date&&q.release_id===v.release_id&&q.target_year===v.target_year&&
    q.share_class===v.context.share_class&&q.period===v.period&&q.listed===v.listed&&q.review_hash===v.review_hash
}
export function reviewRecord(v:Forecast,archive:Archive){
  return {forecast:v,valuations:archive.valuations.filter(q=>quoteMatches(v,q)).reverse(),
    review:archive.reviews.find(r=>r.id===v.id),as_of:archive.as_of,release_id:archive.release_id}
}
export function cleanPrices(p:Prices,d?:Draft){
  const pe=Object.fromEntries(cases.filter(s=>(!d||d.scenarios[s])&&typeof p.pe[s]==='number').map(s=>[s,p.pe[s]]))
  return p.target_date?{...Object.fromEntries(Object.entries(p).filter(([,v])=>v!=='')),pe}:{pe,pe_reason:p.pe_reason}
}
export function suggestedPrices(c:Context,d:Draft,ai:Analysis,p:Prices){
  const pe=ai.pe
  if(!pe||pe.status!=='valid'||ai.purpose!=='analysis'||ai.snapshot_id!==c.snapshot_id||ai.id!==d.ai_id)return {}
  const values={bear:pe.low,base:pe.base,bull:pe.high}
  const result:Prices['pe']={}
  for(const s of cases){
    const x=d.scenarios[s]
    if(x&&compatible(x,ai)&&(p.pe[s]==null||p.pe[s]==='')&&values[s]>0)result[s]=values[s]
  }
  return result
}
export function priceRequest(v:Forecast,p:Prices,request_id:string){
  const {id,review_id,review_hash}=v
  const {snapshot_id,period,listed,share_class,code,release_id,date,target_year}=v.context
  return {id,code,release_id,date,target_year,review_id,snapshot_id,period,listed,share_class,
    prices:cleanPrices(p,v.draft),review_hash,request_id,confirmed:true}
}
export function priceIssue(c:Context,p:Prices){
  if(!p.target_date||p.target_date<=c.date)return '目标日须晚于估值日。'
  if(!p.ex_dividend)return '请确认目标价采用除息口径。'
  if(!p.pe.base)return '请填写基准情景的正 PE。'
  if(Object.values(p.pe).some(v=>v!==''&&(!Number.isFinite(v)||v<1e-10||v>1e6)))return '各情景 PE 须为正数，范围为 0.0000000001 至 100 万倍。'
  if(!p.pe_reason.trim())return '请填写本人采用该 PE 的理由。'
  const {return_pct:r,safety_pct:s,reduce_pct:m,exit_pct:x}=p
  if(r===''||s===''||m===''||x==='')return '请填写回报门槛和安全边际。'
  if(![r,s,m,x].every(Number.isFinite)||x<0||x>m||m>r||r>100||s<0||s>=100)return '需满足 0% ≤ 退出 ≤ 减仓 ≤ 目标年化 ≤ 100%，安全边际在 0% 至 100% 之间且不含 100%。'
  return ''
}

interface InputField{key:string;label:string;unit:string;group:string;help?:string;min?:number;max?:number}
const field=(group:string,key:string,label:string,unit='亿元',help=''):InputField=>({group,key,label,unit,help})
const profit='收入与利润',capital='全年每股口径',distribution='全年分红与资金',last='上年基数与调整'
const common=[
  field(capital,'shares_yi','加权平均普通股数','亿股','有年内股本变动时填写年初数，另列每次增减。'),
  field(capital,'preference','其他权益工具分配','亿元','优先股等分配额，无分配填 0。'),
  field(capital,'eps_override','改写 EPS','元/股','仅在需要调整公式结果时填写，须说明理由。'),
  field(distribution,'dividend_total','本股类全年现金分红','亿元','包括已计金额。明确全年不分配填 0，未知留空。'),
  field(distribution,'operating_cash','经营现金流净额'),field(distribution,'capex','资本开支'),
  field(distribution,'debt_due','到期偿债需求'),field(distribution,'historical_payout','历史分红率','%')
]
export function fields(c:Context,x:Inputs):InputField[]{
  const list:InputField[]=[]
  const hydro=c.code==='600900'
  if(x.method==='industry'){
    list.push(field('待估期内已知经营量','known_months','已知月份数','个月','以下主路径只估其余月份，已知量与预测量采用相同价格口径。'),
      hydro?field('待估期内已知经营量','known_power','已知售电量','亿千瓦时'):field('待估期内已知经营量','known_volume','已知外销量','万吨'))
    for(const f of c.modes?.[x.mode??0]?.fields||[]){
      if(!f.key.startsWith('ytd_')&&!['shares_yi','preference','payout_pct'].includes(f.key))list.push(f)
    }
  }else{
    list.push(field(profit,'revenue','营业收入'))
    if(x.method==='margin')list.push(field(profit,'parent_margin','归母净利率','%'),field(profit,'net_margin','合并净利率','%'))
    else list.push(field(profit,'cost','营业成本'),field(profit,'expenses','税金及其他期间费用'),
      field(profit,'finance','财务费用'),field(profit,'other','其他净收益'),field(profit,'tax_pct','实际所得税率','%'),
      field(profit,'tax_adjustment','所得税调整额'),field(profit,'minority','少数股东损益','亿元','亏损保留负号。'))
  }
  list.push(...common)
  if(c.period.endsWith('12-31')){
    if(x.method==='industry')list.push(field(last,'prior_volume','上年外销量',hydro?'亿千瓦时':'万吨'),
      field(last,'prior_price','上年单价',hydro?'元/千瓦时':'元/吨'))
    list.push(field(last,'prior_cost','上年营业成本'),field(last,'prior_one_off','上年归母一次性损益'),
      field(last,'one_off','目标年归母一次性损益','亿元','以上损益均为已计金额，只用于解释差异。'))
  }
  return list
}
export function decision(d:Draft,s:Case,k:string){
  return d.review[s+'.'+k]??={action:'manual',locked:false,evidence_ids:[],reason:''}
}
export function compatible(x:Inputs,ai:Analysis){
  return ai.method===x.method&&(x.method!=='industry'||ai.industry_mode===x.mode)
}
function requireEdit(d:Draft,s:Case,k:string){
  const row=d.review[s+'.'+k]
  if(row?.action==='adopt'){
    row.action='edit'
    row.reason=''
  }
}
export function addShareChange(d:Draft,s:Case){
  const x=d.scenarios[s]!
  // The suggested quantity is an annual average. With dated changes the same input is the opening balance.
  requireEdit(d,s,'shares_yi')
  const changes=x.share_changes??=[]
  changes.push({date:'',delta:''})
}
const fullWindowInputs=['power','volume','inflow','rainfall','base_inflow','storage_start','water_loss']
export function needsRemainingMonths(x:Inputs,key:string){
  return x.method==='industry'&&Number(x.known_months)>0&&fullWindowInputs.includes(key)
}
// Keep a locked value and its citations intact, but never calculate a total
// using that full-window estimate alongside the months already observed.
export function operatingConflict(c:Context,d:Draft,scenarios:Case[]=cases){
  for(const s of scenarios){
    const x=d.scenarios[s]
    if(!x)continue
    const key=fullWindowInputs.find(k=>needsRemainingMonths(x,k)&&d.review[s+'.'+k]?.action==='adopt')
    if(key)return {scenario:s,field:fields(c,x).find(f=>f.key===key)?.label||key}
  }
}
export function canAdopt(x:Inputs,item:Suggestion){
  return item.status==='valid'&&Number.isFinite(item.value)&&item.refs.length>0&&
    !(item.field==='shares_yi'&&x.share_changes?.length)&&!needsRemainingMonths(x,item.field)
}
export function choose(d:Draft,s:Case,key:string,action:Decision['action'],value:Entry='',proposal?:Suggestion){
  const x=d.scenarios[s],prior=d.review[s+'.'+key]
  if(!x||prior?.locked)return
  if(action==='adopt'){
    if(!proposal||proposal.field!==key||proposal.scenario!==s||typeof proposal.value!=='number'||!canAdopt(x,proposal))return
    value=proposal.value
  }
  const row=decision(d,s,key)
  row.action=action
  if(action==='adopt')row.evidence_ids=[...new Set([...proposal!.refs.map(r=>r.id),...row.evidence_ids])]
  if(action==='reject'||action==='clear'||value===''){
    delete x[key]
    row.evidence_ids=[]
  }else x[key]=value
  if(key==='eps_override')x.eps_reason=x[key]!=null?row.reason:''
}
export function prefill(c:Context,d:Draft,ai:Analysis){
  if(ai.snapshot_id!==c.snapshot_id||ai.purpose!=='analysis')return
  for(const item of ai.suggestions){
    const s=item.scenario,x=d.scenarios[s]
    if(!x||!compatible(x,ai)||x[item.field]!=null)continue
    const row=d.review[s+'.'+item.field]
    if(row&&(row.locked||row.action!=='manual'||row.reason||row.evidence_ids.length))continue
    if(fields(c,x).some(f=>f.key===item.field&&f.unit===item.unit))choose(d,s,item.field,'adopt','',item)
  }
}
export function switchMethod(c:Context,d:Draft,s:Case,method:Method,mode=0){
  const old=d.scenarios[s]!
  const next:Inputs={method,...(method==='industry'?{mode}:{})}
  const keep=new Set(fields(c,next).map(f=>f.key))
  for(const [k,v] of Object.entries(old)){
    if(keep.has(k)||['share_changes','dividends','all_classes','eps_reason'].includes(k))next[k]=v
  }
  for(const key of Object.keys(d.review)){
    if(!key.startsWith(s+'.'))continue
    const field=key.slice(s.length+1)
    if(!keep.has(field))delete d.review[key]
    else if(old.method!==next.method||old.mode!==next.mode)requireEdit(d,s,field)
  }
  d.scenarios[s]=next
}
export function draftRequest(d:Draft){
  const result=copy(d)
  for(const x of Object.values(result.scenarios)){
    for(const k of Object.keys(x))if(x[k]==='')delete x[k]
    for(const row of x.dividends||[])for(const key of ['amount','shares_yi','ex_date','pay_date'] as const){
      if(row[key]==='')delete row[key]
    }
    if(!x.dividends?.length)delete x.dividends
    if(!x.share_changes?.length)delete x.share_changes
  }
  return result
}
