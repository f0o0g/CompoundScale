export interface Session {username:string;demo:boolean;mode:string;deepseek_enabled:boolean;can_manage_notes:boolean;recovery?:boolean}
export interface Job {
  id?:string;status:'idle'|'running'|'waiting'|'failed'|'success';message?:string;updated_at?:string;scope?:string
  progress?:string;watch_warning?:boolean;phase?:'close'|'late'|'manual';trigger?:'manual'|'scheduled'|'catchup'|'retry'
  target_date?:string;actual_date?:string;started_at?:string;finished_at?:string;duration_seconds?:number
  attempt?:number;next_retry_at?:string;retryable?:boolean;release_id?:string;changed?:boolean;reason?:string
  sources?:{name:string;status:string;count?:number;message?:string}[]
  changes?:{added:number;updated:number;cancelled:number;affected:number}
  counts?:{priced:number;suspended:number;untraded:number;missing:number}
  market_date?:string;expected_date?:string;calendar_known?:boolean;auto_refresh?:boolean;stale?:boolean
  gaps?:string[];calendar_source?:string;calendar_warning?:string;journal_warning?:string
  current_counts?:{priced:number;suspended:number;untraded:number;missing:number}
  next_run_at?:string;last_checked_at?:string;last_published_at?:string;current_release_id?:string
}
export interface JobPage {
  jobs:Job[];page:number;page_size:number;total:number;latest:Job
  summary:{
    month:string;period_start?:string;period_end?:string;days:number;on_time:number;late:number;recovered:number
    failed:number;missing:number;avg_duration_seconds:number|null
  }
}
export interface Budget {month:string;limit:number;spent:number;reserved:number;remaining:number;live_available:boolean;pending:{request_id:string;month:string;reserved:number}[]}
export const metrics = ['pe','pb','yield'] as const
export type Key = typeof metrics[number]
export type Basis = 'rolling' | 'annual'
export type View = 'a' | 'whole'
export const names = {pe:'市盈率', pb:'市净率', yield:'总额股息率'}
export const basisNames = {rolling:'滚动',annual:'年报'}
export type Values = Record<Key | 'close',number|null>
export interface Stock extends Values {
  code:string;name:string;industry:string;period:string;reason:Partial<Record<Key,string>>
  quote_status?:'priced'|'missing'|'suspended'|'untraded'
  dps_yield:number|null;dps_reason:string;dps_total:number|null
  finance:{period:string;roe:number|null;roic:number|null;fcf:number|null;debt_ratio:number|null;cash_conversion_5y:number|null;interest_coverage:number|null}
}
export interface Screen {
  rows:Stock[];dates:string[];date:string;cutoff_at:string;updated_at:string;release_id:string;mode:string;warning?:string
  universe_kind:'sse_a'|'sample';roster_count:number;roster_date:string;coverage_complete:boolean;quote_count:number;unknown_membership?:number
  calendar_known:boolean;calendar_source:string;roster_source:string;labels_historical:boolean
  status_counts?:Record<Key|'dps_yield',{valid:number;na:number;missing:number}>
}
export type FilterKey=Key|'dps_yield'|'roe'|'roic'|'fcf'|'debt_ratio'|'cash_conversion_5y'|'interest_coverage'
export type SortKey=FilterKey|'code'|'close'|'year'
export interface ScreenFilters {
  board:string;industry:string;query:string;only_favorites:boolean;favorites:string[]
  status:number;sort:SortKey;direction:number;finance_view:boolean;page_size:number
  metrics:Record<FilterKey,{op:'<'|'≤'|'>'|'≥';value:''|number}>
}
export interface ScreenSummary {
  id:string;name:string;created_at:string;count:number
  date:string;basis:Basis;view:View;universe:string;release_id:string
}
export interface ScreenDraft extends Omit<ScreenSummary,'id'|'name'|'count'|'created_at'> {
  filters:ScreenFilters;codes:string[]
}
export interface SavedScreen extends ScreenSummary,ScreenDraft {rows:Stock[]}
export interface AnnualRow {
  period:string;pub:string|null;source?:string
  [key:string]:string|number|null|undefined
}
export interface Financials {
  rows:AnnualRow[];count:number;eps:number|null;eps_basis:string;dividend:number|null;dividend_reason:string
}
export interface Distribution {
  first?:string;last?:string
  count:number;current:number|null;rank_pct:number|null;q25:number|null;median:number|null;q75:number|null
}
export type Percentiles=Record<Basis,Record<'1'|'3'|'5'|'all',Record<Key,Distribution>&{start:string;days:number}>>
export interface Detail {
  release_id:string;percentiles:Percentiles
  code:string;name:string;industry:string;date:string;dates:string[]
  financials:Financials
  history:(Values & {date:string;annual:Values})[]
  filings:{period:string;pub:string;profit:number|null;equity:number|null;source:string}[]
  dividends:{year:number;ex:string;paid?:string;cash_a?:number;per_ten?:number;dps_a?:number;source:string}[]
  rolling:Omit<Stock,'finance'>;annual:Omit<Stock,'finance'>
  evidence: Record<Basis,Record<Key,{formula:string;numerator:number|string|null;denominator:number|string|null;sources:string[];reason?:string}>>
}
export const num = (v:number|null|undefined, digits=2) => typeof v === 'number' && Number.isFinite(v)
  ? v.toLocaleString('zh-CN',{minimumFractionDigits:digits, maximumFractionDigits:digits}) : '—'
export const display = (s:Omit<Stock,'finance'>,k:Key) => s[k] == null ? s.reason?.[k] || '缺失' : num(s[k])+(k==='yield'?'%':'')
export const dpsDisplay = (s:Pick<Stock,'dps_yield'|'dps_reason'>) =>
  s.dps_yield==null ? s.dps_reason||'缺失' : num(s.dps_yield)+'%'
export const timestamp = (v?:string) => v ? v.replace('T',' ').slice(0,19) : '—'
export const errorText = (e:unknown) => e instanceof Error ? e.message : '操作失败，请重试。'
export const params = (p:Record<string,string>) => new URLSearchParams(Object.entries(p).filter(([,v])=>v)).toString()

export async function api<T>(path:string,method='GET',body?:unknown):Promise<T>{
  const data = body instanceof FormData ? body : body===undefined ? undefined : JSON.stringify(body)
  let response:Response
  try {
    response = await fetch('/api/v1'+path, {
      method, body:data, credentials:'same-origin',cache:'no-store',
      headers:typeof data==='string'?{'Content-Type':'application/json'}:{},
    })
  } catch {throw new Error('无法连接服务，请检查网络和后端状态。')}
  const result:unknown = await response.json().catch(()=>null)
  if (!response.ok || (result as {error?:string})?.error) {
    if (response.status===401 && path!=='/session') window.dispatchEvent(new Event('expired'))
    const msg = (result as {error?:string})?.error
    throw new Error(msg || '请求失败（'+response.status+'），请稍后重试。')
  }
  if(!result && response.status!==204) throw new Error('响应内容异常，请检查后端服务。')
  return result as T
}
