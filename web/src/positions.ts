import {num} from './api'
import {downloadNote} from './downloadNote'

export const kinds={buy:'买入',sell:'卖出',dividend:'现金分红',adjust:'股数调整'}
export const dimensions={stock:'单股',industry:'行业',risk:'风险来源'}
export type Kind=keyof typeof kinds
export type Dimension=keyof typeof dimensions
export type Limits=Record<Dimension,number>
type Amount=number|null
interface Summary {
  invested:number;cost:number;value:Amount;realized:number;unrealized:Amount
  dividends:number;profit:Amount;return_pct:Amount;fees:number
}
export interface Position extends Summary {
  code:string;name:string;industry:string;risk:string;shares:number;avg_cost:Amount
  close:Amount;weight_pct:Amount;exceeded:boolean
}
export interface Transaction {
  id:string;seq:number;code:string;name:string;date:string;kind:Kind
  shares:number;price:number;amount:number;fee:number;memo:string;cash_flow:number;realized:number
}
export interface Exposure {
  kind:Dimension;label:string;code:string;value:Amount;weight_pct:Amount
  limit_pct:number;exceeded:boolean;count:number
}
export interface Ledger {
  revision:number;date:string;release_id:string;summary:Summary
  positions:Position[];transactions:Transaction[];groups:Exposure[];limits:Limits;missing:string[]
}
export const pct=(n:Amount)=>n==null?'—':num(n)+'%'
export const signed=(n:Amount)=>(n!=null&&n>0?'+':'')+num(n)
export const cash=(n:Amount)=>n==null?'—':num(n)+' 元'
export const trade=(k:Kind)=>k==='buy'||k==='sell'
export function describe(t:Transaction){
  const amount=trade(t.kind)?num(t.shares,0)+' 股 × '+cash(t.price):t.kind==='dividend'?cash(t.amount):num(t.shares,0)+' 股'
  return [t.date,t.name,kinds[t.kind],amount].join(' · ')
}
export const basis=[
  '按流水日期从早到晚重算，同日按首次录入顺序。买入费用计入成本，卖出按移动平均成本结转，已实现盈亏已扣除卖出费用。',
  '累计盈亏 = 已实现盈亏 + 浮动盈亏 + 实际到账分红。费用已计入盈亏。累计回报率按累计盈亏除以历次买入总支出计算，未年化。',
  '仓位按当前持股市值占全部持股市值计算，不含账户闲置现金。持仓缺价时组合市值、累计盈亏、仓位和相关集中度留空。',
  '仅统计已登记流水。现金分红按实际到账总额手动登记。送转与拆合股用股数调整登记，持仓总成本不变。'
]
function row(...cells:(string|number)[]){
  return '| '+cells.map(v=>String(v).replaceAll('\\','\\\\').replaceAll('|','\\|').replace(/[\r\n]+/g,' ')).join(' | ')+' |'
}
export function exportLedger(book:Ledger){
  const s=book.summary
  const lines=['# 持仓与收益 · '+book.date,'',
    '收盘数据批次 '+book.release_id+' · 账本版本 '+book.revision+' · 人民币元','',
    '## 组合汇总','',row('持仓市值','剩余成本','累计买入支出','已实现盈亏','浮动盈亏','到账分红','累计费用','累计盈亏','累计回报率'),
    '| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |',
    row(num(s.value),num(s.cost),num(s.invested),signed(s.realized),signed(s.unrealized),num(s.dividends),num(s.fees),signed(s.profit),pct(s.return_pct)),
    ...(book.missing.length?['','收盘价缺失　'+book.missing.join('、')]:[]),'',
    '## 持仓与已清仓证券','',
    row('代码','公司','行业','风险来源','股数','平均成本','收盘价','市值','仓位','已实现盈亏','浮动盈亏','分红','累计盈亏','累计回报率'),
    '| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |',
    ...book.positions.map(p=>row(p.code,p.name,p.industry,p.risk||'未分类',p.shares,num(p.avg_cost,4),num(p.close),num(p.value),pct(p.weight_pct),signed(p.realized),signed(p.unrealized),num(p.dividends),signed(p.profit),pct(p.return_pct))),
    '','## 集中度','',row('类别','分组','证券数','市值','占比','上限','超限'),
    '| --- | --- | ---: | ---: | ---: | ---: | --- |',
    ...book.groups.map(g=>row(dimensions[g.kind],g.label,g.count,num(g.value),pct(g.weight_pct),pct(g.limit_pct),g.weight_pct==null?'—':g.exceeded?'是':'否')),
    '','## 全部流水','',row('日期','序号','代码','公司','类型','股数','成交价','成交额或分红','费用','现金净额','卖出盈亏','备注'),
    '| --- | ---: | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |',
    ...book.transactions.map(t=>row(t.date,t.seq,t.code,t.name,kinds[t.kind],t.kind==='dividend'?'—':t.shares,trade(t.kind)?num(t.price):'—',num(t.amount),num(t.fee),signed(t.cash_flow),t.kind==='sell'?signed(t.realized):'—',t.memo)),
    '','## 计算口径','',...basis.map(t=>'- '+t)]
  downloadNote('持仓与收益-'+book.date+'.md',lines)
}
