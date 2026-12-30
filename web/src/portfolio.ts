import type {Basis,Key} from './api'
import type {Track} from './tracking'

export const priceKeys=['buy','review','exit'] as const
export const ratios=['pe_max','pb_max','yield_min'] as const
export const labels={buy:'买入观察价',review:'减仓复核价',exit:'退出复核价',pe_max:'市盈率上限',pb_max:'市净率上限',yield_min:'总额股息率下限'}
export type Rule=keyof typeof labels
export type Settings=Record<Rule,number|null>&{
  code:string;group:string;note:string;enabled:boolean;reports:boolean;basis:Basis;plan_id:string
}
export type WatchItem=Settings&{
  name:string;industry:string;plan_date:string;plan_saved_at:string;irr_pct:number|null
  close:number|null;pe:number|null;pb:number|null;yield:number|null;reason:Partial<Record<Key,string>>
  period:string;active:Rule[];added_at:string
  fiscal?:Omit<Track,'changes'|'fields'>
}
export interface Alert {
  id:string;code:string;name:string;date:string;created_at:string;kind:Rule|'report'|'fiscal_pending'|'fiscal_buy'|'fiscal_review'|'fiscal_exit';title:string;message:string
  valuation_id?:string
  value:number|null;threshold:number|null;basis:Basis;read:boolean;release_id:string
}
export interface WatchList {
  items:WatchItem[];alerts:Alert[];unread:number;revision:number;date:string;release_id:string
}
export const labelLimit=(k:Rule)=>k==='buy'||k==='pe_max'||k==='pb_max'?'≤':'≥'
export const abbreviations={buy:'买入',review:'减仓',exit:'退出',pe_max:'PE',pb_max:'PB',yield_min:'总额股息率'}
export const unit=(k:Rule)=>k==='yield_min'?'%':k==='pe_max'||k==='pb_max'?'倍':'元'
export function formatLimit(n:number|null){
  return n==null?'—':n.toLocaleString('zh-CN',{minimumFractionDigits:2,maximumFractionDigits:4})
}
