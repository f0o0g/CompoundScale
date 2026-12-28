<script setup lang="ts">
import {computed,ref,shallowRef,watch} from 'vue'
import {api,errorText,num,timestamp,type Job} from './api'
import TradingDayPicker from './TradingDayPicker.vue'
import {canExport,drillRestored,groups,matchesRequest,matchingRows,readCandidate,reportFile,rights,states,
  type Candidate,type Group,type Observation,type Row,type Trial} from './sourceTrial'

const props=defineProps<{job:Job}>()
const endpoint='/source-trial'
const opened=ref(false),loading=ref(false),running=ref(false),error=ref(''),observationError=ref('')
const context=ref<{release_id:string;dates:string[];cloud:boolean}>()
const observation=ref<Observation>(),candidate=shallowRef<Candidate>(),report=shallowRef<Trial>()
const arrivals={on_time:'按时',recovered:'已补上',missing:'未发布',unknown:'无依据'}
const day=ref(''),period=ref(''),sample=ref('20'),drill=ref<Group>('dividends')
const tabs={metrics:'可算指标',fields:'字段覆盖',rows:'逐项核对',drill:'回退演练'}
const tab=ref<keyof typeof tabs>('metrics')
const group=ref<Group|''>(''),field=ref(''),status=ref(''),query=ref(''),expanded=shallowRef<Row>()
const page=ref(1),pageSize=12
const busy=computed(()=>loading.value||running.value)
const stale=ref(false)
const exportable=computed(()=>!!report.value&&canExport(report.value,candidate.value))
const availableGroups=computed(()=>new Set(report.value?.rows.filter(r=>r.status==='same'||r.status==='added').map(r=>r.group)))
const history=computed(()=>{
  const h=report.value?.history
  return !h?[]:report.value?.provider?[h.base,h.candidate]:[h.base]
})
const fields=computed(()=>report.value?.summary.filter(s=>!group.value||s.group===group.value)||[])
const rows=computed(()=>matchingRows(report.value?.rows||[],group.value,field.value,status.value,query.value))
const pages=computed(()=>Math.max(1,Math.ceil(rows.value.length/pageSize)))
const visible=computed(()=>rows.value.slice((page.value-1)*pageSize,page.value*pageSize))
const amount=(n:number|null,unit:string)=>n==null?'待核':n+' '+unit
const value=(v:Row['base'])=>v==null?'—':typeof v==='boolean'?v?'是':'否':String(v)
const permission=(v:boolean|null)=>v==null?'待核':v?'允许':'不允许'
watch(()=>props.job.current_release_id,id=>{
  if(id&&context.value&&id!==context.value.release_id){stale.value=true;report.value=undefined}
})
watch([day,period,sample],()=>{report.value=undefined;error.value=''})
watch(drill,()=>{if(report.value?.drill)report.value={...report.value,drill:undefined}})
watch([group,field,status,query,report],()=>{page.value=1;expanded.value=undefined})
watch(page,()=>expanded.value=undefined)

