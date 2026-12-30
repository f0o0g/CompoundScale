<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {num} from './api'
import {routes} from './industry'
import {actions,addShareChange,canAdopt,cases,choose,compatible,copy,decision,fields,labels,needsRemainingMonths,operatingConflict,switchMethod,unlistedPayments,windowName,
  type Context,type Draft,type Analysis,type Case,type Method} from './fiscal'
const props=defineProps<{context:Context;draft:Draft;original?:Draft;ai?:Analysis;readonly:boolean}>()
const emit=defineEmits<{removed:[scenario:Case]}>()
const scenario=ref<Case>('base')
const x=computed(()=>props.draft.scenarios[scenario.value]!)
const baseConflict=computed(()=>!!operatingConflict(props.context,props.draft,['base']))
const announced=computed(()=>unlistedPayments(props.context,x.value))
function addAnnouncements(){
  const existing=x.value.dividends??=[]
  existing.push(...announced.value)
}
watch(()=>props.draft,()=>scenario.value='base')
const form=computed(()=>fields(props.context,x.value))
const groups=computed(()=>Array.from(new Set(form.value.map(f=>f.group))).map(name=>({name,items:form.value.filter(f=>f.group===name)})))
const suggestions=computed(()=>Object.fromEntries((props.ai?.suggestions||[]).filter(i=>i.scenario===scenario.value).map(i=>[i.field,i])))
const row=(key:string)=>props.draft.review[scenario.value+'.'+key]
const current=(key:string)=>decision(props.draft,scenario.value,key)
const original=(key:string)=>props.original?.scenarios[scenario.value]?.[key]
function delta(key:string){
  const old=suggestions.value[key]?.value??original(key),v=x.value[key]
  return typeof old==='number'&&typeof v==='number'?num(v-old,4):'—'
}
function route(e:Event){
  const sel=e.target as HTMLSelectElement,path=sel.value
  sel.value=x.value.method==='industry'?String(x.value.mode):x.value.method
  if((Object.keys(x.value).some(k=>!['method','mode'].includes(k))||Object.keys(props.draft.review).some(k=>k.startsWith(scenario.value+'.')))&&
    !window.confirm('切换计算路径会移除不适用的输入和审查记录。共用字段保留，已采纳的建议需重新说明理由。继续吗？'))return
  const industry=Number.isInteger(Number(path))
  switchMethod(props.context,props.draft,scenario.value,industry?'industry':path as Method,industry?Number(path):0)
}
function addScenario(s:Case,duplicate:boolean){
  const d=props.draft,b=d.scenarios.base
  d.scenarios[s]=duplicate?copy(b):{method:b.method,mode:b.mode}
  if(duplicate)for(const [key,v] of Object.entries(d.review)){
    if(!key.startsWith('base.'))continue
    const k=key.slice(5)
    if(b[k]!=null)d.review[s+'.'+k]={action:'manual',locked:false,evidence_ids:[...v.evidence_ids],reason:'复制基准情景，待独立核对'}
  }
  scenario.value=s
}
function removeScenario(s:Case){
  if(s==='base'||!window.confirm('移除'+labels[s]+'情景、对应审查记录和试填 PE？'))return
  scenario.value='base'
  delete props.draft.scenarios[s]
  for(const key of Object.keys(props.draft.review))if(key.startsWith(s+'.'))delete props.draft.review[key]
  emit('removed',s)
}
function edit(key:string,e:Event){
  const el=e.target as HTMLInputElement,v=el.valueAsNumber
  choose(props.draft,scenario.value,key,!Number.isFinite(v)?'clear':suggestions.value[key]?'edit':'manual',Number.isFinite(v)?v:'')
}
function explain(key:string,e:Event){
  const reason=(e.target as HTMLInputElement).value
  current(key).reason=reason
  if(key==='eps_override')x.value.eps_reason=reason
}
function addDividend(){
  const rows=x.value.dividends??=[]
  let id=rows.length+1
  while(rows.some(r=>r.id===String(id)))id++
  rows.push({id:String(id),share_class:'A',year:props.context.target_year,status:'forecast',amount:'',shares_yi:'',ex_date:'',pay_date:''})
}
function requiredRef(key:string,id:string){
  return row(key)?.action==='adopt'&&suggestions.value[key]?.refs.some(r=>r.id===id)
}
function refs(key:string,id:string,e:Event){
  if(requiredRef(key,id))return
  const d=current(key)
  if((e.target as HTMLInputElement).checked)d.evidence_ids.push(id)
  else d.evidence_ids=d.evidence_ids.filter(k=>k!==id)
}
</script>
<template>
  <section class="panel stack">
    <div class="edge"><h2>{{context.target_year}} 财年 · {{readonly?'已确认假设':'核对预测假设'}}</h2>
      <div class="toggle" role="group" aria-label="情景选择">
        <button v-for="s in cases" :key="s" :aria-pressed="scenario===s" :disabled="readonly&&!draft.scenarios[s]"
          @click="draft.scenarios[s]?scenario=s:addScenario(s,false)">{{labels[s]}}{{!readonly&&!draft.scenarios[s]?' ＋':''}}</button>
      </div>
    </div>
    <div class="edge">
      <label>计算路径
        <select :disabled="readonly" :value="x.method==='industry'?String(x.mode):x.method" @change="route">
          <option value="margin">营收 × 净利率</option><option value="detail">营收与成本费用明细</option>
          <option v-for="(_,i) in context.modes" :value="i" :key="i">{{routes(context.code)[i]}}</option>
        </select>
      </label>
      <div v-if="!readonly" class="inline">
        <template v-if="scenario==='base'">
          <button v-for="s in cases.filter(k=>!draft.scenarios[k])" :key="s" :disabled="baseConflict" @click="addScenario(s,true)">复制到{{labels[s]}}</button>
        </template>
        <button v-else @click="removeScenario(scenario)">移除{{labels[scenario]}}情景</button>
      </div>
    </div>
    <p class="proof">收入、成本和利润只填{{windowName(context.period)}}。{{context.period.endsWith('12-31')?'上年数字仅作对照。':'年初至报告期末的累计实绩由系统另行计入。'}}百分数填 11 表示 11%，无发生额填 0，未知留空。</p>
    <div class="inline muted">
      <span>起点原表 · {{context.period}}</span><span>营收 {{num(context.actual.revenue,4)}} 亿元</span>
      <span>归母 {{num(context.actual.profit,4)}} 亿元</span><span>EPS {{num(context.actual.eps,4)}} 元</span>
    </div>
    <p v-if="ai&&!compatible(x,ai)" class="notice">建议来自其他计算路径，本情景不能直接采纳。</p>
    <div :key="scenario+x.method+x.mode">
      <details v-for="(group,i) in groups" :key="group.name" class="group" :open="i===0||group.name==='全年每股口径'">
        <summary>{{group.name}}　<small>{{group.items.filter(f=>typeof x[f.key]==='number').length}} / {{group.items.length}} 项有值</small></summary>
        <div v-for="f in group.items" :key="f.key" class="entry">
          <div class="line">
            <div class="title"><b>{{f.key==='shares_yi'&&x.share_changes?.length?'年初普通股数':f.label}}</b> · {{f.unit}}
              <small v-if="f.help">{{f.help}}</small>
            </div>
            <small>原稿<b>{{original(f.key)??'—'}}</b></small>
            <small>AI 建议<b>{{suggestions[f.key]?.value??'—'}}</b></small>
            <label>采用值<input type="number" step="any" :min="f.min" :max="f.max" :aria-label="labels[scenario]+f.label"
              :value="x[f.key]" :disabled="readonly||row(f.key)?.locked" @input="edit(f.key,$event)" placeholder="待填"></label>
            <small>差异<b>{{delta(f.key)}}</b></small>
            <div class="inline tools">
              <span class="tag" v-if="row(f.key)">{{actions[row(f.key).action]}}</span>
              <template v-if="!readonly">
                <button v-if="suggestions[f.key]&&ai" :disabled="row(f.key)?.locked||!compatible(x,ai)||!canAdopt(x,suggestions[f.key])||suggestions[f.key].unit!==f.unit"
                  @click="choose(draft,scenario,f.key,'adopt','',suggestions[f.key])">采纳</button>
                <button v-if="suggestions[f.key]" :disabled="row(f.key)?.locked" @click="choose(draft,scenario,f.key,'reject')">拒绝</button>
                <button class="text" :disabled="row(f.key)?.locked" @click="choose(draft,scenario,f.key,'clear')">清空</button>
                <label class="check"><input type="checkbox" :checked="row(f.key)?.locked" @change="current(f.key).locked=($event.target as HTMLInputElement).checked">锁定</label>
              </template>
              <small v-else-if="row(f.key)?.locked">已锁定</small>
            </div>
          </div>
          <p v-if="f.key==='shares_yi'&&x.share_changes?.length&&suggestions[f.key]" class="warn">已列股本变动，请核对年初股数。AI 建议为全年加权平均数，不能直接采纳。</p>
          <p v-if="suggestions[f.key]&&needsRemainingMonths(x,f.key)" class="warn">已单列实际月份，AI 建议覆盖整个待估期。请只填剩余月份的数值，并说明修改理由。</p>
          <p v-if="!readonly&&row(f.key)?.locked&&row(f.key)?.action==='edit'&&!row(f.key)?.reason.trim()" class="warn">请先解除锁定，核对保留值并填写修改理由。</p>
          <label v-if="row(f.key)?.action==='edit'||(f.key==='eps_override'&&x[f.key]!=null)||row(f.key)?.reason" class="why">
            修改理由<input :value="row(f.key)?.reason" :disabled="readonly||row(f.key)?.locked" @input="explain(f.key,$event)">
          </label>
          <details class="trace">
            <summary>证据与判断{{suggestions[f.key]&&suggestions[f.key].status!=='valid'?' · 建议待核':''}} · {{row(f.key)?.evidence_ids.length||0}} 条</summary>
            <div v-if="suggestions[f.key]" class="proof">
              <p>{{suggestions[f.key].period}} · {{suggestions[f.key].reason}}</p>
              <p>反证　{{suggestions[f.key].counter||'未提供'}}</p><p>失效条件　{{suggestions[f.key].invalid_if||'未提供'}}</p>
              <p v-for="r in suggestions[f.key].refs" :key="r.id">{{r.id}}　{{r.quote}}</p>
              <p v-for="err in suggestions[f.key].errors" :key="err" class="warn">{{err}}</p>
            </div>
            <label v-if="!readonly" class="why">采用依据<input :value="row(f.key)?.reason" :disabled="row(f.key)?.locked" @input="explain(f.key,$event)"></label>
            <div class="parts">
              <label v-for="card in context.cards.filter(c=>!['missing','na'].includes(c.status)&&(!readonly||row(f.key)?.evidence_ids.includes(c.id)))" :key="card.id" class="check">
                <input type="checkbox" :disabled="readonly||row(f.key)?.locked||requiredRef(f.key,card.id)" :checked="row(f.key)?.evidence_ids.includes(card.id)" @change="refs(f.key,card.id,$event)">
                <span>{{card.title}} · {{card.body}}</span>
              </label>
            </div>
          </details>
        </div>
      </details>
    </div>
    <small>差异按采用值减去 AI 建议计算。无建议时与复制前的原稿比较。</small>
    <fieldset class="stack" :disabled="readonly">
      <details :open="!!x.share_changes?.length"><summary>股本变动 · {{x.share_changes?.length||0}} 次</summary>
        <p>有变动时，将上方普通股数改填年初数。每次变动按实际在外天数加权，回购填负值。</p>
        <div v-for="(change,i) in x.share_changes" :key="i" class="inline">
          <label>生效日<input type="date" v-model="change.date"></label>
          <label>增减（亿股）<input type="number" step="any" v-model.number="change.delta"></label>
          <button v-if="!readonly" @click="x.share_changes?.splice(i,1)">移除</button>
        </div>
        <button v-if="!readonly" @click="addShareChange(draft,scenario)">添加股本变动</button>
      </details>
      <details :open="!!x.dividends?.length||!!announced.length"><summary>逐笔分红与收息权 · {{x.dividends?.length||0}} 笔</summary>
        <p>{{context.target_year}} 财年 · 只计税前现金额，每笔单独填写参与股数。若已填全年总额，可留一笔预测金额为空推算余款。</p>
        <button v-if="!readonly&&announced.length" @click="addAnnouncements">补入已核的 A 股派息 · {{announced.length}} 笔</button>
        <div v-for="(cash,i) in x.dividends" :key="i" class="entry stack">
          <div class="cols four">
            <label>事件编号<input v-model.trim="cash.id"></label>
            <label>股类<select v-model="cash.share_class"><option>A</option><option>H</option></select></label>
            <label>实施状态<select v-model="cash.status"><option value="paid">已实施</option><option value="announced">已公告待实施</option><option value="forecast">预测余款</option></select></label>
            <label>现金额（亿元）<input type="number" min="0" step="any" v-model.number="cash.amount"></label>
            <label>参与股数（亿股）<input type="number" min="0" step="any" v-model.number="cash.shares_yi"></label>
            <label>除息日<input type="date" v-model="cash.ex_date"></label>
            <label>预计到账日<input type="date" v-model="cash.pay_date"></label>
            <label>新买入者收息权<select v-model="cash.entitled"><option :value="undefined">按日期判断</option><option :value="true">享有</option><option :value="false">不享有</option></select></label>
          </div>
          <button v-if="!readonly" @click="x.dividends?.splice(i,1)">移除此笔</button>
        </div>
        <div class="edge"><button v-if="!readonly" @click="addDividend">添加分红事件</button>
          <label class="check"><input type="checkbox" v-model="x.all_classes">所有股类及批次均已列全</label>
        </div>
      </details>
      <label>预测备注<textarea v-model="draft.note" rows="2" placeholder="记录假设、缺口和后续需核实的资料"></textarea></label>
    </fieldset>
  </section>
