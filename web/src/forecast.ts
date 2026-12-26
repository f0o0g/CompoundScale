import type {Entry,MethodsState} from './methods'
import {num} from './api'

export interface Adjust {eps_pct:Entry; pe_pct:Entry; dividend_pct:Entry}
export interface Scenario {
  terminal_price:number;terminal_eps:number;pe:number;dividends:number[];dividend_pv:number;terminal_pv:number
  max_price:number;buy_price:number;irr_pct:number;review_price:number;exit_price:number
  margin_pct:number|null;terminal_weight_pct:number|null
}
export const cases={bear:'悲观',base:'基准',bull:'乐观'}
export interface Discipline {
  ceiling:number;base_ok:boolean;bear_ok:boolean;required_value:number;terminal_price:number;terminal_eps:number
  pe:number;eps_room_pct:number;revenue_yi:number|null;parent_margin_pct:number|null
}
export interface ForecastResult {
  discipline:Discipline
  scenarios:Record<keyof typeof cases,Scenario>
  reverse:{terminal_price:number|null;terminal_eps:number|null;growth_pct:number|null;pe:number|null;level_dividend:number|null;reason:string}
  ladder:{rate_pct:number;price:number}[]
  sensitivity:{eps_pct:number;pe_pct:number;terminal_eps:number;pe:number;max_price:number;buy_price:number;irr_pct:number}[]
}
export interface Plan {
  id:string;date:string;code:string;release_id:string;saved_at:string;memo:string;formula:string;close:number|null
  inputs:{price:number;eps:number|null;pe:number;terminal_eps:number;required_pct:number;margin_pct:number
    shares_yi?:number|null;parent_margin_pct?:number|null;revenue_yi?:number|null
    review_pct:number;exit_pct:number;dividends:number[];bear:Adjust;bull:Adjust}
  methods:MethodsState;base:Scenario;discipline:Discipline
}
export const show=(n:Entry|null|undefined,unit='')=>n==null||n===''?'—':
  (n!==0&&Math.abs(n)<0.005||Math.abs(n)>=1e7?n.toPrecision(3):num(n))+unit
export const moves=(n:number):Adjust=>({eps_pct:n,pe_pct:n,dividend_pct:n})
