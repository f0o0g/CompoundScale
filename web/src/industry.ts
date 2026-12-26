export type Entry=number|''
export interface Field {key:string;label:string;unit:string;help:string;group:string;min:number;max:number;example:number}
export interface Annual {revenue:number;net_profit:number;profit:number;eps:number;dps:number}
export interface CashForecast {fcfe:number;per_share:number;dividends:number;surplus:number;coverage:number|null}
export interface Fact {period:string;pub:string;source:string;revenue:number|null;net_profit:number|null;profit:number|null;eps:number|null}
export interface IndustryContext {
  code:string;date:string;name:string;dates:string[];release_id:string;reports:Fact[]
  shares:{date:string;pub:string;total:number|null;source?:string}|null
  modes:{fields:Field[];drivers:string[]}[]
}
export interface Projection {
  cash?:CashForecast
  revenue:number;cost:number;lines:{label:string;unit:string;value:number}[];warnings:string[]
  remaining:{revenue:number;cost:number;gross:number;pretax:number;tax:number;net_profit:number;profit:number}
  annual:Annual;grid:{i:number;j:number;a:number;b:number;annual:Annual|null;error?:string}[]
}
export interface IndustryVersion {
  cash_inputs?:Record<string,number>;cash?:CashForecast;first_pub?:string
  id:string;version:number;code:string;date:string;year:number;quarters:number;period:string;release_id:string
  formula:string;saved_at:string;inputs:Record<string,number>;annual:Annual;source:string;manual:boolean;reference:Fact|null
  run_id:string;shock_a:number;shock_b:number;actual:Fact|null
  errors?:Record<Exclude<keyof Annual,'dps'>,{delta:number|null;pct:number|null}>;retrospective?:boolean
}
export interface IndustryAdvice {
  code:string;cutoff:string;year:number;quarters:number;id:string;industry_mode:number
  assumptions:Record<string,number|null>;analysis:string;mode:string
}
export interface IndustryAnchor {
  code:string;date:string;release:string;year:number;version:number;eps:number;dps:number;id:string
}
export const routes=(code:string)=>code==='600900'?['售电量','总来水量','流域降水量']:['原铝结算价','沪铝含税价','伦铝美元价']
export const companyNames:Record<string,string>={'600900':'长江电力','601600':'中国铝业'}
export const restNames=['','第二至第四季度','下半年','第四季度']
