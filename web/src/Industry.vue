<script setup lang="ts">
import {computed,onMounted,onUnmounted,ref,watch} from 'vue'
import {api,errorText,num,params} from './api'
import {routes,companyNames,restNames,type Entry,type IndustryContext,type IndustryAdvice,type IndustryVersion,type Projection,type IndustryAnchor,type Field} from './industry'
import IndustryResults from './IndustryResults.vue'
import IndustryArchive from './IndustryArchive.vue'
import TradingDayPicker from './TradingDayPicker.vue'
import {downloadNote} from './downloadNote'

const props=defineProps<{code:string;date:string;release:string}>()
const emit=defineEmits<{value:[prediction:IndustryAnchor];skill:[code:string,date:string,year:number,quarters:number,mode:number,release:string]}>()
const ctx=ref<IndustryContext>(),code=ref('600900'),mode=ref(0),year=ref(new Date().getFullYear()),quarters=ref(3)
const entries=ref<Record<string,Entry>>({}),source=ref(''),confirmed=ref(false),example=ref(false)
const shockA=ref(10),shockB=ref(5),advice=ref<IndustryAdvice>(),runId=ref('')
const result=ref<Projection>(),saved=ref<IndustryVersion>(),original=ref<IndustryVersion>()
const versions=ref<IndustryVersion[]>([]),archive=ref(false),asOf=ref('')
const archivePanel=ref<InstanceType<typeof IndustryArchive>>(),archiveRelease=ref('')
const busy=ref(false),saving=ref(false),pending=ref(false),error=ref(''),calcError=ref(''),archiveError=ref('')
const names=['','一季报','半年报','三季报']
const suffix=computed(()=>['','-03-31','-06-30','-09-30'][quarters.value])
const period=computed(()=>year.value+suffix.value)
const fact=computed(()=>ctx.value?.reports.find(f=>f.period===period.value))
const history=computed(()=>[period.value,(year.value-1)+suffix.value,(year.value-1)+'-12-31']
  .map(p=>({period:p,row:ctx.value?.reports.find(f=>f.period===p)})))
function lastRemainder(metric:'revenue'|'net_profit'|'profit'){
  const ytd=history.value[1].row?.[metric],fy=history.value[2].row?.[metric]
  return ytd==null||fy==null?null:fy-ytd
}
const cashEnabled=ref(false),cashValues=ref<Record<string,Entry>>({})
const cashFields=[
  {key:'da',label:'折旧与摊销',min:0,example:120},
  {key:'capex',label:'资本支出',min:0,example:90},
  {key:'wc',label:'非现金营运资本增加',min:-1e7,example:12},
  {key:'net_debt',label:'新增借款减偿还本金',min:-1e7,example:-45},
  {key:'other',label:'其他现金调整净额',min:-1e7,example:0},
]
const cashReady=computed(()=>cashFields.every(f=>{
  const v=cashValues.value[f.key]
  return typeof v==='number'&&v>=f.min&&v<=1e7
}))
const cashIncomplete=computed(()=>cashEnabled.value&&!cashReady.value)
const model=computed(()=>ctx.value?.modes[mode.value])
const fields=computed(()=>model.value?.fields||[])
const drivers=computed(()=>model.value?.drivers.map(key=>fields.value.find(f=>f.key===key)!)||[])
const groups=computed(()=>{
  const map=new Map<string,Field[]>()
  for(const f of fields.value){
    if(!map.has(f.group))map.set(f.group,[])
    map.get(f.group)!.push(f)
  }
  return Array.from(map,([name,items])=>({name,items}))
})
const invalid=(f:Field)=>{
  const value=entries.value[f.key]
  return typeof value!=='number'||!Number.isFinite(value)||value<f.min||value>f.max
}
const missing=computed(()=>fields.value.filter(invalid))
const numeric=computed<Record<string,number>>(()=>({
  mode:mode.value,...Object.fromEntries(fields.value.filter(f=>!invalid(f)).map(f=>[f.key,entries.value[f.key] as number]))
}))
const payload=computed(()=>({code:code.value,inputs:numeric.value,shock_a:shockA.value,shock_b:shockB.value,
  ...(cashEnabled.value&&cashReady.value?{cash_inputs:{...cashValues.value}}:{})}))
