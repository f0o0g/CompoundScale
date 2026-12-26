<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num} from './api'
import {companyNames,routes,type IndustryVersion,type Fact} from './industry'
import {downloadNote} from './downloadNote'

const props=defineProps<{code:string;versions:IndustryVersion[];asOf:string;release?:string}>()
const emit=defineEmits<{restore:[version:IndustryVersion];refresh:[]}>()
const selected=ref(''),baseline=ref('')
const record=computed(()=>props.versions.find(v=>v.id===selected.value)??props.versions[0])
const years=computed(()=>[...new Set(props.versions.map(v=>v.year))].sort((a,b)=>b-a))
const revisions=computed(()=>props.versions.filter(v=>v.year===record.value?.year).sort((a,b)=>b.version-a.version))
const alternatives=computed(()=>revisions.value.filter(v=>v.id!==record.value?.id))
const compared=computed(()=>alternatives.value.find(v=>v.id===baseline.value)
  ??alternatives.value.find(v=>v.version<record.value.version)??alternatives.value[0])
const metrics=[
  {key:'revenue',title:'营业收入',digits:2},
  {key:'net_profit',title:'合并净利润',digits:2},
  {key:'profit',title:'归母净利润',digits:2},
  {key:'eps',title:'基本 EPS',digits:4}
] as const
const comparisonMetrics=[...metrics,{key:'dps',title:'预计股息',digits:4}] as const
type Metric=typeof metrics[number]['key']
type Stats={count:number;pct_count:number;high:number;low:number;bias:number|null;mae:number|null;mape:number|null}
const entries=[
  {key:'cause',title:'偏差原因',example:'区分量价、成本、税率和一次性因素，说明哪个假设偏离实际。'},
  {key:'lesson',title:'复盘教训',example:'哪些事实被忽略了？哪些推断需要调整？'},
  {key:'trigger',title:'下次验证条件',example:'下次披露时，哪些指标或阈值会推翻当前判断？'},
  {key:'source',title:'核对来源',example:'记录年报页码、公告日期或经营数据出处。'}
] as const
type Draft=Record<typeof entries[number]['key'],string>
type Note=Draft&{revision:number;saved_at:string;actual:Fact|null;as_of:string}
interface ArchiveData {
  as_of:string;release_id:string;reviews:Record<string,Note>
  stats:{ids:string[];metrics:Record<Metric,Stats>}
  fields:Record<string,{label:string;unit:string}>
}
const tabs={actual:'年报核验',compare:'版本比较',journal:'复盘结论',stats:'事前误差'}
const tab=ref<keyof typeof tabs>('actual')
const score=ref<Metric>('profit')
const data=ref<ArchiveData>(),loading=ref(false),saving=ref(false),error=ref(''),saveError=ref('')
const summary=computed(()=>data.value?.stats.metrics[score.value])
const samples=computed(()=>data.value?.stats.ids.flatMap(id=>props.versions.filter(v=>v.id===id))??[])
const note=computed(()=>data.value?.reviews[record.value?.id])
const changedActual=computed(()=>!!note.value&&metrics.some(m=>
  note.value?.actual?.[m.key]!==record.value?.actual?.[m.key]) || (!!note.value&&note.value.actual?.pub!==record.value?.actual?.pub))
