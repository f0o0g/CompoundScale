<script setup lang="ts">
import {computed,onUnmounted,ref,watch} from 'vue'
import {api,errorText,num,timestamp,type Job,type JobPage,type Screen} from './api'
import {jobAlert,jobLabel,jobPhase,jobReason,jobTrigger,mayRetry,sourceStatus} from './daily'

const props=defineProps<{job:Job;data?:Screen;busy:boolean;recovery?:boolean}>()
defineEmits<{refresh:[];retry:[id:string]}>()
const tabs={overview:'更新概况',history:'任务记录',month:'运行月报'}
const tab=ref<keyof typeof tabs>('overview')
const feed=ref<JobPage>(),loading=ref(false),error=ref('')
const summary=computed(()=>feed.value?.summary)
const pages=computed(()=>Math.max(1,Math.ceil((feed.value?.total||0)/(feed.value?.page_size||10))))
const alert=computed(()=>jobAlert(props.recovery?{...props.job,next_retry_at:undefined}:props.job))
const currentData=computed(()=>!props.job.current_release_id||props.job.current_release_id===props.data?.release_id?props.data:undefined)
const currentDate=computed(()=>props.job.market_date||currentData.value?.dates.at(-1)||'—')
const fallbackCounts=computed(()=>{
  const d=currentData.value
  if(!d||d.date!==currentDate.value||d.rows.length!==d.roster_count)return
  return {priced:d.quote_count,suspended:d.rows.filter(s=>s.quote_status==='suspended').length,
    untraded:d.rows.filter(s=>s.quote_status==='untraded').length,missing:d.rows.filter(s=>s.quote_status==='missing').length}
})
const currentCounts=computed(()=>props.job.current_counts||fallbackCounts.value||(props.job.status==='success'?props.job.counts:undefined))
const roster=computed(()=>{
  if(props.job.scope==='pilot')return '试点样本'
  const counts=currentCounts.value
  if(counts)return currentDate.value+' · '+num(counts.priced+counts.suspended+counts.untraded+counts.missing,0)+' 家'
  return currentData.value?.roster_date?currentData.value.roster_date+' · '+num(currentData.value.roster_count,0)+' 家':'—'
})
const successRate=computed(()=>{
  const s=summary.value
  return s&&s.days>0?100*s.on_time/s.days:null
})
const jobTime=(seconds?:number|null)=>seconds==null?'—':num(seconds,seconds%1===0?0:1)+' 秒'
const dateTime=(at?:string)=>timestamp(at).slice(0,16)
const severity=(j:Job)=>j.status==='failed'||j.status==='waiting'?'delayed':j.status==='idle'?'off':''
const changeText=(values:NonNullable<Job['changes']>)=>
 '新增 '+num(values.added,0)+' 条　更正 '+num(values.updated,0)+' 条　撤销 '+num(values.cancelled,0)+' 条　涉及 '+num(values.affected,0)+' 家'