const stamp=computed(()=>JSON.stringify([payload.value,source.value,year.value,quarters.value,entries.value,
  cashEnabled.value?cashValues.value:null]))
const clean=ref('')
const discard=()=>!saving.value&&archivePanel.value?.canLeave()!==false&&(example.value||clean.value===stamp.value||window.confirm('切换后会清空当前未保存的预测输入，继续吗？'))
const current=computed(()=>saved.value&&stamp.value===clean.value?saved.value:undefined)
function seed(sample=false,run?:IndustryAdvice,v?:IndustryVersion){
  example.value=sample||run?.mode==='mock'
  original.value=v;saved.value=v;advice.value=run;runId.value=v?.run_id||run?.id||''
  source.value=v?.source||'';confirmed.value=false;error.value='';result.value=undefined
  cashEnabled.value=example.value||!!v?.cash_inputs
  cashValues.value=Object.fromEntries(cashFields.map(f=>[f.key,v?.cash_inputs?.[f.key]??(example.value?f.example:'')]))
  shockA.value=v?.shock_a??10;shockB.value=v?.shock_b??5
  const values:Record<string,Entry>={}
  const s=ctx.value?.shares?.total
  const known:Record<string,number|null|undefined>={ytd_revenue:fact.value?.revenue,ytd_total:fact.value?.net_profit,
    ytd_parent:fact.value?.profit,shares_yi:s?s/1e8:null}
  for(const f of fields.value){
    const proposal=run?.assumptions?.[f.key]
    const knownValue=known[f.key]
    const prefilled=knownValue==null?null:Number(knownValue.toFixed(10))
    values[f.key]=v?v.inputs[f.key]:example.value?(proposal??f.example):
      (f.key==='shares_yi'?proposal??prefilled:prefilled??proposal)??''
  }
  entries.value=values
  clean.value=stamp.value
}
let fetching=0,listing=0,sequence=0,timer=0
async function load(symbol:string,date:string,release:string,run?:IndustryAdvice,v?:IndustryVersion){
  const id=++fetching
  busy.value=true;error.value='';archive.value=false
  if(!ctx.value)code.value=symbol
  try{
    const data=await api<IndustryContext>('/industry/context?'+params({code:symbol,date,release_id:release}))
    if(id!==fetching)return
    ctx.value=data;code.value=symbol
    const month=Number(data.date.slice(5,7))
    year.value=v?.year??run?.year??(Number(data.date.slice(0,4))-(month<4?1:0))
    const latest=data.reports.find(r=>r.period.startsWith(year.value+'-')&&!r.period.endsWith('12-31'))?.period
    quarters.value=v?.quarters??run?.quarters??(latest?Number(latest.slice(5,7))/3:month<4?3:Math.floor((month-1)/3))
    mode.value=v?.inputs.mode??run?.industry_mode??0
    seed(false,run,v)
  }catch(e){if(id===fetching)error.value=errorText(e)}
  finally{if(id===fetching)busy.value=false}
}
function selectCompany(symbol:string,date:string,release:string,run?:IndustryAdvice){
  if(!companyNames[symbol]||!discard())return false
  void load(symbol,date,release,run)
  return true
}
defineExpose({selectCompany,canLeave:discard})
onMounted(()=>void load(companyNames[props.code]?props.code:'600900',props.date,props.release))
onUnmounted(()=>{window.clearTimeout(timer);sequence++;fetching++;listing++})
function change(e:Event,key:'code'|'year'|'quarters'){
  const el=e.target as HTMLSelectElement,value=el.value
  el.value=String({code:code.value,year:year.value,quarters:quarters.value}[key])
  if(!discard())return
  if(key==='code')void load(value,ctx.value?.date||'',ctx.value?.release_id||props.release)
  else{
    if(key==='year'){
      year.value=Number(value)
      while(quarters.value>1&&ctx.value&&period.value>ctx.value.date)quarters.value--
    }
    else quarters.value=Number(value)
    seed(example.value)
  }
}
function switchMode(i:number){
  if(i===mode.value)return
  if(example.value){mode.value=i;seed(true);return}
  if(runId.value&&!window.confirm('切换路径后保留共用输入，解除与原研究的关联。继续吗？'))return
  const pristine=!saved.value&&!runId.value&&stamp.value===clean.value
  mode.value=i;advice.value=undefined;runId.value='';error.value=''
  if(pristine)clean.value=stamp.value
}
watch(stamp,()=>{confirmed.value=false;error.value=''})
watch([payload,period,ctx],([body],prev)=>{
  window.clearTimeout(timer)
  const id=++sequence
  calcError.value='';pending.value=false
  if(body.inputs!==prev[0]?.inputs||period.value!==prev[1]||ctx.value!==prev[2])result.value=undefined
  if(!ctx.value||missing.value.length||!fields.value.length)return
  pending.value=true
  timer=window.setTimeout(async()=>{
    try{
      const projection=await api<Projection>('/industry/evaluate','POST',body)
      if(id===sequence)result.value=projection
    }catch(e){if(id===sequence){calcError.value=errorText(e);result.value=undefined}}
    finally{if(id===sequence)pending.value=false}
  },180)
})
async function refresh(){
  const request=++listing
  archiveError.value='';versions.value=[];asOf.value='';archiveRelease.value=''
  try{
    const data=await api<{versions:IndustryVersion[];as_of:string;release_id:string}>('/industry/versions?code='+code.value)
    if(request===listing){versions.value=data.versions;asOf.value=data.as_of;archiveRelease.value=data.release_id}
  }catch(e){if(request===listing)archiveError.value=errorText(e)}
}
function review(){
  if(archive.value&&archivePanel.value?.canLeave()===false)return
  archive.value=!archive.value
  if(archive.value)void refresh()
}
function restore(v:IndustryVersion){if(discard())void load(v.code,v.date,v.release_id,undefined,v)}
async function save(){
  if(!ctx.value||!result.value||example.value||cashIncomplete.value||!confirmed.value||pending.value||saving.value||!source.value.trim())return
  saving.value=true;error.value=''
  try{
    saved.value=await api<IndustryVersion>('/industry/versions','POST',{
      ...payload.value,date:ctx.value.date,year:year.value,quarters:quarters.value,release_id:ctx.value.release_id,
      source:source.value,confirmed:true,example:false,run_id:runId.value
    })
    clean.value=stamp.value;confirmed.value=false
  }catch(e){error.value=errorText(e)}finally{saving.value=false}
}
function value(){
  const v=current.value
  if(v&&!example.value&&!pending.value&&result.value)emit('value',{code:v.code,date:v.date,release:v.release_id,
    year:v.year,version:v.version,eps:v.annual.eps,dps:v.annual.dps,id:v.id})
}
function jump(f:Field){
  const input=document.getElementById('param-'+f.key)
  const group=input?.closest('details')
  if(group)group.open=true
  input?.focus()
}
function download(){
  const data=result.value,c=ctx.value
  if(!data||!c||pending.value||cashIncomplete.value)return
  const state=example.value?'教学示例（虚构数据）':current.value?'已保存 v'+current.value.version:'未确认草稿'
  const lines=['# '+c.name+' '+year.value+' 年度预测 · '+state,'',
    c.code+' · 截止 '+c.date+' 收盘 · 累计至 '+period.value+' · '+routes(c.code)[mode.value],
    '批次 '+c.release_id+' · 模型 0.4'+(current.value?' · 记录 '+current.value.id:''),
    '资料来源：'+(example.value?'教学假设，不能用作真实预测':source.value||'未填写'),
    !example.value&&fact.value?'参考披露：'+fact.value.pub+' '+fact.value.source:'',
    runId.value?'研究记录：'+runId.value:'','',
    '## 预测结果（亿元）','','| 指标 | 累计 | '+restNames[quarters.value]+' | 全年 |','| --- | ---: | ---: | ---: |',
    ...([['revenue','营业收入','ytd_revenue'],['net_profit','合并净利润','ytd_total'],['profit','归母净利润','ytd_parent']] as const)
      .map(([key,label,input])=>'| '+[label,num(numeric.value[input],4),num(data.remaining[key],4),num(data.annual[key],4)].join(' | ')+' |'),
    '','每股收益 '+num(data.annual.eps,4)+' 元 · 估算股息 '+num(data.annual.dps,4)+' 元','',
    ...(data.cash?['## 全年普通股现金流估算（亿元）','',
      ...cashFields.map(f=>'- '+f.label+' '+cashValues.value[f.key]),
      '- 股权自由现金流 '+num(data.cash.fcfe,4)+'，每股 '+num(data.cash.per_share,4)+' 元',
      '- 预计现金分红 '+num(data.cash.dividends,4)+'，分红后余缺 '+num(data.cash.surplus,4),'']:[]),
    ...data.warnings.map(t=>'> '+t),'','## 参数与计算过程','',
    ...fields.value.map(f=>'- '+f.group+' · '+f.label+' '+numeric.value[f.key]+' '+f.unit),'',
    ...data.lines.map(l=>'- '+l.label+' '+num(l.value,5)+' '+l.unit),'','## 敏感性分析','',
    '| '+drivers.value.map(f=>f.label+'（'+f.unit+'）').join(' | ')+' | 全年归母净利润（亿元） |','| ---: | ---: | ---: |',
    ...data.grid.map(cell=>'| '+[num(cell.a,5),num(cell.b,5),cell.annual?num(cell.annual.profit,4):cell.error].join(' | ')+' |')]
  downloadNote(c.code+'-'+year.value+'-'+state+'.md',lines)
}
</script>