function form(n?:Note):Draft{
  return {cause:n?.cause??'',lesson:n?.lesson??'',trigger:n?.trigger??'',source:n?.source??''}
}
const draft=ref(form())
const dirty=computed(()=>entries.some(f=>draft.value[f.key]!==(note.value?.[f.key]??'')))
const filled=computed(()=>entries.some(f=>draft.value[f.key].trim()))
function canLeave(){
  return !saving.value&&(!dirty.value||window.confirm('本版复盘结论尚未保存。确定放弃修改吗？'))
}
defineExpose({canLeave})
function refresh(){if(canLeave())emit('refresh')}
function selectVersion(id:string){
  if(id===record.value?.id||canLeave()){
    selected.value=id
    return true
  }
  return false
}
function changeVersion(e:Event,year=false){
  const el=e.target as HTMLSelectElement
  const id=year?props.versions.find(v=>v.year===Number(el.value))?.id:el.value
  if(!id||!selectVersion(id))el.value=year?String(record.value.year):record.value.id
}
watch(()=>record.value?.id,()=>{baseline.value='';saveError.value='';draft.value=form(note.value)})
let generation=0
watch([()=>props.code,()=>props.versions,()=>props.asOf,()=>props.release],async()=>{
  const id=++generation
  data.value=undefined;loading.value=false;error.value='';saveError.value='';draft.value=form()
  if(!props.asOf||!props.versions.length)return
  loading.value=true
  try{
    const next=await api<ArchiveData>('/industry/reviews?code='+props.code)
    if(id!==generation)return
    if((props.release&&props.release!==next.release_id)||next.as_of!==props.asOf||
        next.stats.ids.some(key=>!props.versions.some(v=>v.id===key)))throw new Error('年报或预测版本已更新，请刷新记录。')
    data.value=next;draft.value=form(note.value)
  }catch(e){if(id===generation)error.value=errorText(e)}
  finally{if(id===generation)loading.value=false}
},{immediate:true})
async function save(){
  const v=record.value,response=data.value
  if(!v||!response||!dirty.value||!filled.value||saving.value)return
  saving.value=true;saveError.value=''
  try{
    const updated=await api<Note>('/industry/reviews','POST',{
      code:props.code,version_id:v.id,revision:note.value?.revision??0,release_id:response.release_id,...draft.value
    })
    if(data.value===response){response.reviews[v.id]=updated;draft.value=form(updated)}
  }catch(e){saveError.value=errorText(e)}
  finally{saving.value=false}
}
function signed(n:number|null|undefined,digits=2,suffix=''){
  if(n==null||!Number.isFinite(n))return '—'
  const value=n!==0&&Math.abs(n)<0.5*10**(-digits)?n.toPrecision(3):num(n,digits)
  return (n>0?'+':'')+value+suffix
}
const safe=(url:string)=>/^https:\/\/\S+$/i.test(url)
const breakdown=computed(()=>{
  const r=record.value
  if(!r?.actual)return null
  const f=r.annual,a=r.actual
  if(a.revenue==null||a.profit==null||a.revenue<=0||f.revenue<=0)return null
  // Forecast minus actual. Value the sales gap first at the forecast margin.
  const fm=f.profit/f.revenue,am=a.profit/a.revenue
  return {
    revenue:(f.revenue-a.revenue)*fm,margin:a.revenue*(fm-am),
    total:f.profit-a.profit,forecastPct:100*fm,actualPct:100*am,
  }
})
const cashFields:Record<string,string>={da:'折旧与摊销',capex:'资本支出',wc:'营运资本增加',net_debt:'借款净流入',other:'其他现金调整'}
function route(v:IndustryVersion){return routes(v.code)[v.inputs.mode]}
function assumptions(v:IndustryVersion){
  const rows:Record<string,number>={...v.inputs,shock_a:v.shock_a,shock_b:v.shock_b}
  for(const [key,value] of Object.entries(v.cash_inputs??{}))rows['cash.'+key]=value
  return rows
}
function describe(key:string){
  if(key.startsWith('cash.'))return {label:'现金流 · '+cashFields[key.slice(5)],unit:'亿元'}
  if(key==='shock_a'||key==='shock_b')return {label:key==='shock_a'?'首项冲击幅度':'次项冲击幅度',unit:'%'}
  return data.value?.fields[key]??{label:key,unit:''}
}
const changes=computed(()=>{
  if(!record.value||!compared.value)return []
  const a=assumptions(compared.value),b=assumptions(record.value)
  return [...new Set([...Object.keys(a),...Object.keys(b)])].filter(key=>key!=='mode'&&a[key]!==b[key]).map(key=>({
    key,...describe(key),old:a[key]??'—',current:b[key]??'—',
    delta:a[key]==null||b[key]==null?'—':signed(b[key]-a[key],4)
  }))
})
function exportReview(){
  const r=record.value,base=compared.value,stats=data.value?.stats
  if(!r||!stats)return
  const lines=['# '+companyNames[props.code]+' · '+r.year+' 年预测复盘 V'+r.version,'',
    r.code+' · '+route(r)+' · '+r.period+' 累计 · 截止 '+r.date+' 收盘 · 保存于 '+r.saved_at,
    '预测编号 '+r.id+' · 公式 '+r.formula+' · 原始批次 '+r.release_id,
    '核验截至 '+props.asOf+' · 实绩批次 '+data.value?.release_id,
    r.retrospective?'后见复盘，未计入事前误差统计。':!r.actual?'尚无年报实绩。':
      stats.ids.includes(r.id)?'本版计入事前误差统计。':'本版未计入事前误差统计。',
    '预测依据　'+r.source,r.manual?'累计实绩含手工录入或调整。':'',
    r.run_id?'关联研究 '+r.run_id:'',r.actual?'年报采用日期 '+r.actual.pub+'　'+r.actual.source:'',
    '','## 年报核验','金额为亿元，每股指标为元。差额按预测减实绩计算。','',
    '| 指标 | 预测 | 实绩 | 差额 | 偏差率 |','| --- | ---: | ---: | ---: | ---: |',
    ...metrics.map(m=>'| '+[m.title,num(r.annual[m.key],m.digits),num(r.actual?.[m.key],m.digits),
      signed(r.errors?.[m.key]?.delta,m.digits),signed(r.errors?.[m.key]?.pct,2,'%')].join(' | ')+' |'),'']
  if(breakdown.value)lines.push('归母差额中，营收影响 '+signed(breakdown.value.revenue)+' 亿元，净利率影响 '+signed(breakdown.value.margin)+' 亿元。','')
  if(base){
    lines.push('## 对照 V'+base.version+' · '+route(base)+' · 截止 '+base.date,'',
      '| 全年指标 | 对照 | 本版 | 变动 |','| --- | ---: | ---: | ---: |',
      ...comparisonMetrics.map(m=>'| '+[m.title,num(base.annual[m.key],m.digits),num(r.annual[m.key],m.digits),
        signed(r.annual[m.key]-base.annual[m.key],m.digits)].join(' | ')+' |'),'',
      ...changes.value.map(c=>'- '+c.label+'（'+c.unit+'） '+c.old+' → '+c.current),'')
  }
  lines.push('## 个人复盘结论'+(dirty.value?'（含未保存修改）':''),'',
    ...entries.map(f=>'### '+f.title+'\n\n'+(draft.value[f.key]||'待补充')+'\n'),
    '## 事前误差统计','每财年取披露日前最后一个有效截止日的最高版本。同日保存或后见复盘不计入。实绩为零时不计百分比。','',
    '| 指标 | 样本数 | 平均差额 | 平均绝对差额 | 平均绝对偏差率 | 比率样本 |','| --- | ---: | ---: | ---: | ---: | ---: |')
  for(const m of metrics){
    const s=stats.metrics[m.key]
    lines.push('| '+[m.title,s.count,signed(s.bias,m.digits),num(s.mae,m.digits),
      s.mape==null?'—':num(s.mape)+'%',s.pct_count].join(' | ')+' |')
  }
  lines.push('',...samples.value.map(v=>'- '+v.year+' 年 V'+v.version+' · 截止 '+v.date+' · '+v.id))
  downloadNote(r.code+'-'+r.year+'-V'+r.version+'-预测复盘.md',lines)
}
</script>