let sequence=0
async function read(page=feed.value?.page||1){
 const seq=++sequence
 loading.value=true;error.value=''
 try{
   const data=await api<JobPage>('/jobs?page='+page+'&page_size=10')
   if(seq!==sequence)return
   if(data.total>0&&!data.jobs.length&&page>1){void read(1);return}
   feed.value=data
 }catch(e){if(seq===sequence)error.value=errorText(e)}
 finally{if(seq===sequence)loading.value=false}
}
watch(tab,t=>{if(t!=='overview')void read(t==='history'?1:undefined)})
watch([()=>props.job.id,()=>props.job.status,()=>props.job.attempt,()=>props.job.finished_at,()=>props.job.current_release_id],()=>{
 if(tab.value!=='overview')void read()
})
onUnmounted(()=>{sequence++})
</script>
<template>
 <section class="panel stack monitor" aria-label="行情采集">
  <div class="edge">
    <div class="inline">
      <h2>行情采集</h2>
      <span class="tag" :class="severity(job)">{{jobLabel(job)}}</span>
      <small>{{job.scope==='pilot'?'试点样本':'沪市全部 A 股'}}　{{recovery?'恢复副本 · 仅查看记录':job.auto_refresh===false?'自动更新已关闭':job.auto_refresh?'自动更新已开启':'北京时间'}}</small>
    </div>
    <div class="inline">
      <button v-if="job.id&&mayRetry(job)" @click="$emit('retry',job.id)" :disabled="recovery||busy">重试本次任务</button>
      <button class="primary" @click="$emit('refresh')" :disabled="recovery||busy"><Ico name="refresh" :class="{spin:busy}"/>{{busy?'正在更新…':'刷新行情'}}</button>
    </div>
  </div>
  <div class="dates">
    <div><small>应更新至</small><b>{{job.expected_date||'待核'}}</b></div>
    <div><small>已发布行情日</small><b :class="{warn:job.stale}">{{currentDate}}</b></div>
    <div><small>最近检查</small><b>{{dateTime(job.last_checked_at)}}</b></div>
    <div><small>最近发布</small><b>{{dateTime(job.last_published_at||currentData?.updated_at)}}</b></div>
    <div><small>{{!recovery&&job.next_retry_at?'下次重试':'下次自动执行'}}</small><b>{{recovery?'已关闭':job.next_retry_at?dateTime(job.next_retry_at):job.auto_refresh===false?'已关闭':dateTime(job.next_run_at)}}</b></div>
  </div>
  <div v-if="alert||job.calendar_warning||job.watch_warning" class="notice" role="status">
    <p v-if="alert">{{alert}}</p>
    <p v-if="job.calendar_warning">{{job.calendar_warning}}</p>
    <p v-if="job.watch_warning">自选提醒未同步，请打开「我的组合」重试。</p>
    <p v-if="job.gaps?.length">{{job.gaps[0]}}{{job.gaps.length>1?' 至 '+job.gaps.at(-1):''}} 尚有缺口。可在下方<a href="#history-coverage">历史数据与补采</a>{{recovery?'查看覆盖情况':'核对并补查'}}。</p>
  </div>
  <p v-if="job.status==='running'" role="status" class="proof">{{job.progress||job.message||'正在检查最新收盘数据…'}}</p>
  <div class="edge">
    <div class="toggle" role="group" aria-label="查看行情更新">
      <button v-for="(name,key) in tabs" :key="key" @click="tab=key" :aria-pressed="tab===key">{{name}}</button>
    </div>
    <button v-if="tab!=='overview'" class="text" @click="read()" :disabled="loading"><Ico name="refresh"/>重新读取</button>
    <small v-else>以北京时间为准。行情刷新和资料复查不会调用 DeepSeek。</small>
  </div>
  <template v-if="tab==='overview'">
    <div class="split">
      <div class="group">
        <h3>发布数据</h3>
        <dl>
          <dt>在市名单</dt><dd>{{roster}}</dd>
          <dt>发布版本</dt><dd>{{job.current_release_id||currentData?.release_id||'—'}}</dd>
          <dt>筛选截止</dt><dd>{{timestamp(data?.cutoff_at)}}{{data&&!currentData?' · 已选版本':''}}</dd>
          <dt>日历依据</dt><dd>{{job.calendar_source||currentData?.calendar_source||'待核'}}</dd>
        </dl>
        <div v-if="currentCounts" class="inline counts-text">
          <span>有价 <b>{{num(currentCounts.priced,0)}}</b></span>
          <span>停牌 <b>{{num(currentCounts.suspended,0)}}</b></span>
          <span>无成交 <b>{{num(currentCounts.untraded,0)}}</b></span>
          <span :class="{warn:currentCounts.missing}">待核缺价 <b>{{num(currentCounts.missing,0)}}</b></span>
        </div>
      </div>
      <div class="group">
        <div class="edge">
          <h3>最近任务</h3>
          <small v-if="job.id">{{jobTrigger(job)}} · {{jobPhase(job)}} · 第 {{job.attempt||1}} 次尝试</small>
        </div>
        <template v-if="job.id">
          <dl>
            <dt>任务编号</dt><dd>{{job.id}}</dd>
            <dt>目标行情日</dt><dd>{{job.target_date||'待核'}}</dd>
            <dt>来源行情日</dt><dd>{{job.actual_date||'—'}}</dd>
            <dt>开始时间</dt><dd>{{timestamp(job.started_at||job.updated_at)}}</dd>
            <dt>执行耗时</dt><dd>{{jobTime(job.duration_seconds)}}</dd>
          </dl>
          <p class="muted" v-if="job.message&&job.status==='success'">{{job.message}}</p>
          <p class="muted" v-if="job.changes">{{changeText(job.changes)}}</p>
        </template>
        <p v-else class="muted">暂无采集记录。开启自动更新后，系统将在收盘后检查行情，次日凌晨复查晚到资料。</p>
      </div>
    </div>
    <div v-if="job.sources?.length" class="providers">
      <div v-for="(s,i) in job.sources" :key="i">
        <strong>{{s.name}}</strong>
        <span :class="{warn:s.status==='failed'||s.status==='partial'}">{{sourceStatus(s.status)}} {{s.count!=null?'· '+num(s.count,0)+' 家':''}}</span>
        <small v-if="s.message">{{s.message}}</small>
      </div>
    </div>
  </template>
  <template v-else>
    <p v-if="error" class="notice" role="alert">{{error}} 请重新读取任务记录。</p>
    <p v-if="loading&&!feed" role="status">正在读取…</p>
    <template v-if="feed&&tab==='history'">
      <div class="log" :aria-busy="loading">
        <p v-if="!feed.total" class="muted">尚无任务记录。定时采集、补跑和手动刷新会保存在这里。</p>
        <details v-for="entry in feed.jobs" :key="entry.id">
          <summary>
            <span class="tag" :class="severity(entry)">{{jobLabel(entry)}}</span>
            <span>{{jobTrigger(entry)}} · {{jobPhase(entry)}}</span>
            <span>目标 {{entry.target_date||'待核'}}</span>
            <span>来源 {{entry.actual_date||'—'}}</span>
            <span>{{dateTime(entry.started_at||entry.updated_at)}}</span>
            <Ico name="down"/>
          </summary>
          <div class="body">
            <div class="edge">
              <strong>{{entry.message||jobLabel(entry)}}</strong>
              <button v-if="entry.id&&mayRetry(entry)" :disabled="recovery||busy" @click="$emit('retry',entry.id)">重试任务</button>
            </div>
            <p v-if="entry.reason&&jobReason(entry)!==entry.message" class="warn">{{jobReason(entry)}}</p>
            <p v-if="entry.next_retry_at">下次重试 {{timestamp(entry.next_retry_at)}}</p>
            <p>第 {{entry.attempt||1}} 次尝试　耗时 {{jobTime(entry.duration_seconds)}}　结束 {{timestamp(entry.finished_at)}}</p>
            <p v-if="entry.changes">{{changeText(entry.changes)}}</p>
            <p v-for="(s,i) in entry.sources" :key="i">{{s.name}} · {{sourceStatus(s.status)}} {{s.count!=null?'· '+num(s.count,0)+' 家':''}} {{s.message}}</p>
            <small>任务 {{entry.id}}　发布版本 {{entry.release_id||'—'}}</small>
          </div>
        </details>
      </div>
      <div v-if="feed.total" class="edge pages">
        <small>共 {{feed.total}} 条，展开任务可查看详情。</small>
        <div class="inline">
          <button @click="read(feed.page-1)" :disabled="loading||feed.page<=1" aria-label="上一页任务"><Ico name="prev"/></button>
          <span>{{feed.page}} / {{pages}}</span>
          <button @click="read(feed.page+1)" :disabled="loading||feed.page>=pages" aria-label="下一页任务"><Ico name="next"/></button>
        </div>
      </div>
    </template>
    <template v-if="summary&&tab==='month'">
      <div class="edge">
        <h3>{{summary.month}}　运行月报</h3>
        <small v-if="summary.period_start&&summary.period_end">监测期 {{summary.period_start}} 至 {{summary.period_end}}</small>
      </div>
      <div class="report">
        <div class="rate">
          <small>20:00 前按时发布率</small>
          <strong>{{successRate==null?'—':num(successRate,1)+'%'}}</strong>
          <progress v-if="successRate!=null" :value="successRate" max="100" aria-label="按时发布率"></progress>
          <span>{{summary.days?summary.on_time+' / '+summary.days+' 个交易日':'暂无已到检查时间的交易日'}}</span>
        </div>
        <div><small>未按时发布</small><b>{{summary.late}} 天</b></div>
        <div><small>其中已补上</small><b>{{summary.recovered}} 天</b></div>
        <div><small>失败与待重试</small><b>{{summary.failed}} 次</b></div>
        <div><small>任务平均耗时</small><b>{{jobTime(summary.avg_duration_seconds)}}</b></div>
        <div><small>当前待核缺价</small><b>{{num(summary.missing,0)}} 家</b></div>
      </div>
      <p class="muted">仅统计启用监测后、当月已到 20:00 检查点的交易日。多次重试同一天只计一次。待核缺价不包括已证实的停牌和无成交。</p>
    </template>
  </template>
 </section>
