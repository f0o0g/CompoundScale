import type {Context,Draft,Forecast,Quote} from './fiscal'

export interface Field {
  field:string;label:string;period:string;unit:string;scope:string;value:number|null
}
interface Values {
  label:string;unit:string;missing:string
  old:number|string|null;value:number|string|null;delta:number|null;pct:number|null
}
export interface Change extends Values {
  detected_on:string;release_id:string
  id:string;kind:string;period:string;pub:string;source:string
  affected:string;impact:boolean;invalid:boolean;field:string;details?:Values[]
  scope?:string;old_scope?:string;old_period?:string;old_unit?:string;input_field?:string
}
export interface Track {
  release_id:string;saved_at:string
  valuation_id:string;forecast_id:string;code:string;listed:string;share_class:string
  period:string;date:string;target_year:number;target_date:string
  buy:number|null;review:number|null;exit:number|null;pending:boolean;invalid:boolean
  changes:Change[];fields:Field[];active:string[];bound_at:string
}
export interface TrackingData {
  code:string;date:string;release_id:string;revision:number;current:Track|null;history:Track[]
  actions:{valuation_id:string;action:string;reason:string;created_at:string}[]
}
export interface TrackingSource {
  valuation_id:string;revision:number;change_ids:string[];checked:true
}
export type Replay=Pick<Track,'code'|'date'|'release_id'|'forecast_id'|'valuation_id'>
export interface Trial {
  source:TrackingSource;code:string;date:string;release_id:string;forecast_id:string
}
export function historicalTrack(data:TrackingData,id:string){
  if(!id||data.current?.valuation_id===id)return
  return data.history.find(t=>t.code===data.code&&t.valuation_id===id)
}
export function bindRequest(data:TrackingData,q:Quote){
  if(q.code!==data.code||q.date>data.date)throw new Error('当前证券或估值日与跟踪资料不符。')
  if(q.prices.target_date<data.date)throw new Error('目标日已过，请另存一份新估值。')
  if(data.current?.valuation_id===q.id)throw new Error('这份估值已绑定，请到基本面跟踪核对。')
  return {action:'bind',code:q.code,revision:data.revision,release_id:data.release_id,
    valuation_id:q.id,previous_id:data.current?.valuation_id||'',forecast_id:q.forecast_id,review_hash:q.review_hash}
}
export function selectedChanges(track:Track,ids:string[]){
  if(!ids.length)throw new Error('请先选择要复核的变化。')
  const selected=track.changes.filter(c=>ids.includes(c.id))
  if(selected.length!==ids.length)throw new Error('所选记录已变化，请重新核对。')
  const fields=selected.map(c=>c.field).filter(Boolean)
  if(new Set(fields).size!==fields.length)throw new Error('同一假设仅能采用一个新值，请核对期间和来源。')
  return selected
}
export function trialRequest(data:TrackingData,ids:string[]):Trial{
  const t=data.current
  if(!t||data.code!==t.code)throw new Error('估值绑定已变化，请重新核对。')
  selectedChanges(t,ids)
  return {source:{valuation_id:t.valuation_id,revision:data.revision,change_ids:[...ids],checked:true},
    code:t.code,forecast_id:t.forecast_id,date:data.date,release_id:data.release_id}
}
export function verifyTrial(trial:Trial,data:TrackingData){
  const t=data.current
  if(!t||!trial.source.checked||trial.source.revision!==data.revision||data.release_id!==trial.release_id||trial.date!==data.date||
    t.code!==trial.code||data.code!==trial.code||t.forecast_id!==trial.forecast_id||t.valuation_id!==trial.source.valuation_id)
    throw new Error('行情、提醒或绑定已更新。请返回基本面跟踪，重新核对后发起试算。')
  return selectedChanges(t,trial.source.change_ids)
}
// A new snapshot never inherits a model's approval. Preserve only references
// whose contents are identical, even when a corrected report reuses its ID.
export function trialDraft(v:Forecast,fresh:Context,changes:Change[]):Draft{
  if(v.code!==fresh.code||v.period!==fresh.period||v.target_year!==fresh.target_year||
    v.listed!==fresh.listed||v.context.share_class!==fresh.share_class||fresh.date<v.date)
    throw new Error('新资料与原预测的证券身份、股类、估值日或财年不匹配。')
  const draft:Draft=JSON.parse(JSON.stringify(v.draft))
  delete draft.ai_id
  draft.review??={}
  draft.note??=''
  const cards=new Map(fresh.cards.filter(c=>!['na','missing'].includes(c.status)).map(c=>[c.id,JSON.stringify(c)]))
  const unchanged=new Set(v.context.cards.filter(c=>cards.get(c.id)===JSON.stringify(c)).map(c=>c.id))
  for(const r of Object.values(draft.review)){
    r.evidence_ids=r.evidence_ids.filter(id=>unchanged.has(id))
    if(r.action==='adopt'||r.action==='edit')r.action='manual'
  }
  for(const change of changes){
    if(!change.field)continue
    const key=change.field.slice(5)
    const old=draft.scenarios.base[key]
    if(!/^base\.[a-z][a-z0-9_]*$/.test(change.field)||typeof change.value!=='number'||!Number.isFinite(change.value)||
      !change.impact||change.invalid||change.kind!=='operations'||!change.source||
      change.period!==change.old_period||change.unit!==change.old_unit||change.scope!==change.old_scope||
      typeof old!=='number'||old!==change.old||change.missing)
      throw new Error('「'+change.label+'」与原假设不匹配，请返回基本面跟踪核对。')
    draft.scenarios.base[key]=change.value
    draft.review[change.field]={action:'manual',locked:false,evidence_ids:[],
      reason:change.period+' '+change.label+' · '+change.source+' · '+change.pub}
  }
  return draft
}
