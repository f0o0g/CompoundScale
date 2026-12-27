import {timestamp,type Job} from './api'

const phases={close:'收盘更新',late:'凌晨复查',manual:'手动刷新'}
const triggers={manual:'手动',scheduled:'定时',catchup:'补跑',retry:'重试'}
const states={idle:'暂无任务',running:'采集中',waiting:'等待重试',failed:'更新失败',success:'校验完成'}
const sourceStates:Record<string,string>={
  running:'采集中',pending:'等待中',success:'已取得',complete:'已完成',ok:'已取得',failed:'失败',invalid:'待核',
  reused:'已复用',cached:'已复用',unchanged:'无变动',stale:'待更新',waiting:'等待中',skipped:'已跳过',partial:'部分取得'
}
const reasons:Record<string,string>={
  stale:'来源尚未更新',transient:'数据源暂时不可用',invalid:'数据未通过校验',auth:'接口权限不足',
  interrupted:'服务中断',superseded:'已有后续任务'
}
export const sourceStatus=(s:string)=>sourceStates[s]||s
export const jobPhase=(j:Job)=>j.phase?phases[j.phase]||j.phase:'行情更新'
export const jobTrigger=(j:Job)=>j.trigger?triggers[j.trigger]||j.trigger:'—'
export const jobLabel=(j:Job)=>j.status==='success'&&typeof j.changed==='boolean'
  ?j.changed?'已发布新版':'数据无变化':states[j.status]||j.status
export const jobReason=(j:Job)=>j.reason?(reasons[j.reason]||j.reason):''
export const mayRetry=(j:Job)=>!!j.id&&(j.retryable??(j.status==='failed'||j.status==='waiting'))
export const jobAlert=(j:Job)=>{
 const parts:string[]=[]
 if(j.calendar_known===false)parts.push('交易日历待核，暂时无法判断最新收盘日。')
 else if(j.stale)parts.push('行情尚未到齐。目标 '+(j.expected_date||j.target_date||'待核')+'，已发布 '+(j.market_date||'待核')+'。')
 if(j.status==='failed'||j.status==='waiting'){
  parts.push(j.message||jobReason(j)||(j.status==='waiting'?'等待重试。':'更新失败，保留上次成功数据。'))
  if(j.next_retry_at)parts.push('下次重试 '+timestamp(j.next_retry_at)+'。')
 }
 if(j.gaps?.length)parts.push('历史行情待补 '+j.gaps.length+' 个交易日。')
 if(j.journal_warning)parts.push(j.journal_warning)
 return parts.join(' ')
}