</template>
<style scoped>
.monitor{margin-bottom:17px;overflow-wrap:anywhere}
h3{margin:0;font-size:15px}
.tag{justify-self:start}
.delayed{color:var(--warn);background:#fff1d9}
.off{background:#eef2ef;color:var(--muted)}
.dates,.report{display:grid;grid-template-columns:repeat(2,minmax(0,.85fr)) repeat(3,minmax(0,1.1fr));border:1px solid var(--line);border-radius:9px;overflow:hidden;background:var(--line);gap:1px}
.dates div,.report div{background:#f7faf7;padding:12px 16px}
b{display:block;font-size:16px;font-weight:600;line-height:1.4;margin-top:3px}
.toggle{margin:0;width:min(100%,328px)}
.split{gap:0}
.group,.body{display:grid;gap:10px}
.group{padding-right:22px}
.group+.group{border-left:1px solid var(--line);padding:0 0 0 22px}
dl,.body,.counts-text{font-size:13px}
.counts-text{border-top:1px dashed var(--line);padding-top:9px}
.counts-text b{display:inline;font-size:14px}
.providers{display:flex;flex-wrap:wrap;gap:8px}
.providers div{display:grid;flex:1 1 155px;border:1px solid var(--line);border-radius:7px;padding:9px 12px;font-size:13px;gap:3px}
.providers span:not(.warn){color:var(--muted)}
details{background:white;border-top:1px solid var(--line);padding:0;border-radius:0}
summary{display:grid;grid-template-columns:.85fr 1.25fr 1.1fr 1.1fr 1.4fr 18px;align-items:center;gap:10px;padding:12px 5px;color:var(--ink);font-weight:500}
summary::-webkit-details-marker{display:none}
details[open] summary .ico{transform:rotate(180deg)}
.body{padding:14px;background:#f7faf7;border-radius:8px;margin-bottom:10px}
.pages button{padding:4px 8px;min-height:32px}
.report{grid-template-columns:1.4fr repeat(5,minmax(0,1fr));align-items:stretch}
.report div{display:flex;flex-direction:column;justify-content:center;gap:4px}
.report .rate{color:white;background:var(--deep);font-size:12px}
.rate small{color:#d8eee5}
.rate strong{font-size:23px}
progress{width:100%;height:6px;accent-color:#b5dca2}
@media(max-width:975px){
 .dates,.report{grid-template-columns:repeat(3,minmax(0,1fr))}
 .dates div:nth-child(2){grid-column:span 2}
 .group{padding:0}
 .group+.group{margin-top:16px;border:0;border-top:1px solid var(--line);padding:16px 0 0}
 summary{grid-template-columns:1fr 1.5fr 1.5fr 18px;gap:7px}
 summary .ico{grid-column:4;grid-row:1}
 summary span:nth-child(5){grid-column:2;grid-row:2}
 summary span:nth-child(4){grid-column:3;grid-row:2}
}
@media(max-width:650px){
 .dates,.report{grid-template-columns:repeat(2,minmax(0,1fr))}
 .dates div:nth-child(2){grid-column:auto}
 .dates div:last-child{grid-column:span 2}
 .dates div,.report div{padding:10px}
 .dates b{font-size:14px}
 summary{grid-template-columns:1fr 1fr 18px}
 summary .ico{grid-column:3;grid-row:1}
 summary span:nth-child(3){grid-column:1;grid-row:2}
 summary span:nth-child(4){grid-column:2;grid-row:2}
 summary span:nth-child(5){grid-column:span 2;grid-row:3;color:var(--muted);font-size:12px}
}
</style>
