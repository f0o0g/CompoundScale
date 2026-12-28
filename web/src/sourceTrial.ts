export const groups={roster:'证券名录',quotes:'行情与汇率',filings:'财报',shares:'股本',dividends:'派息',operations:'行业经营'}
export const states={conflict:'冲突',added:'候选新增',gap:'双方缺失',missing:'候选缺失',same:'一致'}
export const rights={personal:'个人使用',cloud:'云端运行',retention:'留存',export:'导出',multi_user:'多用户'}
export type Group=keyof typeof groups
type Value=string|number|boolean|null
type Terms=Record<keyof typeof rights,boolean|null>&{
  annual_cny:number|null;delay_minutes:number|null;requests_per_minute:number|null;saved_minutes:number|null;reference:string
}
export interface Candidate {
  schema:1;provider:string;captured_at:string;terms:Terms;securities:unknown[];units:object;originals:Record<string,string>
}
export interface Observation {
  scope:string;observed_from:string;days:number;on_time:number;late:number;recovered:number;unknown:number
  complete:boolean;review:boolean
  rows:{date:string;status:'on_time'|'recovered'|'missing'|'unknown';arrived_at:string;delay_seconds:number|null;reason:string}[]
}
export interface Row {
  code:string;name:string;group:Group;field:string;label:string;key:string;unit:string;status:keyof typeof states;reason:string
  base:Value;candidate:Value;base_source:string;candidate_source:string;base_pub:string;candidate_pub:string
  raw_path?:string;free_unit?:string;candidate_unit?:string
}
interface Counts {label:string;base:number;candidate:number;added:number;total:number}
interface Metric extends Counts {missing:number;na:number;lost:number}
interface Coverage {roster_days:number;member_sessions:number;priced:number;suspended:number;untraded:number;missing:number}
export interface Trial {
  release_id:string;date:string;period:string;sample:string;provider:string;count:number;active:number;terms:Terms
  cutoff_at:string;captured_at?:string;candidate_sha256?:string
  history:{sessions:number;base:Coverage;candidate:Coverage}
  summary:(Counts&{group:Group;field:string;conflicts:number})[];metrics:Metric[];rows:Row[];decision:string;warnings:string[]
  drill?:{group:Group;switched:number;restored:boolean;before:{release_id:string;digest:string};activated_digest:string;metrics:Metric[]
    failures:{reason:string;restored:boolean;missing:number;digest:string}[]}
}

// Only the normalized output of collector.source_trial belongs in an upload.
// In particular, never forward arbitrary provider responses or nested metadata.
const units={price:'CNY/share',amount:'CNY',shares:'shares',h_price:'HKD/share',fx:'CNY/HKD'}
const costs=['annual_cny','delay_minutes','requests_per_minute','saved_minutes']
const termKeys=[...Object.keys(rights),...costs,'reference']
const columns={
  quotes:'date close status h_price h_time fx fx_time h_session_closed',
  roster:'date member',filings:'period profit equity',shares:'date total a h other',
  dividends:'id year ex paid record record_a buyback_a base_a per_ten dps_a cash_a cash_h_cny',
  dividend_reviews:'since until ids zero',operations:'period field value unit scope'
}
const rowKeys=Object.entries(columns).map(([key,fields])=>
  [key,(fields+' source locator raw_path raw_sha256 pub verified cancelled').split(' ')] as const)