<template>
<fieldset class="stack studio" :disabled="busy||saving">
  <section class="panel stack setup">
    <div class="edge">
      <div class="inline">
        <select aria-label="预测公司" :value="code" @change="change($event,'code')">
          <option v-for="(name,k) in companyNames" :key="k" :value="k">{{name}} · {{k}}</option>
        </select>
        <span class="muted">{{code==='600900'?'水电运营':'铝产业链'}} · {{archive?'历史版本':'年度盈利'}}</span>
      </div>
      <div class="inline">
        <button v-if="!archive&&ctx" @click="discard()&&seed(!example)" :class="{primary:!example&&!current}">{{example?'恢复季报数据':'载入教学示例'}}</button>
        <button @click="review">{{archive?'返回预测':'预测复盘'}}</button>
      </div>
    </div>
    <template v-if="!archive&&ctx">
      <div class="controls">
        <TradingDayPicker label="资料截止日 · 收盘" show-label :model-value="ctx.date" :dates="ctx.dates"
          :disabled="busy||saving" @update:model-value="selectCompany(code,$event,ctx.release_id)"/>
        <label>财年<select aria-label="财年" :value="year" @change="change($event,'year')">
          <option v-for="n in Number(ctx.date.slice(0,4))-1989" :key="n" :value="Number(ctx.date.slice(0,4))+1-n">{{Number(ctx.date.slice(0,4))+1-n}}</option>
        </select></label>
        <label>累计实绩<select aria-label="累计实绩" :value="quarters" @change="change($event,'quarters')">
          <option v-for="i in 3" :value="i" :key="i" :disabled="year+['','-03-31','-06-30','-09-30'][i]>ctx.date">{{names[i]}} + {{restNames[i]}}</option>
        </select></label>
        <div class="label">预测起点<div class="toggle">
          <button v-for="(name,i) in routes(code)" :key="i" :aria-pressed="mode===i" @click="switchMode(i)">{{name}}</button>
        </div></div>
      </div>
      <p v-if="example" class="notice" role="status">{{advice?'模拟研究':'教学示例'}}使用虚构数据，仅供试算。恢复季报数据后可填写正式预测。</p>
      <p v-else-if="original" class="muted">已载入 {{original.year}} 年 v{{original.version}} 的原批次与假设。修改后保存将新增版本。<button class="text" @click="discard()&&load(code,'','')">使用最新批次</button></p>
      <p v-else-if="period>ctx.date" class="notice">累计期间尚未结束，请调整报告期或截止日。</p>
      <div v-else class="edge">
        <p v-if="fact" class="muted">{{period}} 累计实绩 · {{fact.pub.slice(0,10)}} 披露或修订
          <a v-if="/^https:\/\//i.test(fact.source)" :href="fact.source" target="_blank" rel="noopener noreferrer">核对原表 ↗</a>
        </p>
        <p v-else class="warn">截止日未收录这期可见实绩，请核实当时已披露的资料后手填。</p>
        <button class="text" @click="emit('skill',code,ctx.date,year,quarters,mode,ctx.release_id)">用资料与 Skill 辅助填表 →</button>
      </div>
    </template>
  </section>
  <div v-if="error" role="alert" class="notice">{{error}} <button @click="discard()&&load(code,'','')">读取最新批次</button></div>
  <p v-if="busy" class="muted" role="status">正在读取可见财报…</p>
  <template v-else-if="archive">
    <p v-if="archiveError" class="notice">{{archiveError}}</p>
    <IndustryArchive ref="archivePanel" :versions="versions" :as-of="asOf" :code="code" :release="archiveRelease" @restore="restore" @refresh="refresh"/>
  </template>
  <template v-else-if="ctx">
    <details v-if="advice" class="panel">
      <summary>查看{{example?'模拟':'DeepSeek'}}研究建议 · 请逐项核对，已披露的累计实绩优先</summary>
      <pre>{{advice.analysis}}</pre>
      <p v-for="f in fields" :key="f.key">{{f.label}}　{{advice.assumptions[f.key]??'待核实'}} {{f.unit}}</p>
    </details>
    <div class="workbench">
      <section class="panel stack entry">
        <div class="edge"><h2>模型参数</h2><span class="tag">{{fields.length-missing.length}} / {{fields.length}} 项有效</span></div>
        <p class="muted">经营数据和利润调整只填{{restNames[quarters]}}。没有发生的项目填 0。</p>
        <div :key="[code,mode,period,example,ctx.release_id,ctx.date].join('-')">
          <details class="group" v-for="(group,i) in groups" :key="group.name" :open="i===1||(i===0&&!example)">
            <summary>{{group.name}}<small>{{group.items.filter(f=>!invalid(f)).length}} / {{group.items.length}}</small></summary>
            <div class="cols">
              <label v-for="f in group.items" :key="f.key" :title="f.help">
                <span>{{f.label}}</span>
                <span class="condition">
                  <input :id="'param-'+f.key" v-model.number="entries[f.key]" type="number" step="any"
                    :min="f.min" :max="f.max" :aria-label="f.label" :aria-invalid="entries[f.key]!==''&&invalid(f)" placeholder="待填写">
                  <small>{{f.unit}}</small>
                </span>
                <small v-if="entries[f.key]!==''&&invalid(f)" class="warn">范围 {{f.min}} 至 {{f.max}}</small>
                <small v-else>{{f.help}}</small>
              </label>
            </div>
            <p v-if="!example&&group.name==='全年每股口径'&&ctx.shares" class="muted">
              {{ctx.shares.date}} 总股本 {{num((ctx.shares.total||0)/1e8,4)}} 亿股，仅供参考。
            </p>
          </details>
        </div>
        <label class="check"><input type="checkbox" v-model="cashEnabled">估算全年股权自由现金流与分红覆盖</label>
        <div v-if="cashEnabled" class="stack proof">
          <p>全年归属于母公司普通股股东的份额 · 亿元。营运资本减少、净还债或其他现金流出填负数。已在利润中扣除的利息不再扣减。</p>
          <div class="cols">
            <label v-for="f in cashFields" :key="f.key">{{f.label}}
              <input type="number" step="any" :min="f.min" max="10000000" v-model.number="cashValues[f.key]" placeholder="待填写">
            </label>
          </div>
          <small v-if="cashIncomplete" class="warn">请填齐 5 项或取消现金流估算。折旧与摊销、资本支出填非负数，绝对值上限为一千万亿元。</small>
        </div>
        <div class="edge">
          <button class="text" @click="discard()&&seed(example)">{{example?'重置示例':'重置参数'}}</button>
          <button v-if="missing.length" @click="jump(missing[0])">定位待核对项 ↓</button>
        </div>
      </section>
      <div class="stack output">
        <div v-if="calcError" role="alert" class="notice">{{calcError}}</div>
        <template v-if="result">
          <IndustryResults :result="result" :drivers="drivers" :hydro="code==='600900'" :rest="restNames[quarters]"
            :inputs="numeric" v-model:shock-a="shockA" v-model:shock-b="shockB"/>
          <section v-if="cashEnabled&&result.cash&&!cashIncomplete" class="panel stack">
            <div class="edge"><h2>全年分红覆盖</h2><small>基准情景 · 亿元</small></div>
            <div class="cols cash">
              <div>股权自由现金流<strong>{{num(result.cash.fcfe)}}</strong></div>
              <div>每股现金流（元）<strong>{{num(result.cash.per_share,4)}}</strong></div>
              <div>预计普通股分红<strong>{{num(result.cash.dividends)}}</strong></div>
              <div>分红后余缺<strong :class="{warn:result.cash.surplus<0}">{{num(result.cash.surplus)}}</strong></div>
            </div>
            <p :class="result.cash.surplus<0?'notice':'proof'">{{result.cash.coverage==null?'未预计现金分红。':'股权自由现金流覆盖分红 '+num(result.cash.coverage)+' 倍。'}}{{result.cash.surplus<0?'存在资金缺口，请核对现金储备及融资安排。':''}}</p>
            <small>以归母净利扣除其他权益工具分配为起点，加回折旧摊销，减资本支出与营运资本增加额，加净借款和其他调整。该估算不能代替母公司可分配利润核算。</small>
          </section>
          <section class="panel stack">
            <div class="edge"><h2>{{example?'教学试算':current?'已保存 · v'+current.version:'保存预测版本'}}</h2>
              <button :disabled="pending||cashIncomplete" @click="download">导出 Markdown</button>
            </div>
            <p v-if="cashIncomplete" class="warn">现金流假设尚未填齐，请补全或取消勾选。</p>
            <template v-if="!example">
              <label>实绩和假设来源<textarea rows="3" maxlength="1500" v-model="source" placeholder="请记录资料名称、披露日期、页码及关键判断依据"></textarea></label>
              <div v-if="current" class="edge">
                <small>{{current.manual?'含人工录入实绩':'实绩与本批次一致'}} · {{current.saved_at}}</small>
                <button class="primary" :disabled="pending||current.annual.eps<=0" @click="value">带入估值中心</button>
              </div>
              <p v-if="current&&current.annual.eps<=0" class="muted">每股收益非正，无法带入盈利估值模型。</p>
              <template v-if="!current">
                <label class="check"><input type="checkbox" v-model="confirmed"><span>已核对截止日可用资料、股数口径和预测假设</span></label>
                <p v-if="error" class="warn">{{error}}</p>
                <button class="primary" :disabled="!confirmed||!source.trim()||pending||period>ctx.date||cashIncomplete" @click="save">{{saving?'保存中…':'确认并保存预测'}}</button>
              </template>
            </template>
            <p v-else class="muted">教学数据只能导出带有示例标记的文件。</p>
          </section>
        </template>
        <p v-else-if="pending" class="panel muted">正在计算全年盈利…</p>
        <template v-else-if="missing.length">
          <section class="panel stack idea">
            <div class="edge"><h2>{{year}} 年盈利推演</h2><small>还需核对 {{missing.length}} 项</small></div>
            <div class="flow"><b>{{routes(code)[mode]}}</b> → {{code==='600900'?'售电收入':'分部毛利'}} → {{restNames[quarters]}}净利润 → 全年每股收益</div>
            <p>{{code==='600900'?'水量路径需核实库容变化、等效净水头和损耗。已有售电量时，可直接用售电量和结算电价推算收入。':'按对外销量确认收入，自供矿石和氧化铝按成本结转。请核对报价税率、汇率和库存变化。'}}</p>
            <div class="edge"><small>参数填齐后自动计算，不会调用 DeepSeek。</small><button @click="jump(missing[0])">继续填写</button></div>
          </section>
          <section v-if="!example" class="panel stack">
            <div class="edge"><h2>同期参考</h2><small>截止 {{ctx.date}} · 亿元</small></div>
            <div class="table-wrap"><table aria-label="可见利润表">
              <thead><tr><th>报告期</th><th>营业收入</th><th>合并净利</th><th>归母净利</th></tr></thead>
              <tbody>
                <tr v-for="h in history" :key="h.period"><th>{{h.period}}</th><td>{{num(h.row?.revenue)}}</td><td>{{num(h.row?.net_profit)}}</td><td>{{num(h.row?.profit)}}</td></tr>
                <tr><th>上年{{restNames[quarters]}}</th><td>{{num(lastRemainder('revenue'))}}</td><td>{{num(lastRemainder('net_profit'))}}</td><td>{{num(lastRemainder('profit'))}}</td></tr>
              </tbody>
            </table></div>
            <small>上年剩余期间按年报减同期累计数估算，请核对修订口径。只有日期的公告从下一交易日开始使用，缺失数据留空。</small>
          </section>
        </template>
      </div>
    </div>
  </template>
