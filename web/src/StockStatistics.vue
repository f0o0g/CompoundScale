<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,params,timestamp,type Stock} from './api'
import type {DocumentInfo} from './lens'
import StockPicker from './StockPicker.vue'
import TradingDayPicker from './TradingDayPicker.vue'

const props=defineProps<{active:boolean;docs:DocumentInfo[];stocks:Stock[];code:string;date:string;release:string}>()
const emit=defineEmits<{uploaded:[doc:DocumentInfo]}>()
const sources={report:'财报原文',project:'研究项目',export:'项目导出文件',tushare:'Tushare Pro'}
type Source=keyof typeof sources
interface Project{id:string;run:string;title:string;time:string;cutoff:string;period:string;mode:string}
interface Candidate{field:string;value:number;location:string;excerpt:string;edited?:boolean}
interface Info{id:string;code:string;name:string;date:string;period:string;source:Source;label:string;release_id:string;kind:string;mode?:string;source_id?:string;run?:string;cutoff?:string}
interface Draft extends Info{items:Candidate[];warnings:string[];matched:number}
interface Saved extends Info{values:Record<string,number>;metrics:Record<string,number>;evidence:Record<string,Candidate>;saved_at:string;note:string}
interface Stats{projects:Project[];draft?:Draft;records:Saved[];tushare:boolean;dates:string[];release_id:string}
const fields:Record<string,string>={revenue:'营业收入',parent:'归母净利润',total:'合并净利润',equity:'归母净资产',assets:'总资产',liabilities:'总负债',cashflow:'经营现金流净额',shares:'总股本',price:'A 股收盘价',dps:'每股现金股息'}
const metrics:Record<string,string>={pe:'市盈率',pb:'市净率',yield:'每股股息率',cap:'A 股价折算总市值',eps:'每股归母利润',bps:'每股归母净资产',margin:'销售净利率',debt:'资产负债率',conversion:'净现比'}
const periodEnds=['-03-31','-06-30','-09-30','-12-31']
const symbol=ref(''),date=ref(''),year=ref(0),quarter=ref('-12-31'),source=ref<Source>('report'),unit=ref('元')
const requestedRelease=ref(props.release)
const calendar=ref<Pick<Stats,'dates'|'release_id'>>()
const dates=computed(()=>calendar.value?.dates||[])
const period=computed(()=>year.value+quarter.value)
const doc=ref(''),project=ref(''),tushare=ref(false),busy=ref(false),error=ref(''),notice=ref('')
const projects=ref<Project[]>([]),records=ref<Saved[]>([]),draft=ref<Draft>(),selected=ref(''),confirm=ref(false),note=ref('')
const chosen=computed(()=>records.value.find(r=>r.id===selected.value)||records.value[0])
const available=computed(()=>props.docs.filter(d=>d.status==='ready'))
const inputs=ref<Record<string,{index?:number;value:string|number}>>({})
const options=computed(()=>{
 const out:Record<string,number[]>={}
 for(const k in fields)out[k]=[]
 draft.value?.items.forEach((c,i)=>out[c.field]?.push(i))
 return out
})
const filled=computed(()=>Object.entries(inputs.value).filter(([,item])=>item.value!==''&&Number.isFinite(Number(item.value))))
const usable=computed(()=>source.value==='project'?!!project.value:source.value==='tushare'?tushare.value:!!doc.value)
function selectStock(code:string,day:string,release:string){
 if(busy.value)return false
 requestedRelease.value=release
 symbol.value=code;date.value=day;year.value=Number(day.slice(0,4))-1
 return true
}
defineExpose({selectStock})
const label=(info:Info)=>info.mode==='mock'?'模拟演练':info.kind==='estimate'?'研究估算':'财报核对'
const units=(k:string)=>k==='shares'?'亿股':['price','dps','eps','bps'].includes(k)?'元/股':['margin','debt','conversion','yield'].includes(k)?'%':['pe','pb'].includes(k)?'倍':'亿元'
const metricText=(row:Saved,k:string)=>row.metrics[k]==null?'—':num(row.metrics[k],['eps','bps'].includes(k)?4:2)+' '+units(k)
function setPeriod(p:string){
 year.value=Number(p.slice(0,4));quarter.value=p.slice(4)
}
function setDocument(){
 const name=props.docs.find(d=>d.id===doc.value)?.filename||''
 const y=name.match(/20\d\d/)?.[0]
 if(y)year.value=Number(y)
 if(/三季|Q3/i.test(name))quarter.value='-09-30'
 else if(/半年|中报|Q2/i.test(name))quarter.value='-06-30'
 else if(/一季|Q1/i.test(name))quarter.value='-03-31'
 else if(/年报|年度|Q4/i.test(name))quarter.value='-12-31'
}
function choose(key:string,i?:number){
 const value=i==null?'':draft.value!.items[i].value
 inputs.value[key]={index:i,value}
}
function receive(next?:Draft){
 draft.value=next
 confirm.value=false;note.value='';inputs.value={}
 if(!next)return
 for(const k in fields){
   const ids=options.value[k]
   const auto=ids.every(i=>next.items[i].value===next.items[ids[0]].value)
   choose(k,auto?ids[0]:undefined)
 }
}
watch([inputs,note],()=>confirm.value=false,{deep:true})
watch(source,()=>{doc.value='';project.value='';error.value='';notice.value='';unit.value=source.value==='report'?'元':'亿元'})
watch(project,()=>{const p=projects.value.find(p=>p.id===project.value);if(p)setPeriod(p.period)})
let request=0
async function load(){
 const seq=++request
 calendar.value=undefined
 if(!symbol.value)return
 try{
   const data=await api<Stats>('/research/statistics?'+params({code:symbol.value,release_id:requestedRelease.value}))
   if(seq!==request)return
   calendar.value={dates:data.dates,release_id:data.release_id}
   if(!date.value&&data.dates.length){
     date.value=data.dates[data.dates.length-1]
     year.value=Number(date.value.slice(0,4))-1
   }
   projects.value=data.projects.reverse();records.value=data.records.reverse();tushare.value=data.tushare
   if(data.draft?.id!==draft.value?.id)receive(data.draft)
 }catch(e){if(seq===request)error.value=errorText(e)}
}
watch([()=>props.active,()=>props.code],([active,code])=>{
 if(!active||symbol.value)return
 requestedRelease.value=props.release
 date.value=props.date
 year.value=Number(date.value.slice(0,4)||new Date().getFullYear())-1
 symbol.value=code||props.stocks[0]?.code||''
},{immediate:true})
watch([symbol,requestedRelease,()=>props.active],([code,,active],[previous])=>{
 if(code!==previous){
  receive();records.value=[];projects.value=[];project.value='';selected.value='';doc.value='';notice.value=''
 }
 if(active&&code){error.value='';void load()}
},{immediate:true})
async function act(fn:()=>Promise<void>){
 if(busy.value)return
 busy.value=true;error.value='';notice.value=''
 try{await fn()}catch(e){error.value=errorText(e)}finally{busy.value=false}
}
function upload(event:Event){
 const input=event.target as HTMLInputElement,file=input.files?.[0];input.value=''
 if(!file)return
 void act(async()=>{
   const body=new FormData();body.append('file',file)
   const result=await api<DocumentInfo>('/documents','POST',body)
   emit('uploaded',result)
   doc.value=''
   if(result.status!=='ready')throw new Error(result.warning||'文件内没有可读取的文字')
   doc.value=result.id
   await Promise.resolve()
   setDocument()
   notice.value=result.warning||'已保存到个人资料库，请核对报告期。'
 })
}
const post=<T,>(action:string,body:object)=>api<T>('/research/statistics','POST',{code:symbol.value,action,...body})
function extract(){
 if(!calendar.value||!dates.value.includes(date.value))return
 const release_id=calendar.value.release_id
 if(draft.value&&!window.confirm('将用本次提取替换当前股票的待核对草稿，继续吗？'))return
 void act(async()=>{
  ++request
  const next=await post<Draft>('extract',{date:date.value,release_id,period:period.value,source:source.value,unit:unit.value,
    id:source.value==='project'?project.value:doc.value})
  receive(next)
 })
}
function save(){
 if(!confirm.value||!draft.value||!filled.value.length)return
 void act(async()=>{
   const data=await post<Saved>('save',{id:draft.value!.id,inputs:Object.fromEntries(filled.value),note:note.value,confirmed:true})
   records.value.unshift(data);selected.value=data.id;receive()
   notice.value='已保存本次核对结果，可在下方查看指标和逐项来源。'
 })
}
function remove(action:'delete'|'discard',id:string){
 if(!window.confirm(action==='delete'?'删除这一条个股统计记录？原资料和其他版本会保留。':'丢弃当前提取草稿和未保存的修改？'))return
 void act(async()=>{
   await post(action,{id})
   if(action==='discard')receive()
   else records.value=records.value.filter(r=>r.id!==id)
 })
}
</script>
<template>
<fieldset class="stats stack" :disabled="busy">
 <section class="panel stack">
   <div class="edge"><h2>读取个股数据</h2><small>核对后用于个人统计，保留原始行情与历史筛选口径。</small></div>
   <form class="stack" @submit.prevent="extract">
    <div class="pick">
      <div class="security"><span class="label">股票</span><StockPicker v-model="symbol" :stocks="stocks" label="统计股票" :disabled="busy"/></div>
      <TradingDayPicker v-model="date" label="收盘日" show-label :dates="dates" :disabled="busy||!dates.length"/>
      <label>报告年度<input type="number" v-model.number="year" min="1990" max="2100" required></label>
      <label>报告期<select v-model="quarter"><option v-for="(end,i) in periodEnds" :key="end" :value="end">{{['一季报','半年报','三季报','年报'][i]}}</option></select></label>
    </div>
    <p v-if="calendar&&!dates.includes(date)" class="notice">{{dates.length?'该股在所选日期没有行情，请重新选择收盘日。':'本版行情中没有该股可选的交易日。'}}</p>
    <div class="source">
      <label>数据来源<select v-model="source"><option v-for="(title,key) in sources" :key="key" :value="key">{{title}}</option></select></label>
      <template v-if="source==='report'||source==='export'">
        <label>个人资料库<select v-model="doc" @change="setDocument">
          <option value="">选择已有资料或上传文件</option>
          <option v-for="d in available" :key="d.id" :value="d.id">{{d.filename}} · v{{d.version}}</option>
        </select></label>
        <label>未标注金额单位<select v-model="unit"><option v-for="u in ['元','千元','万元','百万元','亿元']" :key="u">{{u}}</option></select></label>
        <label class="upload">上传{{source==='report'?'财报':'导出文件'}}<input type="file" accept=".pdf,.txt,.md,.csv,.xlsx,.json" @change="upload"></label>
      </template>
      <label v-else-if="source==='project'" class="project">指定项目与生成记录
        <select v-model="project"><option value="">{{projects.length?'请选择一次生成记录':'本股暂无生成记录'}}</option>
         <option v-for="p in projects" :key="p.id" :value="p.id">{{p.mode==='live'?'DeepSeek':'模拟'}} · {{p.title}} · {{timestamp(p.time)}} · {{p.run.slice(-6)}} / {{p.id.slice(-5)}}</option>
        </select>
      </label>
      <p v-else class="project muted">{{tushare?'将向 Tushare 查询该股日线、利润表、资产负债表和现金流量表，仅发送代码、日期和取数字段。':'请先到「设置与任务」保存 Token 并启用手动查询。'}}</p>
    </div>
    <div class="edge">
      <p v-if="source==='report'" class="muted">支持文字版 PDF、XLSX、CSV、TXT、Markdown 和 JSON。优先采用原文标明的单位。</p>
      <p v-else-if="source==='export'" class="muted">选择指定外部项目里的 DeepSeek 结果文件。仅解析所选文件，不读取项目目录中的其他内容。</p>
      <p v-else-if="source==='project'" class="muted">读取已生成的正文、引文和相同报告期的假设。切到年报可读取该次研究的全年测算。</p>
      <small v-else>仅取收盘日前已披露的财报，权限不足时保留其他可读字段。</small>
      <button class="primary" :disabled="!usable||!symbol||!dates.includes(date)||busy">{{busy?'正在处理…':source==='tushare'?'查询并核对':'提取并核对'}} <Ico name="arrow"/></button>
    </div>
   </form>
   <p v-if="error" class="notice" role="alert">{{error}} <button v-if="!calendar" type="button" @click="error='';load()">重新读取</button></p>
   <p v-if="notice" class="proof" role="status">{{notice}}</p>
 </section>
 <form v-if="draft" class="panel stack" @submit.prevent="save">
   <div class="edge"><h2>核对字段 · {{draft.name}}　{{draft.period}}</h2><span class="tag">{{label(draft)}} · 提取 {{draft.matched}} 项</span></div>
   <p class="muted">{{draft.label}}　行情日 {{draft.date}}　版本 {{draft.release_id}}　{{draft.cutoff?'项目截止 '+draft.cutoff:''}}</p>
   <p v-if="calendar&&(draft.date!==date||draft.release_id!==calendar.release_id)" class="notice">草稿的交易日或行情版本与当前选择不同。要按当前选择核对，请重新提取。</p>
   <div class="notice" v-if="draft.warnings.length"><p v-for="w in draft.warnings" :key="w">{{w}}</p></div>
   <div class="review">
    <div v-for="(title,k) in fields" :key="k" class="fact">
      <label>{{title}} <small>{{units(k)}}</small><input type="number" step="any" :aria-label="title" v-model.number="inputs[k].value" placeholder="缺失，留空跳过"></label>
      <div>
        <select v-if="options[k].length>1" :value="inputs[k].index??''" :aria-label="title+'来源'"
         @change="choose(k,($event.target as HTMLSelectElement).value===''?undefined:Number(($event.target as HTMLSelectElement).value))">
          <option value="">多个来源，选择一项或手填</option>
          <option v-for="idx in options[k]" :key="idx" :value="idx">{{draft.items[idx].location}} · {{draft.items[idx].value}} {{units(k)}}</option>
        </select>
        <template v-for="idx in options[k]" :key="idx">
         <template v-if="inputs[k].index===idx"><small>{{draft.items[idx].location}}</small>
           <p class="excerpt">{{draft.items[idx].excerpt}}</p></template>
        </template>
        <small v-if="!options[k].length">可按原文补录。留空不会按零计算。</small>
      </div>
    </div>
   </div>
   <label>核对说明<textarea v-model="note" rows="2" maxlength="2000" placeholder="记录调整理由、公告日期或尚未核实的假设"></textarea></label>
   <label class="check"><input type="checkbox" v-model="confirm" required>已核对 {{draft.code}} 的报告期、单位、股本及各项来源</label>
   <div class="edge"><button type="button" class="text warn" @click="remove('discard',draft.id)">丢弃草稿</button>
     <button class="primary" :disabled="!confirm||!filled.length">保存并计算 {{filled.length}} 项数据</button></div>
 </form>
 <section class="panel stack">
   <div class="edge"><h2>统计记录 <small>{{records.length}} 份</small></h2>
    <select v-if="chosen" v-model="selected" aria-label="切换统计记录">
     <option v-if="!selected||!records.some(r=>r.id===selected)" value="">最新记录</option>
     <option v-for="r in records" :key="r.id" :value="r.id">{{r.period}} · {{label(r)}} · {{timestamp(r.saved_at)}}</option>
    </select>
   </div>
   <template v-if="chosen">
    <div class="edge"><p><b>{{chosen.name}} · {{chosen.period}}</b>　<span class="tag">{{label(chosen)}}</span></p><small>{{chosen.label}}　行情日 {{chosen.date}}</small></div>
    <div class="results">
     <div v-for="(title,k) in metrics" :key="k"><small>{{title}}</small><strong>{{metricText(chosen,k)}}</strong></div>
    </div>
    <p class="muted">市值按 A 股收盘价乘总股本估算。每股值按所选总股本折算。仅全年计算市盈率和股息率，缺项或分母非正时显示 —。含优先股、永续债的公司须复核普通股口径。</p>
    <details><summary>查看输入与逐项出处</summary>
      <p class="muted">行情版本 {{chosen.release_id}}　{{chosen.run?'项目 '+chosen.run:''}}　{{chosen.source_id?'来源 '+chosen.source_id:''}}</p>
      <div v-for="(n,k) in chosen.values" :key="k" class="trace">
       <strong>{{fields[k]}}　{{n}} {{units(k)}}</strong>
       <span>{{chosen.evidence[k].location}} {{chosen.evidence[k].edited?'· 人工填写或修正':''}}</span>
       <p>{{chosen.evidence[k].excerpt}}</p>
      </div>
      <p v-if="chosen.note">{{chosen.note}}</p>
    </details>
    <button type="button" class="text warn" @click="remove('delete',chosen.id)">删除这份统计</button>
   </template>
   <p v-else class="muted">选择一份财报或项目结果，核对后可在这里查看估值、盈利能力和现金流指标。</p>
 </section>
