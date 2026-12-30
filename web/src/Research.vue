<script setup lang="ts">
import {computed,defineAsyncComponent,ref,watch,reactive} from 'vue'
import {api,num,errorText,type Stock,type Session,type Budget} from './api'
import Industry from './Industry.vue'
import FiscalWorkbench from './FiscalWorkbench.vue'
import type {FiscalLink} from './fiscal'
import type {Replay,Trial} from './tracking'
import StockStatistics from './StockStatistics.vue'
import LensLab from './LensLab.vue'
import type {Lens,DocumentInfo as Doc} from './lens'
import {companyNames,routes,type IndustryAdvice,type IndustryAnchor} from './industry'
interface Skill{id:string;name:string;content:string;version:number;kind?:string}
interface Preview {fingerprint:string;prompt:string;estimate:number;remaining:number;mode:string}
type Inputs=Record<string,string|number|null>
interface Run{id:string;code:string;year:number;quarters?:number;industry_mode?:number;release_id?:string;cutoff:string;skill_id:string;status:string;analysis?:string;assumptions?:Inputs;inputs?:Inputs;source?:string;report?:string;version?:number;mode?:string;forecasts?:{version:number;report:string}[]}
const props=defineProps<{stocks:Stock[];release:string;context:{code:string;date:string;release:string;seq:number;stats:boolean;tracking?:boolean;valuation_id?:string};session:Session;active:boolean;date:string}>()
defineEmits<{value:[prediction:IndustryAnchor];fiscal:[link:FiscalLink]}>()
const industry=ref<InstanceType<typeof Industry>>()
const fiscal=ref<InstanceType<typeof FiscalWorkbench>>()
const Tracking=defineAsyncComponent(()=>import('./Tracking.vue'))
const tracking=ref<InstanceType<typeof Tracking>>()
const lab=ref<InstanceType<typeof LensLab>>(),lenses=ref<Lens[]>([])
defineExpose({canLeave:()=>lab.value?.canLeave()!==false&&industry.value?.canLeave()!==false&&fiscal.value?.canLeave()!==false&&tracking.value?.canLeave()!==false})
const landing=()=>props.context.tracking?'tracking':props.context.stats?'stats':companyNames[props.context.code]?'industry':'lens'
const panel=ref<string>(landing()),openedTracking=ref(panel.value==='tracking')
const statistics=ref<InstanceType<typeof StockStatistics>>()
const initialRelease=computed(()=>props.context.release||props.release)
const industryMode=ref(-1),industryRelease=ref('')
const docs=ref<Doc[]>([]),skills=ref<Skill[]>([]),runs=ref<Run[]>([]),run=ref<Run>(),budget=ref<Budget>()
const mode=ref('mock'),notes=ref(''),preview=ref<Preview>(),confirmSend=ref(false),confirmCalc=ref(false)
const selected=reactive<Record<string,number[]>>({}),full=reactive<Record<string,boolean>>({})
const code=ref(''),year=ref(new Date().getFullYear()),cutoff=ref(''),skill=ref(''),busy=ref(false),error=ref('')
const inputs=ref<Inputs>({}),source=ref(''),requestId=ref('')
const choice=computed(()=>skills.value.find(s=>s.id===skill.value))
const quarters=ref(3)
const fields=computed<Record<string,string>>(()=>{
 const past=['','一季度','上半年','前三季度'][quarters.value],rest=['','第二至第四季度','下半年','第四季度'][quarters.value]
 if(code.value==='601600')return {ytd_revenue:past+'累计营收',volume:rest+'对外销量（万吨）',price:'不含税售价（元/吨）',other_revenue:rest+'其他对外收入'} as Record<string,string>
 const base={ytd_total:past+'合并净利润',ytd_parent:past+'归母净利润',minority:rest+'少数股东损益（选填）'}
 if(code.value==='600900')return {...base,power:rest+'上网电量（亿千瓦时）',tariff:'不含税电价（元/千瓦时）',cost:rest+'成本费用',other:rest+'其他净收益',tax:rest+'所得税'} as Record<string,string>
 return {...base,q4_total:rest+'合并净利润'} as Record<string,string>
})
const selections=computed(()=>docs.value.filter(d=>full[d.id]||selected[d.id]?.length).map(d=>full[d.id]?{id:d.id,all:true}:{id:d.id,indices:[...selected[d.id]]}))
const review=computed(()=>run.value?.status==='review'||run.value?.status==='complete')
watch([notes,mode,selections],()=>{preview.value=undefined;confirmSend.value=false},{deep:true})
watch(()=>props.session.deepseek_enabled,enabled=>{
 if(!enabled)mode.value='mock'
 preview.value=undefined;confirmSend.value=false
})
watch([inputs,source],()=>confirmCalc.value=false,{deep:true})
async function act(fn:()=>Promise<void>){
 if(busy.value)return
 busy.value=true;error.value=''
 try{await fn()}catch(e){error.value=errorText(e)}finally{busy.value=false}
}
async function update(){
 const [r,b]=await Promise.all([api<{runs:Run[]}>('/research'),api<Budget>('/budget')])
 runs.value=r.runs.filter(t=>!('kind' in t&&t.kind==='lens'));budget.value=b
 if(!b.live_available)mode.value='mock'
}
function clearSelections(){
 notes.value='';mode.value='mock';preview.value=undefined;confirmSend.value=false
 for(const d of docs.value){selected[d.id]=[];full[d.id]=false}
}
function fresh(){
 clearSelections();run.value=undefined;inputs.value={};source.value='';error.value=''
 code.value=props.context.code||props.stocks[0]?.code||''
 cutoff.value=props.context.date||props.date||new Date().toISOString().slice(0,10)
 year.value=Number(cutoff.value.slice(0,4))
 industryMode.value=-1;industryRelease.value=''
 skill.value=preferredSkill()
}
function preferredSkill(){
 const id=code.value==='600900'?'hydro':code.value==='601600'?'aluminum':'earnings'
 return skills.value.find(s=>s.id===id)?.id||skills.value[0]?.id||''
}
const symbols=computed(()=>{
 const q=code.value.trim().toLowerCase()
 return props.stocks.filter(s=>!q||s.code.includes(q)||s.name.toLowerCase().includes(q)).slice(0,40)
})
watch(code,()=>{if(!run.value&&['hydro','aluminum','earnings',''].includes(skill.value))skill.value=preferredSkill()})
// Each tool stays mounted to preserve its edits. Apply a new detail selection
// once per tool, when it is opened, including transfers to an already open lab.
const applied={stats:props.context.seq,industry:props.context.seq,lens:props.context.seq,fiscal:props.context.seq,tracking:props.context.seq}
function choosePanel(next:'stats'|'industry'|'lens'|'skill'|'fiscal'|'tracking'){
  const entry=props.context
  if(next==='tracking')openedTracking.value=true
  if(next!=='skill'&&entry.code&&entry.seq!==applied[next]){
    if(next==='stats'&&statistics.value?.selectStock(entry.code,entry.date,entry.release)===false)return
    if(next==='industry'&&companyNames[entry.code]&&industry.value?.selectCompany(entry.code,entry.date,entry.release)===false)return
    if(next==='lens'&&lab.value?.selectCompany(entry.code,entry.date,entry.release)===false)return
    if(next==='fiscal'&&fiscal.value?.selectCompany(entry.code,entry.date,entry.release)===false)return
    if(next==='tracking'&&tracking.value?.selectCompany(entry.code,entry.valuation_id)===false)return
    applied[next]=entry.seq
  }
  panel.value=next
}
watch(()=>props.context.seq,()=>choosePanel(landing()))
function openTracked(t:Replay|Trial){
  const ok='source' in t?fiscal.value?.openTrial(t,()=>tracking.value?.trialReady(t)):
    fiscal.value?.selectCompany(t.code,t.date,t.release_id,t.forecast_id,{},t.valuation_id)
  if(ok){applied.fiscal=props.context.seq;panel.value='fiscal';window.scrollTo(0,0)}
}
function transfer(){
  if(!run.value||run.value.industry_mode==null)return
  const r=run.value
  if(industry.value?.selectCompany(r.code,r.cutoff,r.release_id||'',r as IndustryAdvice)){
    applied.industry=props.context.seq;panel.value='industry'
  }
}
function assist(symbol:string,day:string,fy:number,q:number,path:number,release:string){
  if(busy.value)return
  if((preview.value||selections.value.length||notes.value)&&!window.confirm('开启新的研究将清空当前未发送的笔记和资料选区，继续吗？'))return
  fresh()
  code.value=symbol;cutoff.value=day;year.value=fy;quarters.value=q;industryMode.value=path;industryRelease.value=release
  skill.value=preferredSkill();panel.value='skill'
}
watch(()=>props.active,(active)=>{
 if(active)void act(async()=>{
  if(!docs.value.length&&!skills.value.length){
   const [d,s]=await Promise.all([api<{documents:Doc[]}>('/documents'),api<{skills:Skill[]}>('/skills')])
   docs.value=d.documents;skills.value=s.skills.filter(item=>item.kind!=='lens')
   lenses.value=s.skills.filter((item):item is Lens=>item.kind==='lens');fresh()
  }
  await update()
  if(run.value?.status==='pending')await open(run.value.id)
 })
},{immediate:true})
function upload(e:Event,isSkill:boolean){
 const input=e.target as HTMLInputElement,file=input.files?.[0]
 if(!file)return
 input.value=''
 void act(async()=>{
   if(isSkill){
    const s=await api<Skill>('/skills','POST',{name:file.name.replace(/\.md$/i,''),content:await file.text()})
    skills.value.unshift(s);skill.value=s.id
   }else{
    const body=new FormData();body.append('file',file)
    const d=await api<Doc>('/documents','POST',body)
    docs.value=[d,...docs.value.filter(x=>x.id!==d.id)];selected[d.id]=[]
   }
 })
}
function addDocument(doc:Doc){selected[doc.id]=[];docs.value.unshift(doc)}
async function showParts(d:Doc){if(d.parts)return;await act(async()=>{
 const result=await api<Doc>('/documents/'+d.id+'/preview')
 selected[d.id]??=[];Object.assign(d,result)
})}
async function open(id:string){
 const r=await api<Run>('/research/'+id)
 industryMode.value=r.industry_mode??-1;industryRelease.value=r.release_id||''
 clearSelections();run.value=r;code.value=r.code;year.value=r.year;quarters.value=r.quarters??3;cutoff.value=r.cutoff;skill.value=r.skill_id
 inputs.value={...(r.inputs||r.assumptions||{})};source.value=r.source||'';confirmCalc.value=false
}
function create(){void act(async()=>{
 const r=await api<Run>('/research','POST',{code:code.value,year:year.value,quarters:quarters.value,cutoff:cutoff.value,skill_id:skill.value,
   ...(companyNames[code.value]&&industryMode.value>=0?{industry_mode:industryMode.value,release_id:industryRelease.value}:{})})
 await open(r.id);await update()
})}
function removeDraft(){
 if(!run.value||!window.confirm('删除这份尚未发送的研究草稿？'))return
 void act(async()=>{await api('/research/'+run.value!.id,'DELETE');fresh();await update()})
}
function cancelPreview(){void act(async()=>{await action('cancel',{});preview.value=undefined;confirmSend.value=false})}
function action(name:string,payload:unknown){return api<Preview>('/research/'+run.value!.id+'/'+name,'POST',payload)}
function prepare(){void act(async()=>{
 preview.value=undefined;confirmSend.value=false
 const next=await action('preview',{notes:notes.value,selections:selections.value,mode:mode.value})
 requestId.value=Array.from(crypto.getRandomValues(new Uint32Array(4)),n=>n.toString(16)).join('-')
 preview.value=next
})}
function send(){if(!preview.value||!confirmSend.value)return
 void act(async()=>{
  const fingerprint=preview.value!.fingerprint
  preview.value=undefined;confirmSend.value=false
  try{await action('send',{fingerprint,confirmed:true,request_id:requestId.value})}
  finally{await open(run.value!.id);await update()}
 })
}
function calculate(){if(!confirmCalc.value)return;void act(async()=>{
 const values:Inputs={}
 for(const key in fields.value)values[key]=inputs.value[key]===''||inputs.value[key]==null?null:Number(inputs.value[key])
 await action('calculate',{confirmed:true,inputs:values,source:source.value})
 const r=await api<Run>('/research/'+run.value!.id)
 run.value=r;confirmCalc.value=false;await update()
})}
</script>
<template>
<div class="titlebar"><div><h1>研究工作台</h1><p class="muted">{{panel==='tracking'?'核对估值依据的变化，回看当时的判断和决定':panel==='lens'?'从不同视角核对投资理由，记录判断与分歧':panel==='industry'?'从累计实绩推算全年收入与盈利':'按需选择资料，确认假设后在本地计算'}}</p></div>
 <div class="toggle research-tabs" role="group" aria-label="研究工具">
   <button :aria-pressed="panel==='lens'" @click="choosePanel('lens')">流派研究</button>
   <button :aria-pressed="panel==='industry'" @click="choosePanel('industry')">行业预测</button>
   <button :aria-pressed="panel==='fiscal'" @click="choosePanel('fiscal')">单财年预测</button>
   <button :aria-pressed="panel==='tracking'" @click="choosePanel('tracking')">基本面跟踪</button>
   <button :aria-pressed="panel==='skill'" @click="choosePanel('skill')">资料与 Skill</button>
   <button :aria-pressed="panel==='stats'" @click="choosePanel('stats')">个股统计</button>
 </div>
