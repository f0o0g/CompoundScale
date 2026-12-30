<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,params,type Stock} from './api'
import {historicalTrack,selectedChanges,trialRequest,type Replay,type Trial,type TrackingData,type Field} from './tracking'
import StockPicker from './StockPicker.vue'
import DecisionLog from './DecisionLog.vue'

const props=defineProps<{stocks:Stock[];initial:string;active:boolean;release:string;valuationId?:string}>()
const emit=defineEmits<{trial:[value:Trial];replay:[track:Replay]}>()
const decisions=ref<InstanceType<typeof DecisionLog>>()
const code=ref(props.initial||props.stocks[0]?.code||'')
const data=ref<TrackingData>(),busy=ref(false),error=ref(''),message=ref('')
// Resolve the exact alert version. Never silently redirect an old notification
// to the new binding or expose review controls for an archived assumption.
const wanted=ref(props.valuationId||'')
const archived=computed(()=>!!data.value&&!!wanted.value&&data.value.current?.valuation_id!==wanted.value)
const current=computed(()=>data.value&&archived.value?historicalTrack(data.value,wanted.value):data.value?.current)
const name=computed(()=>props.stocks.find(s=>s.code===code.value)?.name)
const selected=ref<string[]>([]),checked=ref(false),reason=ref('')
const actions:Record<string,string>={bind:'绑定估值',unbind:'解除绑定',confirm:'复核后沿用',observe:'补录经营资料',rebind:'更换估值'}
const issue=computed(()=>{
  if(!current.value||!selected.value.length)return ''
  try{selectedChanges(current.value,selected.value);return ''}
  catch(e){return errorText(e)}
})
function blank(f?:Field){
  return {field:f?.field||'',period:f?.period||'',unit:f?.unit||'',scope:f?.scope||'',
    value:'' as ''|number,source:'',pub:''}
}
const input=ref(blank())
const original=computed(()=>current.value?.fields.find(f=>f.field===input.value.field))
const dirty=computed(()=>!!(reason.value||selected.value.length||JSON.stringify(input.value)!==JSON.stringify(blank(original.value))))
function discard(){
  return !busy.value&&(!dirty.value||window.confirm('将放弃未提交的跟踪输入和试算选择，继续吗？'))
}
function canLeave(){return discard()&&decisions.value?.canLeave()!==false}
function accept(next:TrackingData,reset=true){
  if(next.code!==code.value||next.current&&next.current.code!==code.value)throw new Error('跟踪记录与所选公司不符，请重读。')
  data.value=next
  checked.value=false;selected.value=[]
  if(reset){
    input.value=blank(current.value?.fields[0]);reason.value=''
  }
}
let sequence=0
async function refresh(){
  if(!code.value)return
  const id=++sequence
  busy.value=true;error.value='';message.value=''
  try{
    const next=await api<TrackingData>('/tracking?'+params({code:code.value}))
    if(sequence===id)accept(next)
  }catch(e){if(sequence===id)error.value=errorText(e)}
  finally{if(sequence===id)busy.value=false}
}
function selectCompany(symbol:string,id=''){
  if(symbol===code.value&&id===wanted.value)return true
  if(symbol===code.value?!discard():!canLeave())return false
  wanted.value=id
  code.value=symbol;data.value=undefined
  selected.value=[];checked.value=false;reason.value='';input.value=blank()
  void refresh()
  return true
}
function trialReady(t:Trial){
  if(t.code===code.value&&t.source.valuation_id===current.value?.valuation_id&&
    t.source.revision===data.value?.revision&&JSON.stringify(t.source.change_ids)===JSON.stringify(selected.value))
    selected.value=[]
}
defineExpose({canLeave,selectCompany,trialReady})
watch(()=>[props.active,props.stocks.length,props.release],()=>{
  if(!props.active||busy.value||dirty.value)return
  if(!code.value)code.value=props.initial||props.stocks[0]?.code||''
  void refresh()
},{immediate:true})
watch(selected,()=>checked.value=false)
function pick(field:string){
  const f=current.value?.fields.find(row=>row.field===field)
  input.value=blank(f)
}
async function change(action:'observe'|'confirm'|'unbind'){
  const previous=data.value,t=previous?.current
  if(!t||!previous||busy.value||archived.value)return
  if(action==='unbind'&&!window.confirm('解除这份单财年估值的提醒？将保留原版和复核历史，手填与多年估值提醒继续生效。'))return
  const extra=action==='observe'?input.value:action==='confirm'?{reason:reason.value.trim()}:{}
  busy.value=true;error.value='';message.value=''
  try{
    const next=await api<TrackingData>('/tracking','POST',{action,code:t.code,revision:previous.revision,
      release_id:previous.release_id,valuation_id:t.valuation_id,...extra})
    if(action==='unbind')wanted.value=''
    accept(next,action==='unbind')
    if(action==='observe')input.value=blank(original.value)
    else reason.value=''
    message.value=action==='observe'?'经营资料已核对。请查看差异和适用口径，未生成草稿。':
      action==='confirm'?'已记录复核理由。按最新有效收盘价重新检查，不补发暂停期间的旧价提醒。':'已解除单财年绑定。'
    window.dispatchEvent(new Event('cs-watch-changed'))
  }catch(e){error.value=errorText(e)}
  finally{busy.value=false}
}
function start(){
  if(!checked.value||!data.value||!selected.value.length||issue.value||archived.value)return
  emit('trial',trialRequest(data.value,selected.value))
  checked.value=false
}
function amount(value:string|number|null,unit:string){
  if(value==null||value==='')return '缺资料'
  return (typeof value==='number'?value.toLocaleString('zh-CN',{maximumFractionDigits:8}):value)+(unit?' '+unit:'')
}
function signed(value:number,unit:string){return (value>0?'+':'')+amount(value,unit)}
const levels={buy:'买入观察',review:'减仓复核',exit:'退出复核'}
</script>