<template>
  <section class="panel stack archive">
    <div class="edge">
      <div>
        <h2>预测复盘</h2>
        <small>年报实绩截至 {{asOf||'—'}} · 共 {{versions.length}} 个版本</small>
      </div>
      <div class="inline">
        <button v-if="record&&data" type="button" @click="exportReview">导出复盘 Markdown</button>
        <button type="button" class="text" :disabled="saving" @click="refresh"><Ico name="refresh"/>刷新记录</button>
      </div>
    </div>
    <p v-if="error" role="alert" class="notice">{{error}}</p>
    <p v-if="!record" class="empty">{{asOf?'还没有已保存的预测。核对并保存后，可在这里对照年报实绩。':'等待预测版本…'}}</p>
    <template v-else>
      <div class="edge">
        <div class="inline filters">
          <select aria-label="复盘财年" :value="record.year" :disabled="saving" @change="changeVersion($event,true)">
            <option v-for="y in years" :key="y" :value="y">{{y}} 财年</option>
          </select>
          <select aria-label="预测版本" :value="record.id" :disabled="saving" @change="changeVersion($event)">
            <option v-for="v in revisions" :key="v.id" :value="v.id">V{{v.version}} · 截止 {{v.date}}</option>
          </select>
        </div>
        <button type="button" :disabled="saving" @click="$emit('restore',record)">按原版本复算</button>
      </div>
      <div class="inline meta">
        <span class="tag">{{record.code}} · {{record.period}} 累计 · {{route(record)}}</span>
        <span v-if="record.manual" class="demo">实绩经手工录入或修改</span>
        <span v-if="record.retrospective" class="demo">后见复盘</span>
        <span v-else-if="data?.stats.ids.includes(record.id)" class="tag">计入事前统计</span>
        <small>保存于 {{record.saved_at}}</small>
      </div>
      <div class="toggle sections" role="group" aria-label="复盘视图">
        <button v-for="(name,key) in tabs" :key="key" type="button" :aria-pressed="tab===key"
          :disabled="!data&&key!=='actual'" @click="tab=key">{{name}}{{key==='journal'&&dirty?' *':''}}</button>
      </div>
      <p v-if="loading" role="status" class="muted">读取复盘记录…</p>
      <template v-if="tab==='actual'||!data">
        <p v-if="record.retrospective" class="notice">预测截止时已有年报数据，或保存时已到年报披露日。该记录仅供复盘，不计作事前预测。</p>
        <p v-else-if="!record.actual" class="proof">目前没有可核对的该财年年报。更新行情后刷新记录，即可检查是否已收录。</p>
        <div class="table-wrap">
          <table>
            <caption>金额为亿元，基本 EPS 为元 / 股</caption>
            <thead>
              <tr><th scope="col">全年指标</th><th scope="col">预测</th><th scope="col">实绩</th><th scope="col">差额</th><th scope="col">偏差率</th></tr>
            </thead>
            <tbody>
              <tr v-for="item in metrics" :key="item.key" :class="{focus:item.key==='profit'}">
                <th scope="row">{{item.title}}</th>
                <td>{{num(record.annual[item.key],item.digits)}}</td>
                <td>{{num(record.actual?.[item.key],item.digits)}}</td>
                <td>{{signed(record.errors?.[item.key]?.delta,item.digits)}}</td>
                <td>{{signed(record.errors?.[item.key]?.pct,2,'%')}}</td>
              </tr>
            </tbody>
          </table>
        </div>
        <small>差额为预测减实绩，正值表示高估。偏差率按差额除以实绩绝对值计算，实绩为零时留空。预估每股股息 {{num(record.annual.dps,4)}} 元，未纳入误差统计。</small>
        <div v-if="breakdown" class="proof stack">
          <b>归母净利润差额拆解 · 亿元</b>
          <div class="factors">
            <div><small>营收影响</small><strong>{{signed(breakdown.revenue)}}</strong></div>
            <div><small>净利率影响</small><strong>{{signed(breakdown.margin)}}</strong></div>
            <div><small>合计差额</small><strong>{{signed(breakdown.total)}}</strong></div>
          </div>
          <p>归母净利率预测为 {{num(breakdown.forecastPct)}}%，实际为 {{num(breakdown.actualPct)}}%。先以预测净利率乘营收差额，再以实际营收乘净利率差额。两项合计等于归母净利润差额，显示值可能有舍入差异。</p>
        </div>
        <small v-else-if="record.actual">缺少归母净利润或营收非正，无法拆解差额。</small>
        <div v-if="record.actual" class="inline meta">
          <small v-if="record.first_pub&&record.first_pub!==record.actual.pub">首次收录的年报披露日 {{record.first_pub}}</small>
          <small>{{record.year}} 年报数据采用日期 {{record.actual.pub}}</small>
          <a v-if="safe(record.actual.source)" :href="record.actual.source" target="_blank" rel="noopener noreferrer">核对年报来源 ↗</a>
        </div>
        <details>
          <summary>预测依据与数据版本</summary>
          <p v-if="record.cash">预计股权自由现金流 {{num(record.cash.fcfe)}} 亿元，分红后余缺 {{num(record.cash.surplus)}} 亿元。</p>
          <p class="source">{{record.source}}</p>
          <p v-if="record.reference">累计报告数据采用日期 {{record.reference.pub}}　
            <a v-if="safe(record.reference.source)" :href="record.reference.source" target="_blank" rel="noopener noreferrer">核对累计报告 ↗</a>
          </p>
          <p v-if="record.run_id">关联研究 {{record.run_id}}</p>
          <small>预测数据版本 {{record.release_id}} · 计算公式 {{record.formula}}</small>
        </details>
      </template>
      <template v-else-if="tab==='compare'">
        <p v-if="!compared" class="proof">本财年只有一个版本。修改预测并保存为新版本后，可对照输入和结果。</p>
        <template v-else>
          <div class="edge">
            <label class="inline">对照版本
              <select aria-label="对照版本" :value="compared.id" @change="baseline=($event.target as HTMLSelectElement).value">
                <option v-for="v in alternatives" :key="v.id" :value="v.id">V{{v.version}} · 截止 {{v.date}}</option>
              </select>
            </label>
            <small>变动 = 本版 V{{record.version}} − 对照 V{{compared.version}}</small>
          </div>
          <p :class="compared.period!==record.period||route(compared)!==route(record)?'notice':'proof'">
            从 {{compared.period}} 累计 · {{route(compared)}} 到 {{record.period}} 累计 · {{route(record)}}。
            <template v-if="compared.period!==record.period">两版覆盖的剩余期间不同，请先核对累计实绩。</template>
            <template v-if="route(compared)!==route(record)">预测路径发生变化，专属输入只在对应版本列出。</template>
            <template v-if="compared.retrospective">对照版本为后见复盘。</template>
          </p>
          <div class="table-wrap">
            <table>
              <caption>全年结果 · 亿元，每股指标为元</caption>
              <thead><tr><th>指标</th><th>对照 V{{compared.version}}</th><th>本版 V{{record.version}}</th><th>变动</th></tr></thead>
              <tbody>
                <tr v-for="m in comparisonMetrics" :key="m.key" :class="{focus:m.key==='profit'}">
                  <th scope="row">{{m.title}}</th><td>{{num(compared.annual[m.key],m.digits)}}</td>
                  <td>{{num(record.annual[m.key],m.digits)}}</td><td>{{signed(record.annual[m.key]-compared.annual[m.key],m.digits)}}</td>
                </tr>
                <tr v-if="record.cash||compared.cash">
                  <th scope="row">股权自由现金流</th><td>{{num(compared.cash?.fcfe)}}</td><td>{{num(record.cash?.fcfe)}}</td>
                  <td>{{record.cash&&compared.cash?signed(record.cash.fcfe-compared.cash.fcfe):'—'}}</td>
                </tr>
              </tbody>
            </table>
          </div>
          <div v-if="changes.length" class="table-wrap">
            <table>
              <caption>{{changes.length}} 项输入发生变化 · 百分比输入的差额为百分点</caption>
              <thead><tr><th>参数</th><th>对照 V{{compared.version}}</th><th>本版 V{{record.version}}</th><th>变动</th></tr></thead>
              <tbody>
                <tr v-for="c in changes" :key="c.key">
                  <th scope="row">{{c.label}} <small>{{c.unit}}</small></th>
                  <td>{{c.old}}</td><td>{{c.current}}</td><td>{{c.delta}}</td>
                </tr>
              </tbody>
            </table>
          </div>
          <p v-else class="muted">两版的数值输入一致。</p>
          <div class="cols">
            <div v-for="v in [compared,record]" :key="v.id" class="proof">
              <b>V{{v.version}} 依据</b>
              <p class="source">{{v.source}}</p>
              <small>计算公式 {{v.formula}} · {{v.release_id}}</small>
            </div>
          </div>
        </template>
      </template>
      <template v-else-if="tab==='journal'">
        <div class="edge">
          <b>{{record.year}} 年 · V{{record.version}} 个人复盘</b>
          <small v-if="dirty" class="warn">修改未保存</small>
          <small v-else-if="note" role="status">已保存 · 第 {{note.revision}} 次 · {{note.saved_at}}</small>
          <small v-else>仅本人可见</small>
        </div>
        <p v-if="changedActual&&note" class="notice">自上次复盘后，年报数据已更新，请重新核对结论。上次核验截至 {{note.as_of}}，归母净利润 {{num(note.actual?.profit)}} 亿元。</p>
        <p class="proof">
          全年归母净利预测 {{num(record.annual.profit)}} 亿元。
          <template v-if="record.actual?.profit!=null">实绩 {{num(record.actual.profit)}} 亿元，差额 {{signed(record.errors?.profit.delta)}} 亿元。</template>
          <template v-else>年报实绩暂缺，可先记录要验证的假设。</template>
        </p>
        <div class="cols">
          <label v-for="f in entries" :key="f.key">{{f.title}}
            <textarea v-model="draft[f.key]" :disabled="saving" rows="4" maxlength="1500" :placeholder="f.example"></textarea>
          </label>
        </div>
        <p v-if="saveError" role="alert" class="notice">{{saveError}}</p>
        <div class="edge">
          <small>至少填写一项。保存到当前预测版本下，不改动原预测或发送给模型。</small>
          <button type="button" class="primary" :disabled="saving||!dirty||!filled" @click="save">{{saving?'保存中…':'保存复盘结论'}}</button>
        </div>
      </template>
      <template v-else-if="summary">
        <div class="edge">
          <b>{{companyNames[code]}} · 事前误差统计</b>
          <select aria-label="误差指标" v-model="score">
            <option v-for="m in metrics" :value="m.key" :key="m.key">{{m.title}}</option>
          </select>
        </div>
        <p class="muted">每财年只取截止日最晚的事前预测。截止日相同时取较高版本。预测截止或保存已到首次收录的年报披露日、年报未收录或本指标实绩缺失时不计入。</p>
        <div class="proof stack">
          <div class="edge">
            <b>{{summary.count}} 个财年样本</b><small>高估 {{summary.high}} 次 · 低估 {{summary.low}} 次 · 持平 {{summary.count-summary.high-summary.low}} 次</small>
          </div>
          <div class="factors">
            <div><small>平均差额</small><strong>{{signed(summary.bias,score==='eps'?4:2)}}</strong></div>
            <div><small>平均绝对差额</small><strong>{{num(summary.mae,score==='eps'?4:2)}}</strong></div>
            <div><small>平均绝对偏差率</small><strong>{{summary.mape==null?'—':num(summary.mape)+'%'}}</strong></div>
          </div>
          <small>差额单位为{{score==='eps'?'元 / 股':'亿元'}}。偏差率仅取实绩非零的 {{summary.pct_count}} 个样本。证据以已收录披露日为限，手工填入资料仍需自行核对。</small>
        </div>
        <p v-if="!summary.count" class="muted">暂无可统计的事前预测与年报配对。可以继续保存预测，待年报收录后再核验。</p>
        <div v-else class="table-wrap">
          <table>
            <caption>点击财年版本，查看该次预测依据与年报核验。</caption>
            <thead><tr><th>财年版本</th><th>截止日</th><th>预测</th><th>实绩</th><th>差额</th><th>偏差率</th></tr></thead>
            <tbody>
              <tr v-for="v in samples.filter(row=>row.errors?.[score].delta!=null)" :key="v.id" :class="{focus:record.id===v.id}">
                <th scope="row"><button type="button" :disabled="saving" @click="selectVersion(v.id)&&(tab='actual')">{{v.year}} V{{v.version}}</button></th>
                <td>{{v.date}}</td><td>{{num(v.annual[score],score==='eps'?4:2)}}</td><td>{{num(v.actual?.[score],score==='eps'?4:2)}}</td>
                <td>{{signed(v.errors?.[score].delta,score==='eps'?4:2)}}</td><td>{{signed(v.errors?.[score].pct,2,'%')}}</td>
              </tr>
            </tbody>
          </table>
        </div>
      </template>
    </template>
  </section>
</template>
<style scoped>
.sections{margin:0;display:grid;grid-template-columns:repeat(4,minmax(0,1fr))}
.sections button{white-space:normal}
.archive{gap:14px;overflow-wrap:anywhere}
.meta,.filters{gap:8px}
.meta{font-size:13px}
.table-wrap{max-width:100%}
caption{text-align:left;padding-bottom:8px;font-size:12px;color:var(--muted)}
th,td{padding:10px}
tbody th{background:white}
.focus th,.focus td{background:var(--light);font-weight:650;color:var(--sea)}
.proof.stack{gap:10px}
.factors{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:8px}
.factors strong{display:block;color:var(--sea);font-size:20px}
details p,details small{display:block;margin-top:9px}
.source{white-space:pre-wrap}
@media(max-width:650px){
  .filters{display:grid;grid-template-columns:auto 1fr;width:100%}
  .sections button{font-size:12px}
  .filters select{padding-inline:6px;font-size:13px}
  .factors strong{font-size:16px}
  th,td{font-size:12px;padding:8px 6px}
  th small{display:block}
  th:first-child{position:sticky;left:0}
}
</style>