let sequence=0
async function observe(){
  const id=++sequence
  observationError.value=''
  try{
    const data=await api<{observation:Observation}>('/jobs?page=1&page_size=1')
    if(id===sequence)observation.value=data.observation
  }catch(e){if(id===sequence)observationError.value=errorText(e)}
}
watch(()=>props.job.last_checked_at,()=>{if(opened.value)void observe()})
async function load(){
  if(busy.value)return
  const previousJob=props.job.current_release_id
  loading.value=true;error.value=''
  try{
    const next=await api<NonNullable<typeof context.value>>(endpoint)
    if(!next.release_id||!Array.isArray(next.dates)||typeof next.cloud!=='boolean')
      throw new Error('无法确认行情版本或部署环境，请重新读取。')
    if(context.value?.release_id!==next.release_id){
      report.value=undefined;day.value=next.dates.at(-1)||'';period.value=''
    }
    if(next.cloud&&candidate.value&&!candidate.value.terms.cloud){
      candidate.value=undefined;report.value=undefined;error.value='未确认云端授权，已移除候选。'
    }
    context.value=next
    const current=props.job.current_release_id
    stale.value=!!current&&current!==previousJob&&current!==next.release_id
    if(stale.value)report.value=undefined
  }catch(e){context.value=undefined;report.value=undefined;error.value=errorText(e)}
  finally{loading.value=false}
}
function toggle(){
  opened.value=!opened.value
  if(opened.value){
    void load()
    void observe()
  }
}
async function selectFile(event?:Event){
  candidate.value=undefined;report.value=undefined;error.value=''
  if(!event||!context.value)return
  const input=event.target as HTMLInputElement,file=input.files?.[0]
  input.value=''
  if(!file)return
  loading.value=true
  try{candidate.value=await readCandidate(file,context.value.cloud)}
  catch(e){error.value=errorText(e)}
  finally{loading.value=false}
}
async function run(rehearse=false){
  if(!context.value||!day.value||busy.value||stale.value)return
  error.value=''
  if(period.value&&(period.value>day.value||!/-(03-31|06-30|09-30|12-31)$/.test(period.value))){
    error.value='请选不晚于交易日的季度末日期，或清空以逐股采用最新可见报告期。';return
  }
  if(rehearse&&(!report.value?.provider||!candidate.value||!availableGroups.value.has(drill.value)||
    !window.confirm('确认在隔离副本中试用「'+groups[drill.value]+'」并模拟故障回退？正式来源、选股和提醒保持不变。')))return
  running.value=true
  if(!rehearse)report.value=undefined
  else if(report.value?.drill)report.value={...report.value,drill:undefined}
  try{
    const body={release_id:context.value.release_id,date:day.value,sample:sample.value,period:period.value,
      candidate:candidate.value,...(rehearse?{drill:drill.value,confirmed:true}:{})}
    const next=await api<Trial>(endpoint,'POST',body)
    if(stale.value)return
    if(!matchesRequest(next,body)||(rehearse&&report.value?.candidate_sha256!==next.candidate_sha256))
      throw new Error('返回的版本、样本或授权与本次选择不一致，请重新读取。')
    report.value=next
    if(!rehearse){
      tab.value='metrics';group.value='';field.value='';query.value='';status.value=''
      drill.value=availableGroups.value.has('dividends')?'dividends':availableGroups.value.values().next().value||'dividends'
    }
  }catch(e){error.value=errorText(e)+(report.value?' 下方仍为上次结果。':'')}
  finally{running.value=false}
}
function inspect(s:Trial['summary'][number]){
  group.value=s.group;field.value=s.field;status.value='';query.value='';tab.value='rows'
}
function download(filtered=false){
  const data=report.value
  if(!data||!exportable.value||busy.value||stale.value)return
  const selected=filtered?rows.value:data.rows
  if(!window.confirm('确认将 '+data.date+' 的'+(filtered?'筛选明细':'核对报告')+'保存至本机？包含 '+selected.length+
    ' 项字段值及出处，不含原件索引和附件。请遵守来源授权。'))return
  const content=reportFile(data,candidate.value,filtered?selected:undefined)
  const link=document.createElement('a')
  link.href=URL.createObjectURL(new Blob([content],{type:'application/json;charset=utf-8'}))
  link.download='CompoundScale-数据源'+(filtered?'明细':'评估')+'-'+data.date+'-'+data.sample+'.json'
  link.click()
  window.setTimeout(()=>URL.revokeObjectURL(link.href),1000)
}
</script>