</div>
<p v-if="error&&panel!=='skill'" class="notice" role="alert">{{error}}</p>
<Tracking v-if="openedTracking" ref="tracking" v-show="panel==='tracking'" :active="panel==='tracking'&&props.active"
  :stocks="props.stocks" :initial="props.context.code" :valuation-id="props.context.valuation_id"
  :release="props.release" @trial="openTracked" @replay="openTracked"/>
<StockStatistics ref="statistics" v-show="panel==='stats'" :active="panel==='stats'&&props.active" :docs="docs" :stocks="props.stocks"
  :code="props.context.code||code" :date="props.context.date||props.date" :release="initialRelease" @uploaded="addDocument"/>
<LensLab ref="lab" v-show="panel==='lens'" :active="panel==='lens'&&props.active" :skills="lenses" :stocks="props.stocks" :release="initialRelease"
  :session="props.session" :busy="busy" :budget="budget" :docs="docs" :code="props.context.code" :date="props.context.date||props.date"
  @load-doc="showParts" @upload="upload($event,false)" @refresh="act(update)" @added="lenses.push($event)"/>
<Industry ref="industry" v-show="panel==='industry'" :code="props.context.code" :date="props.context.date||props.date" :release="initialRelease" @value="$emit('value',$event)" @skill="assist"/>
<FiscalWorkbench ref="fiscal" v-show="panel==='fiscal'" :active="panel==='fiscal'&&props.active"
  :code="props.context.code" :date="props.context.date||props.date" :release="initialRelease"
  :session="props.session" :stocks="props.stocks" @value="$emit('fiscal',$event)" @uploaded="addDocument"/>