<template>
  <div class="stack tracking">
    <fieldset class="stack" :disabled="busy">
      <section class="panel stack">
        <div class="edge">
          <div class="inline">
            <h2>基本面跟踪</h2>
            <StockPicker label="跟踪公司" :stocks="stocks" :model-value="code" :disabled="busy" @update:model-value="selectCompany"/>
          </div>
          <div class="inline">
            <small v-if="data&&!archived">已核对至 {{data.date}} 收盘</small>
            <button @click="discard()&&refresh()"><Ico name="refresh"/>重新读取</button>
          </div>
        </div>
        <p v-if="busy" role="status" class="muted">正在核对估值与披露…</p>
        <p v-if="error" class="notice" role="alert">{{error}}</p>
        <p v-if="message" class="proof" role="status">{{message}}</p>
        <div v-if="archived" class="notice edge">
          <span>{{current?'正在查看提醒关联的旧估值，记录截至解除绑定时。':'未找到这条提醒对应的旧估值，请核对原记录。'}}</span>
          <button @click="selectCompany(code)">查看当前跟踪</button>
        </div>
        <template v-if="current">
          <div class="edge">
            <div>
              <div class="inline"><strong>{{name||code}} · {{current.share_class}} 股 · {{current.target_year}} 财年</strong>
                <span :class="current.pending?'demo':'tag'">{{archived?'历史版本 · 只读':current.invalid?'待复核 · 需换版':current.pending?'待复核 · 价格提醒暂停':'跟踪中'}}</span>
              </div>
              <p class="muted">估值日 {{current.date}}　目标日 {{current.target_date}}　起点 {{current.period}}</p>
            </div>
            <div class="inline">
              <button @click="emit('replay',current)">回放原估值 <Ico name="arrow"/></button>
              <button v-if="!archived" class="text" @click="change('unbind')">解除绑定</button>
            </div>
          </div>
          <div class="limits" :class="{paused:current.pending}">
            <div v-for="(label,k) in levels" :key="k">
              <span>{{label}}价（元）</span>
              <b>{{current[k]==null?'—':num(current[k],4)}}</b>
              <small v-if="k==='buy'&&current[k]==null">缺悲观约束，未设上限</small>
              <small v-else-if="archived">历史价格</small>
              <small v-else-if="current.pending">已暂停</small>
              <small v-else-if="current.active.includes(k)">已触及</small>
            </div>
          </div>
          <small>估值 {{current.valuation_id}}　绑定于 {{current.bound_at}}　原行情批次 {{current.release_id}}</small>
          <p v-if="current.pending&&!archived" class="notice">
            {{current.invalid?'旧价已失效，须另存有效估值并改绑。':'请核对下列变化。仅在确认原依据仍适用时才沿用旧版。'}}
            已读不会恢复提醒，独立手填和多年估值仍按各自条件检查。
          </p>
        </template>
        <p v-else-if="data&&!archived" class="proof">这家公司尚未绑定单财年估值。在「估值中心 → 单财年估值 → 版本与复盘」选择已确认的预测，查看并回放估值，再点「绑定单财年提醒」。</p>
      </section>
      <section v-if="current" class="panel stack">
        <div class="edge"><h2>依据变化 · {{current.changes.length}} 项</h2>
          <small>差异按新值减原值计算。观点和自由文本请本人核对。</small>
        </div>
        <details v-if="current.fields.length&&!archived">
          <summary>补录经营资料</summary>
          <form class="stack observation" @submit.prevent="change('observe')">
            <div class="cols">
              <label>原假设<select :value="input.field" @change="pick(($event.target as HTMLSelectElement).value)">
                <option v-for="f in current.fields" :key="f.field" :value="f.field">{{f.label}} · {{f.period}}</option>
              </select></label>
              <label>披露值<input type="number" step="any" required v-model.number="input.value" placeholder="缺资料请勿填零"></label>
              <label>披露期间<input required v-model.trim="input.period" placeholder="2025-10~2025-12 或 2025-10"></label>
              <label>披露单位<input required v-model.trim="input.unit" maxlength="60"></label>
              <label>业务范围及含税口径<input required v-model.trim="input.scope" maxlength="200"></label>
              <label>公布时间（北京时间）<input required v-model.trim="input.pub" placeholder="2025-12-25 或 2025-12-25 14:35:00"></label>
            </div>
            <label>出处与原文位置<input v-model.trim="input.source" required placeholder="例如公告名称、页码或表名"></label>
            <p v-if="original" class="proof">原假设为 {{original.period}} · {{amount(original.value,original.unit)}} · {{original.scope}}</p>
            <small>请按原文修改期间、单位和口径。单月用 YYYY-MM，跨月用 YYYY-MM~YYYY-MM。只有公布日期的资料从下一交易日可见。</small>
            <button type="submit" class="primary" :disabled="!input.source||!input.pub||input.value===''">保存并核对变化</button>
          </form>
        </details>
        <p v-if="!current.changes.length" class="muted">尚未发现新变化。系统按交易日检查财报、更正、股本与派息。</p>
        <template v-else>
          <article class="change" v-for="c in current.changes.slice().reverse()" :key="c.id">
            <div class="edge">
              <label class="check">
                <input v-if="!archived" v-model="selected" type="checkbox" :value="c.id">
                <span><b>{{c.label}}</b>　{{c.period}}<template v-if="!archived"> · {{c.field?'试填基准假设':'纳入人工核对'}}</template></span>
              </label>
              <span :class="c.impact?'demo':'tag'">{{c.invalid?'旧价失效':c.impact?'影响估值':'参考资料'}}</span>
            </div>
            <div class="figures">
              <div><small>原值</small><b>{{amount(c.old,c.old_unit||c.unit)}}</b></div>
              <div><small>新值</small><b>{{amount(c.value,c.unit)}}</b></div>
              <div><small>差异</small><b>{{c.delta==null?'—':signed(c.delta,c.unit)}}</b></div>
              <div><small>变动幅度</small><b>{{c.pct==null?'—':signed(c.pct,'%')}}</b></div>
            </div>
            <details v-if="c.details&&c.details.length>1">
              <summary>同一披露的其他变化 · {{c.details.length-1}} 项</summary>
              <p v-for="d in c.details.slice(1)" :key="d.label">
                {{d.label}}　{{amount(d.old,d.unit)}} → {{amount(d.value,d.unit)}}
                <template v-if="d.delta!=null"> · 差异 {{signed(d.delta,d.unit)}}</template>
                <template v-if="d.pct!=null"> · {{signed(d.pct,'%')}}</template>
                <span v-if="d.missing" class="warn">　{{d.missing}}</span>
              </p>
            </details>
            <p v-if="c.old_scope" class="muted">原口径 {{c.old_period}} · {{c.old_scope}}　新口径 {{c.period}} · {{c.scope}}</p>
            <p v-if="c.missing" class="warn">{{c.missing}}</p>
            <p>{{c.affected}}</p>
            <small>来源 {{c.source||'待核'}}　公布 {{c.pub||'待核'}}　发现于 {{c.detected_on}} · {{c.release_id}}</small>
          </article>
          <details>
            <summary>其余假设与原口径</summary>
            <p v-for="f in current.fields" :key="f.field">{{f.label}}　{{amount(f.value,f.unit)}}　{{f.period}} · {{f.scope}}</p>
            <button class="text" @click="emit('replay',current)">回放完整假设与原估值</button>
          </details>
          <div v-if="!archived" class="proof">
            <p>勾选要核对的变化。仅同口径、能直接替换的数字会试填。新草稿使用最新交易日，其他情景、股本和分红请逐项核对。</p>
            <p v-if="issue" role="alert" class="warn">{{issue}}</p>
            <label class="check"><input type="checkbox" v-model="checked" :disabled="!selected.length||!!issue">已核对其余假设，准备创建独立试算草稿</label>
            <button class="primary" :disabled="!checked||!selected.length||!!issue" @click="start">发起试算 · {{selected.length}} 项 <Ico name="arrow"/></button>
          </div>
        </template>
        <form v-if="current.pending&&!current.invalid&&!archived" class="stack retain" @submit.prevent="change('confirm')">
          <label>原估值仍有效的理由<textarea v-model="reason" rows="2" required placeholder="说明已核对的变化及其不影响原估值的原因"></textarea></label>
          <button type="submit" :disabled="!reason.trim()">确认沿用原估值并恢复提醒</button>
        </form>
      </section>
      <section v-if="data&&(data.actions.length||data.history.length)" class="panel">
        <details>
          <summary>绑定与复核历史 · {{data.actions.length}} 条操作</summary>
          <div v-for="t in data.history.slice().sort((a,b)=>b.bound_at.localeCompare(a.bound_at))" :key="t.valuation_id+t.bound_at" class="edge change">
            <span>{{t.target_year}} 财年 · {{t.date}} 估值 · {{t.valuation_id}}</span>
            <div class="inline">
              <button class="text" @click="selectCompany(code,t.valuation_id)">查看历史依据</button>
              <button @click="emit('replay',t)">回放旧版</button>
            </div>
            <div v-if="t.changes.length" class="muted">
              <p v-for="c in t.changes" :key="c.id">{{c.label}} · {{c.affected}}　{{c.source}}　{{c.pub}}</p>
            </div>
          </div>
          <div v-for="(a,i) in data.actions.slice().reverse()" :key="i" class="change">
            <b>{{actions[a.action]||a.action}}</b>　<small>{{a.created_at}} · {{a.valuation_id}}</small>
            <p v-if="a.reason">{{a.reason}}</p>
          </div>
        </details>
      </section>
    </fieldset>
    <DecisionLog v-if="code" ref="decisions" :code="code" :active="active" :valuation-id="current?.valuation_id"
      @replay="emit('replay',$event)"/>
  </div>
</template>

<style scoped>
.tracking{overflow-wrap:anywhere}
.limits,.figures{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:16px}
.limits{background:var(--deep);color:#d8f2e6;border-radius:10px;padding:16px 20px;font-size:13px}
.limits small{color:inherit}
.limits b,.figures b{display:block}
.limits b{font-size:22px;color:white}
.limits.paused{color:#775322;background:#fff5e3}
.limits.paused b{color:#795021}
.figures{grid-template-columns:repeat(4,minmax(0,1fr));margin:7px 0 12px}
.figures b{font-size:16px}
.observation{margin-top:15px;gap:12px}
.change,.retain{border-top:1px solid var(--line);padding-top:12px}
.change p{margin:4px 0}
details .change{margin-top:10px}
@media(max-width:600px){
 .figures{grid-template-columns:1fr 1fr;gap:8px}
 .observation .cols{grid-template-columns:1fr}
 .limits{gap:8px;padding:10px;font-size:12px}
 .limits b{font-size:16px}
 .tracking button{white-space:normal}
}
</style>