</fieldset>
</template>

<style scoped>
.setup{gap:14px}
.controls,.workbench{display:grid;gap:18px}
.controls{grid-template-columns:1.1fr .7fr 1.35fr 2.3fr}
.workbench{grid-template-columns:minmax(0, .94fr) minmax(0,1.24fr);align-items:start}
.entry{gap:12px}
.group{border-top:1px solid var(--line)}
.group summary{padding:13px 0;font-weight:600}
.group summary small{float:right}
.group .cols{margin:0 0 18px;gap:14px}
.group label{display:flex;flex-direction:column}
.group label>small{display:block;margin-top:4px}
.condition small{padding-right:8px;white-space:nowrap;flex-shrink:0}
.condition:has(input[aria-invalid=true]){border-color:var(--warn)}
.idea{background:linear-gradient(120deg,#e1f1e6,#fcfff9 78%)}
.flow{color:var(--sea);font-size:15px;line-height:1.9}
.cash strong{display:block;font-size:21px}
@media(max-width:1050px){.controls{grid-template-columns:1fr 1.4fr}.workbench{grid-template-columns:minmax(0,1fr)}}
@media(max-width:650px){.controls{grid-template-columns:1.3fr 1fr;gap:12px}.controls>:nth-child(n+3){grid-column:1/-1}.toggle button{white-space:normal}.group .cols{grid-template-columns:1fr}}
</style>