<fieldset v-show="panel==='skill'" class="stack" :disabled="busy">
 <div class="edge"><small>本月可用 ¥ {{num(budget?.remaining,4)}}</small><button :disabled="busy" @click="fresh"><Ico name="plus"/>新建研究</button></div>
 <p v-if="error" role="alert" class="notice">{{error}}</p>
 <section class="panel stack">
  <div class="edge"><h2>{{run?'研究记录':'创建草稿'}}</h2>
   <select v-if="runs.length" :value="run?.id||''" aria-label="研究记录" @change="act(()=>open(($event.target as HTMLSelectElement).value))">
    <option value="" disabled>查看历史记录</option>
    <option v-for="r in runs" :value="r.id" :key="r.id">{{r.code}} · {{r.year}} · {{r.cutoff}} · {{r.id.slice(-5)}}</option>
   </select>
  </div>
  <form class="stack" @submit.prevent="create">
   <div class="cols four">
    <label>沪市证券代码<input v-model.trim="code" list="symbols" required :disabled="!!run" placeholder="按代码或名称搜索"></label>
    <datalist id="symbols"><option v-for="s in symbols" :value="s.code" :key="s.code">{{s.name}}</option></datalist>
    <label>预测财年<input type="number" min="1990" max="2100" v-model.number="year" required :disabled="!!run"></label>
    <label>资料截止日<input type="date" v-model="cutoff" required :disabled="!!run"></label>
    <label>研究 Skill<select required v-model="skill" :disabled="!!run"><option v-for="s in skills" :key="s.id" :value="s.id">{{s.name}} · v{{s.version}}</option></select></label>
   </div>
   <label>实际数据期间<select v-model.number="quarters" :disabled="!!run">
     <option :value="1">一季报 + 第二至第四季度预测</option>
     <option :value="2">半年报 + 下半年预测</option>
     <option :value="3">三季报 + 第四季度预测</option>
   </select></label>
   <label v-if="companyNames[code]">预测模型<select aria-label="预测模型" v-model.number="industryMode" :disabled="!!run">
     <option :value="-1">基础测算</option>
     <option v-for="(title,i) in routes(code)" :key="i" :value="i">行业预测 · {{title}}</option>
   </select>
   <small>选择行业路径后，按对应字段生成建议。资料截止日应为有行情的交易日。</small></label>
   <details v-if="choice"><summary>检查 Skill 指令</summary><pre>{{choice.content}}</pre></details>
   <div v-if="!run" class="edge"><label>上传 Markdown Skill<input type="file" accept=".md" @change="upload($event,true)"></label><button class="primary">创建草稿<Ico name="arrow"/></button></div>
   <div v-else-if="!review&&run.status!=='pending'" class="edge"><small>资料选区与笔记需在预览前核对</small><button type="button" class="text" @click="removeDraft">删除草稿</button></div>
  </form>
 </section>
 <div v-if="run?.status==='pending'" class="notice">请求尚未完成，请在设置中核对费用，避免重复发送。</div>
 <div class="split" v-else-if="run&&!review">
  <section class="panel stack">
   <h2>01　选择本次资料</h2>
   <label>上传到个人服务器<input type="file" accept=".pdf,.txt,.csv,.xlsx,.md,.json" @change="upload($event,false)"></label>
   <small>支持文字 PDF、TXT、CSV、Excel (.xlsx)、Markdown、JSON。默认不发送任何文件。</small>
   <details v-for="d in docs" :key="d.id" @toggle="($event.target as HTMLDetailsElement).open && showParts(d)">
    <summary>{{d.filename}} · v{{d.version||1}} · {{full[d.id]?'全部':(selected[d.id]?.length||0)+' / '+d.count}}</summary>
    <p v-if="d.warning" class="warn">{{d.warning}}</p>
    <template v-if="d.parts?.length">
     <label class="check"><input type="checkbox" v-model="full[d.id]">选中全文</label>
     <div class="parts"><label v-for="p in d.parts" class="check" :key="p.index"><input type="checkbox" :value="p.index" v-model="selected[d.id]" :disabled="full[d.id]"><span>{{p.label}} · {{p.text}}</span></label></div>
    </template>
   </details>
   <label>分析目的与补充资料<textarea rows="4" v-model="notes" placeholder="如第四季度来水、调度和成本变化"></textarea></label>
  </section>
  <section class="panel stack">
   <h2>02　发送前核对</h2>
   <label>调用方式<select v-model="mode"><option value="mock">模拟演练 · 使用假设数据</option><option v-if="session.deepseek_enabled&&budget?.live_available" value="live">DeepSeek · 真实调用并计费</option></select></label>
   <small v-if="!budget?.live_available">当前未启用真实调用，模拟过程不会向外部发送材料。</small>
   <button @click="prepare">预览本次内容及费用</button>
   <template v-if="preview">
    <pre>{{preview.prompt}}</pre>
    <p>预计 ¥ {{num(preview.estimate,4)}}　可用 ¥ {{num(preview.remaining,4)}}</p>
    <p v-if="preview.estimate>preview.remaining" class="warn">剩余额度不足，已暂停发送。</p>
    <label class="check"><input v-model="confirmSend" type="checkbox">{{preview.mode==='live'?'我同意将上述内容发送给 DeepSeek 并产生费用':'已核对上述内容，同意本次模拟'}}</label>
    <div class="edge"><button @click="cancelPreview">取消</button><button class="primary" :disabled="!confirmSend||preview.estimate>preview.remaining" @click="send">{{preview.mode==='live'?'确认发送给 DeepSeek':'确认模拟'}}</button></div>
   </template>
  </section>
 </div>
 <div v-if="run&&review" class="split">
  <section class="panel stack">
   <div class="edge"><h2>研究依据与分析</h2><span class="tag">{{run.mode==='live'?'DeepSeek':'模拟结果 · 假设数据'}}</span></div>
   <pre>{{run.analysis}}</pre>
   <template v-if="run.report"><h2>已确认的报告 · v{{run.version}}</h2><pre class="proof">{{run.report}}</pre></template>
   <details v-for="f in run.forecasts?.slice(0,-1)" :key="f.version"><summary>历史报告 · v{{f.version}}</summary><pre>{{f.report}}</pre></details>
  </section>
  <section v-if="run.industry_mode!=null" class="panel stack">
    <h2>03　核对行业假设</h2>
    <p>{{companyNames[run.code]}} · {{routes(run.code)[run.industry_mode]}} · {{run.year}} 年</p>
    <p class="muted">在行业模型中逐项核对建议。真实调用优先保留截止日已披露的报表数据。模拟只使用教学数据，不写入正式预测。</p>
    <button type="button" class="primary" @click="transfer">带入行业预测 <Ico name="arrow"/></button>
  </section>
  <form v-else class="panel stack" @submit.prevent="calculate">
   <h2>03　核对实际值与预测假设</h2><small>除特别标注外，金额单位为亿元。缺失值需自行核实。</small>
   <div class="cols"><label v-for="(label,key) in fields" :key="key">{{label}}
    <input type="number" step="any" v-model.number="inputs[key]" :required="key!=='minority'&&key!=='ytd_parent'"><small>建议值 {{run.assumptions?.[key]??'待补充'}}</small>
   </label></div>
   <label>采用依据<textarea v-model.trim="source" rows="2"></textarea></label>
   <label class="check"><input type="checkbox" v-model="confirmCalc" required>已核对事实并确认本次假设</label>
   <button class="primary" :disabled="!confirmCalc">确认并在本地计算</button>
  </form>
 </div>
 <p v-if="busy" class="notice" role="status">正在处理，请稍候…</p>
</fieldset>
</template>
<style scoped>
.research-tabs{width:min(100%,654px);margin:0;flex-wrap:wrap}
@media(max-width:580px){.research-tabs button{flex-basis:30%}}
</style>
