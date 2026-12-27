import {downloadNote} from './downloadNote'

export interface DateGap {start:string;end:string;count:number}
export interface HistoryRow {
  code:string;name:string;listed:string;delisted:string;first:string;last:string
  expected:number;priced:number;outside_calendar:number;suspended:number;untraded:number;missing:number;gaps:DateGap[]
  absence_observed:string
  filings:number;shares:number;dividends:number;unverified:number;source:string
  filing_revisions:number;share_revisions:number;strict_reason:string;strict_yield:number|null
  pending_dividends:{id:string;ex:string;year:number;pub:string;source:string;reason:string}[]
  dps_since:string;dps_until:string;first_filing:string;first_share:string;fail_reason:string
}
export interface HistoryReport {
  release_id:string;start:string;end:string;as_of:string;calendar_source:string
  days:number;roster_days:number;roster_gaps:string[];rows:HistoryRow[]
}
export const jobLabels={idle:'暂无任务',running:'正在补采',paused:'已暂停',success:'补采完成',partial:'部分完成',failed:'补采失败'}
export interface HistoryJob {
  status:keyof typeof jobLabels;id?:string;start?:string;end?:string;codes?:string[]
  done?:number;total?:number;failed?:number;progress?:string;message?:string;release_id?:string;publishing?:boolean
}
export function period(first?:string,last?:string):string{
  if(!first&&!last)return '—'
  return first&&first===last?first:(first||'待核')+' 至 '+(last||'待核')
}
export function exportCoverage(data:HistoryReport,rows:HistoryRow[]){
  const cell=(v:string|number)=>String(v).replace(/[\r\n|]/g,' ').replaceAll('<','&lt;').replaceAll('>','&gt;')
  const lines=[
    '# 沪市历史数据复核清单','',
    '- 检查区间 '+period(data.start,data.end),
    '- 行情截至 '+data.as_of+'，发布版本 '+data.release_id,
    '- 已核日历 '+data.days+' 日，已核名单 '+data.roster_days+' 日',
    '- 交易日历内缺少完整名单的日期 '+(data.roster_gaps?.join('、')||'未发现'),
    '- 日历来源 '+cell(data.calendar_source||'待核实'),
    '- 当前筛选 '+rows.length+' 家，报告共 '+data.rows.length+' 家',
    '- 只按已核交易日盘点行情缺口。未核实的名单和空白记录不能证明当日停牌、退市或零分红。',
    '', '| 代码 | 公司 | 上市 | 退市 | 首次缺席 | 有价区间 | 应查日 | 有价日 | 其中日历待核 | 停牌日 | 无成交日 | 行情缺口日 | 缺口区间 | 首份财报 | 财报记录 | 首份股本 | 股本记录 | 每股派息覆盖 | 派息记录 | 总额待核笔数 | 财报修订 | 股本修订 | 截止日滚动股息率（A 股） | 异常 | 来源 |',
    '|'+ '---|'.repeat(25)
  ]
  for(const r of rows){
    const gaps=r.gaps.map(g=>period(g.start,g.end)+'（'+g.count+' 日）').join('、')
    lines.push('| '+[r.code,r.name,r.listed,r.delisted||'—',r.absence_observed||'—',period(r.first,r.last),
      r.expected,r.priced,r.outside_calendar,r.suspended,r.untraded,r.missing,gaps||'—',
      r.first_filing||'—',r.filings,r.first_share||'—',r.shares,period(r.dps_since,r.dps_until),r.dividends,r.unverified,
      r.filing_revisions,r.share_revisions,r.strict_yield==null?r.strict_reason||'待核':r.strict_yield.toFixed(4)+'%',r.fail_reason||'—',r.source||'—']
      .map(cell).join(' | ')+' |')
  }
  lines.push('','## 截止日仍缺总额依据的已实施分红','',
    '按除息日列出可见历史事件，包含本次行情区间之前的分红。实际影响取决于估值窗口和口径。','',
    '| 代码 | 事件编号 | 财年 | 除息日 | 公开时间 | 缺口 | 来源 |','|'+ '---|'.repeat(7))
  for(const r of rows)for(const d of r.pending_dividends||[])
    lines.push('| '+[r.code,d.id,d.year,d.ex,d.pub,d.reason,d.source||'待核'].map(cell).join(' | ')+' |')
  downloadNote('历史复核-'+data.start+'-'+data.end+'.md',lines)
}