<template>
  <section class="panel stack trial" aria-label="金融数据源评估">
    <div class="edge">
      <div class="inline"><h2>金融数据源评估</h2><span class="tag">试用预算 0 元 / 年</span></div>
      <button :aria-expanded="opened" @click="toggle">{{opened?'收起评估':'展开评估'}}<Ico name="down"/></button>
    </div>
    <div v-show="opened" class="stack">
      <p v-if="observationError" class="notice edge" role="alert">{{observationError}}<button @click="observe">重新读取观察记录</button></p>
      <details v-else-if="observation">
        <summary>免费源 · {{observation.scope==='sse_a'?'沪市全部 A 股':'试点样本'}} · 近 20 个交易日　{{observation.days?'按时发布 '+num(100*observation.on_time/observation.days,1)+'%（'+observation.on_time+' / '+observation.days+' 日）':'暂无监测依据'}}
          <span class="warn" v-if="observation.review">　已落后 {{observation.late}} 日，建议专项评估</span>
          <span v-if="!observation.complete">　观察期未满</span>
        </summary>
        <p>自 {{timestamp(observation.observed_from)}} 开始监测，按北京时间 20:00 核对。落后 {{observation.late}} 日，其中已补上 {{observation.recovered}} 日。{{observation.unknown}} 日缺监测依据，不计入分母。</p>
        <div class="table-wrap" v-if="observation.rows.length">
          <table><thead><tr><th>交易日</th><th>发布状态</th><th>首次发布</th><th>延迟</th><th>原因</th></tr></thead>
            <tbody><tr v-for="r in observation.rows" :key="r.date">
              <td>{{r.date}}</td><td>{{arrivals[r.status]}}</td><td>{{timestamp(r.arrived_at)}}</td>
              <td>{{amount(r.delay_seconds,'秒')}}</td><td>{{r.reason}}</td>
            </tr></tbody>
          </table>
        </div>
      </details>
      <div class="edge">
        <div><h3>同一收盘日核对</h3><small>截至北京时间 15:00　免费源版本 {{context?.release_id||'—'}}</small></div>
        <button class="text" :disabled="busy" @click="load();observe()"><Ico name="refresh"/>读取最新版本</button>
      </div>
      <p v-if="stale" role="alert" class="notice">行情版本已变。已清除旧报告，请读取最新版本后重新核对。</p>
      <template v-if="context">
        <form class="stack" @submit.prevent="run()">
          <div class="inline criteria">
            <TradingDayPicker v-model="day" :dates="context.dates" label="交易日" show-label :disabled="busy"/>
            <label>样本范围<select v-model="sample" :disabled="busy">
              <option value="20">首批 20 家</option><option value="100">扩至 100 家</option><option value="all">全部已收录证券</option>
            </select></label>
            <label>报告期末 · 留空取各股最新可见财报<input type="date" v-model="period" :max="day" :disabled="busy"></label>
          </div>
          <div class="proof">
            <p>可直接盘点免费源缺口。对照其他来源时，请先确认个人使用、留存{{context.cloud?'及云端运行':''}}授权，再选择 <code>collector.source_trial</code> 生成的候选 JSON（最多 10 MiB）。</p>
            <p>点击核对才将文件内全部候选记录及原件索引发至当前服务器。仅在隔离副本中计算，不发布数据，不调用外部接口。请勿包含密钥或私人资料。</p>
            <div class="inline upload">
              <input type="file" aria-label="选择候选 JSON" accept=".json,application/json" :disabled="busy" @change="selectFile">
              <template v-if="candidate">
                <b>{{candidate.provider}}</b><span>{{candidate.securities.length}} 家 · 采集于 {{timestamp(candidate.captured_at)}}</span>
                <button type="button" class="text" :disabled="busy" @click="selectFile()">移除候选</button>
              </template>
            </div>
            <p v-if="candidate">年费 {{amount(candidate.terms.annual_cny,'元')}}　导出 · {{permission(candidate.terms.export)}}　授权依据 · {{candidate.terms.reference}}</p>
          </div>
          <button class="primary" :disabled="busy||stale||!day">{{running?'核对中…':candidate?'核对新旧数据源':'盘点免费源缺口'}}<Ico name="arrow"/></button>
        </form>
      </template>
      <p v-if="loading" role="status" class="muted">正在读取…</p>
      <p v-if="error" role="alert" class="notice">{{error}}</p>
      <template v-if="report">
        <div class="edge report">
          <div>
            <h3>{{report.provider?'免费源与 '+report.provider:'免费源缺口'}} · {{report.count}} 家，其中在市 {{report.active}} 家</h3>
            <small>{{report.date}} 收盘　{{report.period||'逐股最新可见报告期'}}　版本 {{report.release_id}}</small>
          </div>
          <button v-if="exportable" @click="download()" :disabled="busy">导出核对报告</button>
          <small class="warn" v-else>候选源未明确授权导出</small>
        </div>
        <div class="proof" role="status">
          <p><b>{{report.decision}}</b></p>
          <p v-if="report.provider">候选文件声明 · 年费 {{amount(report.terms.annual_cny,'元')}}　限额 {{amount(report.terms.requests_per_minute,'次 / 分钟')}}　更新延迟 {{amount(report.terms.delay_minutes,'分钟')}}　节省人工 {{amount(report.terms.saved_minutes,'分钟')}}</p>
          <p class="inline" v-if="report.provider"><span v-for="(label,k) in rights" :key="k" :class="{warn:!report.terms[k]}">{{label}} · {{permission(report.terms[k])}}</span></p>
          <p v-if="report.provider">授权依据　{{report.terms.reference||'待核'}}</p>
          <p class="warn" v-for="(w,i) in report.warnings" :key="i">{{w}}</p>
        </div>
        <details v-if="report.history">
          <summary>历史名录与行情覆盖 · 截至 {{report.date}} 共 {{report.history.sessions}} 个交易日</summary>
          <p>逐日核对样本身份。名录完整的交易日才统计行情，每只在市股票每天计 1 股日。两侧名录覆盖不同时，缺失股日数不能直接比较。</p>
          <div class="table-wrap">
            <table><thead><tr><th>数据源</th><th>名录完整（日）</th><th>在市（股日）</th><th>有价</th><th>停牌</th><th>无成交</th><th>缺失</th></tr></thead>
              <tbody><tr v-for="(h,i) in history" :key="i">
                <td>{{i?'候选源':'免费源'}}</td><td>{{h.roster_days}} / {{report.history.sessions}}</td>
                <template v-if="h.roster_days"><td>{{h.member_sessions}}</td><td>{{h.priced}}</td><td>{{h.suspended}}</td>
                  <td>{{h.untraded}}</td><td :class="{warn:h.missing}">{{h.missing}}</td></template>
                <td v-else colspan="5" class="muted">无完整名录，无法核对</td>
              </tr></tbody>
            </table>
          </div>
        </details>
        <div class="toggle" role="group" aria-label="核对报告">
          <template v-for="(name,key) in tabs" :key="key">
            <button v-if="key!=='drill'||report.provider" :aria-pressed="tab===key" :disabled="busy" @click="tab=key">{{name}}</button>
          </template>
        </div>
        <template v-if="tab==='metrics'">
          <small>按交易日收盘时在市的股票计，A+H 指标单独计数。指定报告期会限定财报、经营字段及 PE、PB，股息率仍按收盘日向前滚动一年。{{report.provider?'候选字段新增不等于可算股票增加。':''}}</small>
          <div class="table-wrap">
            <table><thead><tr><th>指标</th><th>在市</th><th>免费源可算</th><th>资料缺失</th><th>不适用</th><template v-if="report.provider"><th>试补后可算</th><th>新增可算</th><th>失去可算</th></template></tr></thead>
              <tbody><tr v-for="m in report.metrics" :key="m.label"><td>{{m.label}}</td><td>{{m.total}}</td><td>{{m.base}}</td><td>{{m.missing}}</td><td>{{m.na}}</td>
                <template v-if="report.provider"><td>{{m.candidate}}</td><td class="emphasis">{{m.added}}</td><td :class="{warn:m.lost}">{{m.lost}}</td></template>
              </tr></tbody>
            </table>
            <p v-if="!report.metrics.length" class="muted">当日在市样本为空，暂无可计算的指标。</p>
            <small v-else>资料缺失和不适用均按免费源统计。亏损、利润为零时 PE 不适用，普通股净资产非正时 PB 不适用。</small>
          </div>
        </template>
        <template v-else-if="tab==='fields'||tab==='rows'">
          <div class="inline">
            <select v-model="group" aria-label="数据类别" @change="field=''"><option value="">全部类别</option>
              <option v-for="(label,g) in groups" :key="g" :value="g">{{label}}</option>
            </select>
            <small v-if="tab==='fields'">按原始字段项数汇总。点击字段查看逐项依据。</small>
            <template v-else>
              <select v-model="field" aria-label="原始字段"><option value="">全部字段</option>
                <option v-for="s in fields" :key="s.group+s.field" :value="s.field">{{s.label}}</option>
              </select>
              <select v-model="status" aria-label="核对状态"><option value="">全部状态</option>
                <template v-if="report.provider"><option v-for="(label,k) in states" :key="k" :value="k">{{label}}</option></template>
                <template v-else><option value="gap">免费源缺失</option><option value="missing">免费源已有</option></template>
              </select>
              <input type="search" v-model.trim="query" placeholder="代码、名称或事件" aria-label="查找核对记录">
              <button v-if="exportable" :disabled="busy||!rows.length" @click="download(true)">导出明细（{{rows.length}}）</button>
            </template>
          </div>
          <div class="table-wrap" v-if="tab==='fields'">
            <table><thead><tr><th>字段</th><th>总项数</th><th>免费覆盖</th><th>免费缺口</th><template v-if="report.provider"><th>候选覆盖</th><th>新增</th><th>冲突</th></template></tr></thead>
              <tbody><tr v-for="s in fields" :key="s.group+s.field">
                <td><button class="text" @click="inspect(s)">{{s.label}}<Ico name="next"/></button></td>
                <td>{{s.total}}</td><td>{{s.base}}</td><td>{{s.total-s.base}}</td>
                <template v-if="report.provider"><td>{{s.candidate}}</td><td class="emphasis">{{s.added}}</td><td :class="{warn:s.conflicts}">{{s.conflicts}}</td></template>
              </tr></tbody>
            </table>
            <p v-if="!fields.length" class="muted">这一类别暂无可核对字段。</p>
          </div>
          <template v-else-if="rows.length">
            <div class="table-wrap">
              <table><thead><tr><th>证券 / 查看依据</th><th>原始字段</th><th>期间或事件</th><th>免费源</th><th v-if="report.provider">候选源</th><th>结果</th></tr></thead>
                <tbody v-for="(r,i) in visible" :key="i">
                  <tr>
                    <td><button class="text" :aria-expanded="expanded===r" @click="expanded=expanded===r?undefined:r">{{r.code}} {{r.name}}<Ico name="down"/></button></td>
                    <td>{{r.label}} <small v-if="!r.free_unit&&!r.candidate_unit">{{r.unit}}</small></td><td>{{r.key||'待核'}}</td>
                    <td>{{value(r.base)}} <small>{{r.free_unit}}</small></td>
                    <td v-if="report.provider">{{value(r.candidate)}} <small>{{r.candidate_unit}}</small></td>
                    <td :class="{warn:r.status==='conflict'||r.status==='gap'}">{{report.provider?states[r.status]:r.base==null?'缺失':'已有'}}</td>
                  </tr>
                  <tr v-if="expanded===r"><td :colspan="report.provider?6:5" class="expanded">
                    <div class="proof"><p>{{groups[r.group]}} · {{r.reason}}</p>
                      <p>免费源　{{r.base_pub||'公开时间待核'}}　{{r.base_source||'出处待核'}}</p>
                      <p v-if="report.provider">候选源　{{r.candidate_pub||'公开时间待核'}}　{{r.candidate_source||'出处待核'}}</p>
                      <p v-if="r.raw_path&&candidate">候选原件 SHA-256　{{candidate.originals[r.raw_path]}}</p>
                    </div>
                  </td></tr>
                </tbody>
              </table>
            </div>
            <div class="edge"><small>共 {{rows.length}} 项</small>
              <div class="inline"><button :disabled="page===1" @click="page--">上一页</button>{{page}} / {{pages}}<button :disabled="page===pages" @click="page++">下一页</button></div>
            </div>
          </template>
          <p v-else class="muted">当前条件下没有匹配项。</p>
        </template>
        <template v-else>
          <p class="muted">仅在隔离副本中试用所选类别，核对故障后能否恢复原来源。正式行情、选股、提醒和私人资料保持不变。</p>
          <div v-if="availableGroups.size" class="inline">
            <select v-model="drill" :disabled="busy" aria-label="回退演练类别">
              <option v-for="(label,g) in groups" :key="g" :value="g" :disabled="!availableGroups.has(g)">{{label}}</option>
            </select>
            <button :disabled="busy||!availableGroups.has(drill)" @click="run(true)">{{running?'演练中…':'演练切换与回退'}}</button>
          </div>
          <p v-else class="muted">暂无可演练的无冲突候选字段。</p>
          <div v-if="report.drill?.group===drill" class="proof" role="status">
            <p><b>{{groups[report.drill.group]}} · 试用 {{report.drill.switched}} 项</b>　{{drillRestored(report)?'三次演练均已恢复原来源':'恢复待核'}}</p>
            <p v-if="report.drill.metrics?.length">单独试补本类后新增可算股票</p>
            <div class="inline"><span v-for="m in report.drill.metrics" :key="m.label">{{m.label}} {{m.added}} 家</span></div>
            <p v-for="f in report.drill.failures" :key="f.reason">{{f.reason}}　{{f.restored&&f.digest===report.drill.before.digest?'已恢复':'待核'}}　原来源仍缺 {{f.missing}} 项</p>
            <p>演练前版本 {{report.drill.before.release_id}}　原始字段摘要 {{report.drill.before.digest}}</p>
          </div>
        </template>
      </template>
    </div>
  </section>
</template>

<style scoped>
.trial{margin-bottom:17px;overflow-wrap:anywhere}
.trial .stack{gap:13px}
.trial h3{margin:0;font-size:15px}
.trial details p,.upload{margin:10px 0 0}
.trial details .table-wrap{margin-top:9px;max-height:240px}
.trial .table-wrap{max-height:510px}
.trial th{position:sticky;top:0;z-index:1}
.trial td{padding-block:7px}
.trial select{width:auto}
.trial button[aria-expanded=true] .ico{transform:rotate(180deg)}
.criteria{align-items:flex-end}
.criteria .trading-date{width:220px}
.report{padding-top:14px;border-top:1px solid var(--line)}
.toggle{max-width:420px;margin:0}
.expanded{white-space:normal}
.expanded .proof{max-width:min(100%,calc(100vw - 98px));position:sticky;left:0}
@media(max-width:560px){
  .criteria label,.criteria .trading-date,.criteria select,.trial input{width:100%}
  .toggle button{white-space:normal;padding-inline:1px}
}
</style>
