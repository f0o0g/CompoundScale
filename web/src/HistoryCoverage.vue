<script setup lang="ts">
import {computed,onUnmounted,ref,watch} from 'vue'
import {api,errorText,params} from './api'
import {exportCoverage,jobLabels,period,type DateGap,type HistoryJob,type HistoryReport,type HistoryRow} from './coverage'

const props=defineProps<{active:boolean;full:boolean;release:string;recovery?:boolean}>()
const emit=defineEmits<{published:[]}>()
const data=ref<HistoryReport>(), job=ref<HistoryJob>({status:'idle'})
const loading=ref(false), pending=ref(false), error=ref(''), jobError=ref('')
const start=ref(''),end=ref(''),query=ref(''),category=ref(''),page=ref(1),expanded=ref('')
const dirty=computed(()=>data.value?.start!==start.value||data.value?.end!==end.value)
const running=computed(()=>job.value.status==='running'||job.value.status==='paused')
const blocked=computed(()=>props.recovery||!props.full||dirty.value||loading.value||pending.value||running.value||!!jobError.value||!!error.value)
const categories=[
  {name:'行情有缺口',match:(r:HistoryRow)=>r.missing>0},
  {name:'仅有单日行情',match:(r:HistoryRow)=>r.priced===1},
  {name:'停牌',match:(r:HistoryRow)=>r.suspended>0},
  {name:'无成交',match:(r:HistoryRow)=>r.untraded>0},
  {name:'未查到财报',match:(r:HistoryRow)=>!r.filings},
  {name:'未查到股本',match:(r:HistoryRow)=>!r.shares},
  {name:'派现金额待核',match:(r:HistoryRow)=>r.unverified>0},
  {name:'滚动股息率缺失',match:(r:HistoryRow)=>r.strict_yield==null},
  {name:'财报或股本有修订',match:(r:HistoryRow)=>r.filing_revisions+r.share_revisions>0},
  {name:'采集异常',match:(r:HistoryRow)=>!!r.fail_reason},
  {name:'已退市',match:(r:HistoryRow)=>!!r.delisted}
]
const rows=computed(()=>data.value?.rows||[])
const filtered=computed(()=>{
  const text=query.value.toLowerCase()
  const test=categories.find(c=>c.name===category.value)?.match
  return rows.value.filter(r=>(!test||test(r))&&(!text||r.code.includes(text)||r.name.toLowerCase().includes(text)))
})
const pages=computed(()=>Math.max(1,Math.ceil(filtered.value.length/12)))
const slice=computed(()=>filtered.value.slice((page.value-1)*12,page.value*12))
watch([query,category,data],()=>{page.value=1;expanded.value=''})
let seq=0,jobSeq=0,timer:number|undefined
async function inspect(from=start.value,to=end.value){
  const id=++seq
  error.value='';loading.value=true
  try{
    const next=await api<HistoryReport>('/history/coverage?'+params({start:from,end:to}))
    if(id!==seq)return
    data.value=next;start.value=next.start;end.value=next.end
  }catch(e){if(id===seq)error.value=errorText(e)}
  finally{if(id===seq)loading.value=false}
}
async function check(body?:object){
  if(body&&props.recovery)return
  const id=++jobSeq,wasRunning=running.value
  window.clearTimeout(timer)
  jobError.value='';pending.value=true
  try{
    const next=await (body?api<HistoryJob>('/history/jobs','POST',body):api<HistoryJob>('/history/jobs'))
    if(id!==jobSeq)return
    job.value=next
    if(!props.recovery&&next.status==='running')timer=window.setTimeout(()=>check(),3000)
    if((wasRunning||body)&&!running.value){
      if(next.status==='success'||next.status==='partial')emit('published')
      if(!dirty.value)void inspect()
    }
  }catch(e){if(id===jobSeq)jobError.value=errorText(e)}
  finally{if(id===jobSeq)pending.value=false}
}
function collect(codes:string[],gap?:DateGap){
  if(blocked.value||!data.value)return
  const {start,end}=gap||data.value
  if(codes.length!==1&&!window.confirm('补采 '+period(start,end)+' 的'+(codes.length?codes.length+' 家公司':'沪市全部 A 股')+'？任务将访问免费数据源，可中途暂停。'))return
  void check({action:'start',codes,start,end,release_id:data.value.release_id})
}
watch(()=>props.active,active=>{
  if(!active)return
  if(!data.value||!dirty.value)void inspect()
  if(!pending.value)void check()
},{immediate:true})
watch(()=>props.release,()=>{if(props.active&&!dirty.value)void inspect()})
onUnmounted(()=>{seq++;jobSeq++;window.clearTimeout(timer)})
</script>
<template>
  <section id="history-coverage" class="panel stack history" aria-label="历史数据与补采">
    <div class="edge">
      <div class="inline"><h2>历史数据与补采</h2><span class="tag">{{jobLabels[job.status]}}</span></div>
      <div class="inline">
        <button class="text" @click="check()" :disabled="pending"><Ico name="refresh"/>检查进度</button>
        <button v-if="running&&!job.publishing" @click="check({action:job.status==='paused'?'resume':'pause',id:job.id})" :disabled="recovery||pending">
          {{job.status==='paused'?'继续补采':'暂停补采'}}</button>
      </div>
    </div>
    <p v-if="jobError" class="notice" role="alert">{{jobError}} 请重新检查进度。</p>
    <div v-if="job.status!=='idle'" class="proof" role="status">
      <div class="edge"><strong>{{period(job.start,job.end)}} · {{job.codes?.length===1?job.codes[0]:job.codes?.length?job.codes.length+' 家':'沪市全部 A 股'}}</strong>
        <span>已处理 {{job.done??0}} / {{job.total??'—'}}　失败 {{job.failed??0}}</span>
      </div>
      <progress v-if="job.total" :max="job.total" :value="job.done||0" aria-label="历史补采进度"></progress>
      <p v-if="job.progress">{{job.progress}}</p>
      <p v-if="job.message" :class="{warn:job.status==='failed'||job.status==='partial'}">{{job.message}}</p>
      <small>任务 {{job.id}}　{{job.release_id?'关联版本 '+job.release_id:''}}</small>
    </div>
    <div class="edge">
      <form class="inline" @submit.prevent="inspect()">
        <label>起始日<input type="date" required v-model="start" :max="end||data?.as_of" :disabled="loading"></label>
        <label>截止日<input type="date" required v-model="end" :min="start" :max="data?.as_of" :disabled="loading"></label>
        <button class="primary" :disabled="loading">{{loading?'核对中…':'核对区间'}}</button>
        <button type="button" class="text" @click="inspect('','')" :disabled="loading">最近一年</button>
      </form>
      <button @click="collect([])" :disabled="blocked">全市场补采</button>
    </div>
    <p class="notice" role="alert" v-if="error">{{error}} <button class="text" @click="inspect()">重新核对</button></p>
    <p v-if="recovery" class="muted">隔离恢复期间仅可核对历史覆盖情况和导出复核清单，补采已停用。</p>
    <p v-else-if="!full" class="notice">历史补采需要沪市全市场批次。当前可查看已发布的覆盖情况。</p>
    <template v-if="data">
      <p v-if="dirty" class="notice">日期已修改，请先核对区间。下方仍显示上次结果。</p>
      <div class="proof">
        <div class="edge"><strong>{{period(data.start,data.end)}} · {{rows.length}} 家</strong>
          <small>最新版本 {{data.release_id}}　截至 {{data.as_of}}</small>
        </div>
        <div class="inline facts">
          <span>已核交易日 <b>{{data.days}}</b></span><span>已核名单 <b>{{data.roster_days}} 日</b></span>
          <span>行情有缺口 <b>{{rows.filter(r=>r.missing).length}} 家</b></span>
          <span>派现金额待核 <b>{{rows.reduce((n,r)=>n+r.unverified,0)}} 笔</b></span>
          <span>名单待核 <b>{{data.roster_gaps?.length||0}} 日</b></span>
        </div>
        <p>日历来源　{{data.calendar_source||'待核实'}}。仅按已确认的交易日核对行情，停牌单列。日历或名单未核实的日期不能推算全市场覆盖率。</p>
        <p>按区间补采日线、财报、股本和派息资料。派现金额按截止日可见的全部历史事件统计。导出清单可逐笔查看除息日、缺失字段、披露时间和原始来源。补采不调用 DeepSeek。</p>
      </div>
      <div class="edge">
        <div class="inline">
          <input type="search" v-model.trim="query" placeholder="输入股票代码或名称" aria-label="查找历史覆盖记录">
          <select v-model="category" aria-label="按缺口筛选"><option value="">全部记录</option>
            <option v-for="c in categories" :key="c.name" :value="c.name">{{c.name}} · {{rows.filter(c.match).length}}</option>
          </select>
        </div>
        <div class="inline">
          <button v-if="query||category" @click="collect(filtered.map(r=>r.code))" :disabled="blocked||!filtered.length">补采筛选的 {{filtered.length}} 家</button>
          <button @click="exportCoverage(data,filtered)" :disabled="dirty||loading||!filtered.length">导出复核清单（{{filtered.length}}）</button>
        </div>
      </div>
      <div v-if="filtered.length" class="table-wrap">
        <table><thead><tr><th>证券 / 查看依据</th><th>有价区间</th><th>有价日</th><th>停牌 / 无成交</th>
          <th>缺口日</th><th>财报</th><th>股本</th><th>派息笔数</th><th>总额待核</th><th>操作</th></tr></thead>
          <tbody v-for="r in slice" :key="r.code">
            <tr>
              <td><button class="text" :aria-expanded="expanded===r.code" @click="expanded=expanded===r.code?'':r.code">
                {{r.code}} {{r.name}} <Ico name="down"/></button><small class="warn" v-if="r.fail_reason">采集异常</small></td>
              <td>{{period(r.first,r.last)}}</td><td>{{r.priced}}</td><td>{{r.suspended}} / {{r.untraded}}</td>
              <td :class="{warn:r.missing}">{{r.missing}}</td><td>{{r.filings}}</td><td>{{r.shares}}</td><td>{{r.dividends}}</td>
              <td :class="{warn:r.unverified}">{{r.unverified}}</td>
              <td><button class="text" @click="collect([r.code])" :disabled="blocked" :aria-label="r.code+' 补采所选区间'">补采</button></td>
            </tr>
            <tr v-if="expanded===r.code"><td colspan="10" class="expanded">
              <div class="proof"><p>上市 {{r.listed||'待核'}}　退市 {{r.delisted||'未确认'}}　最早财报 {{r.first_filing||'—'}}　最早股本 {{r.first_share||'—'}}</p>
                <p v-if="r.absence_observed">首次观察到缺席 {{r.absence_observed}}，退市状态仍需核实。</p>
                <p>日历内应查 {{r.expected}} 日，有价 {{r.priced-r.outside_calendar}} 日。另有 {{r.outside_calendar}} 个有价日尚未核实交易日历。</p>
                <p>每股派息覆盖　{{period(r.dps_since,r.dps_until)}}　数据来源　{{r.source||'待核'}}</p>
                <p>截止日滚动股息率（A 股）　{{r.strict_yield==null?r.strict_reason||'待核':r.strict_yield.toFixed(4)+'%'}}　财报修订 {{r.filing_revisions}} 次　股本修订 {{r.share_revisions}} 次</p>
                <p v-if="r.fail_reason" class="warn">{{r.fail_reason}}</p>
                <div class="inline gaps" v-if="r.gaps.length">行情缺口
                  <button v-for="g in r.gaps" :key="g.start" :disabled="blocked" @click="collect([r.code],g)">补采 {{period(g.start,g.end)}}（{{g.count}} 日）</button>
                </div>
                <p v-else>已核交易日内未发现行情缺口。</p>
              </div>
            </td></tr>
          </tbody>
        </table>
      </div>
      <p v-else class="muted">没有找到符合条件的历史记录。</p>
      <div v-if="pages>1" class="edge">
        <small>共 {{filtered.length}} 家 · 每页 12 家</small>
        <div class="inline"><button :disabled="page===1" @click="page--">上一页</button>
          {{page}} / {{pages}}<button :disabled="page===pages" @click="page++">下一页</button></div>
      </div>
    </template>
  </section>
</template>
<style scoped>
.history{margin-top:18px;overflow-wrap:anywhere}
.history input,.history select{max-width:100%;width:auto}
.history label{min-width:0}
.history input[type=date]{width:100%}
progress{width:100%;accent-color:var(--sea)}
.facts{gap:4px 24px;font-size:14px;margin:10px 0}
.facts b{color:var(--sea)}
.expanded{white-space:normal}
.expanded .proof{max-width:min(100%,calc(100vw - 96px));position:sticky;left:0}
.gaps{max-height:210px;overflow:auto;margin-top:9px}
.gaps button{min-height:32px;font-size:12px}
.history td{padding-block:8px}
@media(max-width:600px){
  .history form{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));width:100%}
  .history input[type=date]{padding:6px 3px;font-size:13px}
}
</style>