function onlyKeys(value:unknown,keys:string[]):value is Record<string,unknown>{
  return !!value&&typeof value==='object'&&!Array.isArray(value)&&Object.keys(value).every(k=>keys.includes(k))
}
function scalar(value:unknown){
  return value===null||typeof value==='boolean'||Number.isFinite(value)||
    (typeof value==='string'&&value.length<=512&&!/[\x00-\x1f]|(?:api[_-]?key|token|password|secret|authorization)\s*[:=]|bearer\s+\S+/i.test(value))
}
function normalized(stock:unknown,originals:Candidate['originals']){
  if(!onlyKeys(stock,['code','listed','delisted',...Object.keys(columns)])||
    typeof stock.code!=='string'||!/^6\d{5}$/.test(stock.code)||typeof stock.listed!=='string'||!scalar(stock.listed)||
    (stock.delisted!==undefined&&(typeof stock.delisted!=='string'||!scalar(stock.delisted))))return false
  return rowKeys.every(([key,keys])=>{
    const table=stock[key]
    return table===undefined||(Array.isArray(table)&&table.every(r=>
      onlyKeys(r,keys)&&typeof r.raw_path==='string'&&Object.hasOwn(originals,r.raw_path)&&
      (r.raw_sha256===undefined&&!r.verified&&key!=='dividend_reviews'||r.raw_sha256===originals[r.raw_path])&&
      Object.entries(r).every(([k,v])=>k==='ids'?Array.isArray(v)&&v.every(id=>typeof id==='string'&&scalar(id)):scalar(v))))
  })
}
export async function readCandidate(file:File,cloud:boolean):Promise<Candidate>{
  if(file.size>10*1024*1024)throw new Error('候选文件超过 10 MiB，请按样本和日期缩小范围。')
  const text=await file.text()
  let data:Candidate
  try{data=JSON.parse(text)}
  catch{throw new Error('无法解析候选文件，请选择 UTF-8 编码的 JSON。')}
  const keys=['schema','provider','captured_at','units','terms','originals','securities']
  if(data?.schema!==1||typeof data.provider!=='string'||!data.provider.trim()||!scalar(data.provider)
     ||typeof data.captured_at!=='string'||!/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d$/.test(data.captured_at)
     ||!onlyKeys(data,keys)||!onlyKeys(data.terms,termKeys)||!Object.values(data.terms).every(scalar)
     ||typeof data.terms.reference!=='string'||!data.terms.reference.trim()
     ||!onlyKeys(data.units,Object.keys(units))||Object.entries(units).some(([k,v])=>Reflect.get(data.units,k)!==v)
     ||!data.originals||typeof data.originals!=='object'||Array.isArray(data.originals)||!Object.keys(data.originals).length
     ||Object.entries(data.originals).some(([path,hash])=>!path||!scalar(path)||/^\/|\.\.|[:\\]/.test(path)||
        typeof hash!=='string'||!/^[0-9a-f]{64}$/.test(hash))
     ||!Array.isArray(data.securities)||!data.securities.length||!data.securities.every(s=>normalized(s,data.originals)))
    throw new Error('请选择 collector.source_trial 生成的候选 JSON。请勿上传原始接口响应或密钥。')
  if(data.terms?.personal!==true||data.terms.retention!==true||(cloud&&data.terms.cloud!==true))
    throw new Error('授权不足，文件未上传。请核实个人使用、留存'+(cloud?'和云端运行':'')+'授权。')
  if(Object.entries(data.terms).some(([key,v])=>v!=null&&(Object.hasOwn(rights,key)?typeof v!=='boolean':
      costs.includes(key)&&(typeof v!=='number'||v<0))))throw new Error('候选授权、费用或时效格式有误，文件未上传。')
  return data
}

type Request={release_id:string;date:string;period:string;sample:string;candidate?:Candidate;drill?:Group}
export function matchesRequest(report:Trial,input:Request){
  const c=input.candidate
  return report.release_id===input.release_id&&report.date===input.date&&report.sample===input.sample&&
    report.cutoff_at===input.date+' 15:00:00'&&report.period===input.period&&report.drill?.group===input.drill&&
    report.provider===(c?.provider||'')&&report.captured_at===c?.captured_at&&
    (!c||termKeys.every(k=>Reflect.get(report.terms,k)===(Reflect.get(c.terms,k)??null)))
}
export function drillRestored(report:Trial){
  const d=report.drill
  return !!d?.restored&&d.before?.release_id===report.release_id&&!!d.before.digest&&!!d.activated_digest&&
    d.activated_digest!==d.before.digest&&d.failures.length===3&&
    new Set(d.failures.map(f=>f.reason)).size===3&&d.failures.every(f=>f.restored&&f.digest===d.before.digest)
}
export function canExport(report:Trial,candidate?:Candidate){
  if(!candidate)return report.provider===''
  return report.provider===candidate.provider&&report.captured_at===candidate.captured_at&&
    candidate.terms.export===true&&report.terms?.export===true
}
// Never serialize the server object verbatim. File paths, manifests and any
// future payload fields must stay out of downloads, including drill snapshots.
export function reportFile(report:Trial,candidate?:Candidate,filtered?:Row[]){
  if(!canExport(report,candidate))throw new Error('未确认导出授权。')
  const {release_id,date,cutoff_at,period,sample,provider,terms,captured_at,candidate_sha256}=report
  return JSON.stringify({release_id,date,cutoff_at,period,sample,provider,terms,captured_at,candidate_sha256,
    ...(!filtered&&{count:report.count,active:report.active,history:report.history,summary:report.summary,metrics:report.metrics,
      decision:report.decision,warnings:report.warnings,drill:report.drill}),rows:filtered||report.rows},
    ['release_id','date','cutoff_at','period','sample','provider','terms',...termKeys,'captured_at','candidate_sha256',
      'count','active','summary','metrics','decision','warnings','drill','before','digest','activated_digest','switched','restored','failures',
      'history','sessions','roster_days','member_sessions','priced','suspended','untraded',
      'missing','rows','code','name','group','field','label','key','unit','status','reason','base','candidate','base_source',
      'candidate_source','base_pub','candidate_pub','free_unit','candidate_unit','added','conflicts','total','na','lost'])
}
export function matchingRows(rows:Row[],group:string,field:string,status:string,query:string){
  const text=query.toLowerCase()
  return rows.filter(r=>(!group||r.group===group)&&(!field||r.field===field)&&(!status||r.status===status)
    &&(!text||r.code.includes(text)||r.name.toLowerCase().includes(text)||r.key.toLowerCase().includes(text)))
}