</fieldset>
</template>
<style scoped>
.pick,.source,.results,.review{display:grid;gap:16px;grid-template-columns:1.6fr 1fr .8fr .8fr;align-items:end}
.security>:last-child{display:block;width:100%;margin-top:6px}
.source{grid-template-columns:1.2fr 2.2fr 1fr 1fr}
.project{grid-column:span 3;align-self:center}
.upload{position:relative;display:grid;place-items:center;border:1px dashed #71a28f;min-height:40px;border-radius:7px;color:var(--sea);cursor:pointer}
.upload input{opacity:0;position:absolute;inset:0;cursor:pointer;margin:0}
.upload:focus-within{outline:2px solid var(--sea)}
.results{grid-template-columns:repeat(3,minmax(0,1fr));gap:1px;background:var(--line);border:1px solid var(--line);border-radius:9px;overflow:hidden}
.results div{background:#f7faf7;padding:12px 17px}
.results strong{display:block;font-size:19px;overflow-wrap:anywhere}
.review{grid-template-columns:repeat(2,minmax(0,1fr));gap:0 22px;align-items:stretch}
.fact,.trace{display:grid;grid-template-columns:40% 1fr;gap:14px;align-items:center;border-top:1px solid var(--line);padding:12px 0;overflow-wrap:anywhere}
.fact select{width:100%;font-size:12px;min-height:31px;padding:4px}
.excerpt,.trace{font-size:13px}
.trace{grid-template-columns:1fr 1fr 2fr}
details p{margin:10px 0}
.stats .edge>p{flex:1 1 220px}
@media(max-width:850px){.source,.pick{grid-template-columns:repeat(2,minmax(0,1fr))}.project{grid-column:auto}.review{grid-template-columns:1fr}}
@media(max-width:550px){.source,.trace{grid-template-columns:1fr}.pick{gap:10px}.pick>:first-child,.pick>:nth-child(2){grid-column:span 2}.results{grid-template-columns:repeat(2,minmax(0,1fr))}.results div{padding:9px}.results strong{font-size:16px}.fact{grid-template-columns:1fr;gap:5px}.stats .edge select{width:100%;max-width:100%}}
</style>