</template>
<style scoped>
.toggle{width:min(100%,305px);margin:0}
.group{background:white;border-top:1px solid var(--line);padding:12px 0;border-radius:0}
.entry{border-top:1px dashed var(--line);padding:10px 0}
summary+.entry,.group>summary{margin-top:6px}
.group>summary{font-size:15px;margin-bottom:8px}
.line{display:grid;grid-template-columns:2fr .8fr .8fr 1.15fr .85fr 1.8fr;gap:12px;align-items:center}
.line small,.line small b{display:block}
.line small b{color:var(--ink);font-size:14px}
.line .tools{gap:6px;justify-content:flex-end}
.tools button{padding:4px 7px;font-size:12px;min-height:32px}
.trace{background:none;padding:4px 0 0}
.trace summary{font-size:12px;font-weight:400}
.why{display:flex;align-items:baseline;gap:10px}
.why input{flex:1;min-height:34px;padding:5px}
p,.entry .inline,details>button{margin-top:8px}
@media(max-width:900px){.line{grid-template-columns:1fr 1fr 1.4fr 1fr}.title,.tools{grid-column:1/-1}.line .tools{justify-content:start}.line input{padding-inline:5px}}
@media(max-width:500px){.entry .cols{grid-template-columns:1fr}.line{gap:6px}}
</style>
