<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,params} from './api'
import {requestId} from './fiscal'
import {stances} from './lens'
import type {Replay} from './tracking'

const props=defineProps<{code:string;active:boolean;valuationId?:string}>()
const emit=defineEmits<{replay:[record:Replay]}>()
const actions={watch:'继续观察',hold:'继续持有',pass:'放弃',buy:'买入',sell:'卖出'}
const timings={simulation:'历史模拟',backfill:'补录',contemporary:'当日记录'}
type Action=keyof typeof actions
interface Valuation {
  id:string;code:string;date:string;target_year:number;target_date:string;target_price:number;buy_limit:number|null
  release_id:string;forecast_id:string;saved_at:string;share_class:string
}
interface Opinion {
  id:string;skill_name:string;revision:number;cutoff:string;mode:string;stance:keyof typeof stances
  conclusion:string;next:string;saved_at:string;release_id:string
}
interface Trade {id:string;date:string;kind:'buy'|'sell';shares:number;price_fen:number;fee_fen:number;amount_fen:number}
interface Report {
  period:string;pub:string;profit:number|null;revenue:number|null;verified:boolean;cancelled:boolean
  sources:string[];conflicts:Record<string,boolean>
}
interface Decision {
  id:string;action:Action;date:string;recorded_at:string;timing:keyof typeof timings;backfilled:boolean;late_source:boolean
  reason:string;counter:string;next:string;check_date:string;judgment:string;annual_period?:string;release_id:string
  valuation:Valuation;conclusion:Opinion|null;transaction:Trade|null;transaction_status?:string
}
interface Archive {
  code:string;revision:string;release_id:string;today:string;date:string;valuations:Valuation[]
  conclusions:Opinion[];transactions:Trade[];decisions:Decision[];reports:Report[]
}
const blank=()=>({action:'watch' as Action,date:'',valuation_id:'',opinion:'',judgment:'',reason:'',counter:'',next:'',
  check_date:'',transaction_id:'',simulated:false})
const book=ref<Archive>(),form=ref(blank()),period=ref(''),initial=ref('')
const editing=ref(false),loading=ref(false),saving=ref(false),issue=ref(''),message=ref('')
const quotes=computed(()=>book.value?.valuations.slice().reverse()||[])
const quote=computed(()=>quotes.value.find(q=>q.id===form.value.valuation_id))
const opinions=computed(()=>book.value?.conclusions.slice().reverse()||[])
const opinionId=(v:Opinion)=>v.id+'-'+v.revision
const opinion=computed(()=>opinions.value.find(v=>opinionId(v)===form.value.opinion))
const trades=computed(()=>book.value?.transactions.filter(e=>e.kind===form.value.action&&e.date>=form.value.date)||[])
const periods=computed(()=>[...new Set(book.value?.reports.map(r=>r.period))])
const records=computed(()=>book.value?.decisions.filter(d=>!period.value||d.annual_period===period.value)||[])
const reports=computed(()=>book.value?.reports.filter(r=>r.period===period.value)||[])
const stamp=computed(()=>JSON.stringify(form.value))
const dirty=computed(()=>editing.value&&initial.value!==stamp.value)
const canTrade=computed(()=>!form.value.simulated&&['buy','sell'].includes(form.value.action))
let serial=0,token=''
function canLeave(){
  return !saving.value&&(!dirty.value||window.confirm('本次决定尚未保存，确定放弃吗？'))
}
defineExpose({canLeave})
function start(){
  const bound=quotes.value.find(q=>q.id===props.valuationId)
  form.value={...blank(),date:book.value!.today,valuation_id:bound?.id||(quotes.value.length===1?quotes.value[0].id:'')}
  initial.value=stamp.value
  message.value='';issue.value='';token=requestId();editing.value=true
}
function cancel(){
  if(canLeave()){editing.value=false;issue.value=''}
}
async function load(){
  const id=++serial
  loading.value=true;issue.value='';message.value=''
  try{
    const fresh=await api<Archive>('/decisions?'+params({code:props.code}))
    if(id!==serial)return
    book.value=fresh
    if(!periods.value.includes(period.value))period.value=''
    if(editing.value){
      // Refresh the offered references without discarding the owner's text.
      form.value.transaction_id=''
      token=requestId()
      message.value='已更新可选记录，请再次核对估值、原判断和可选流水。'
    }
  }catch(e){if(id===serial)issue.value=errorText(e)}
  finally{if(id===serial)loading.value=false}
}
watch(()=>[props.code,props.active] as const,([code,active],old)=>{
  if(code!==old?.[0]){
    ++serial;book.value=undefined;period.value='';editing.value=false
    loading.value=false;saving.value=false;issue.value='';message.value=''
  }
  if(code&&active&&!saving.value&&!editing.value)void load()
},{immediate:true})
watch(()=>[form.value.action,form.value.date,form.value.simulated],()=>{form.value.transaction_id=''})
watch(stamp,()=>{token=requestId()},{flush:'sync'})
async function save(){
  const b=book.value,v=opinion.value
  if(!b||saving.value||loading.value||b.code!==props.code)return
  const id=++serial
  saving.value=true;message.value='';issue.value=''
  try{
    const {opinion:source,...body}=form.value
    if(!quote.value||source&&!v)throw Error('请重新核对所选估值和个人结论。')
    const result=await api<Archive>('/decisions','POST',{...body,code:b.code,release_id:b.release_id,revision:b.revision,
      request_id:token,judgment:v?'':body.judgment,run_id:v?.id||'',verdict_revision:v?.revision})
    if(id!==serial)return
    book.value=result;editing.value=false;period.value=''
    message.value='已记入私人决策记录，原判断与实际流水保持不变。'
  }catch(e){if(id===serial)issue.value=errorText(e)}
  finally{if(id===serial)saving.value=false}
}
function transaction(e:Trade){
  return e.date+' · '+actions[e.kind]+' '+e.shares+' 股 × '+num(e.price_fen/100)+' 元 · 费用 '+num(e.fee_fen/100)+' 元'
}
function price(q:Valuation){
  return q.target_year+' 财年 · '+q.share_class+' 股 · '+q.date+' 估值 · 目标价 '+num(q.target_price)+' 元 · '+q.id.slice(0,8)
}
function replay(q:Valuation){
  if(q.code!==props.code)return
  emit('replay',{code:q.code,date:q.date,release_id:q.release_id,forecast_id:q.forecast_id,valuation_id:q.id})
}
</script>

<template>
  <section class="panel stack decisions" aria-label="私人决策记录">
    <div class="edge">
      <div><h2>决策记录</h2><small>仅本人可见。每次另存一条，不会发布笔记或生成交易。</small></div>
      <div class="inline">
        <button :disabled="loading||saving" class="text" @click="load">{{loading?'读取中…':'刷新记录'}}</button>
        <button v-if="!editing" :disabled="!quotes.length||loading" class="primary" @click="start">记录决定</button>
      </div>
    </div>
    <p v-if="issue" class="notice" role="alert">{{issue}}</p>
    <p v-if="message" class="proof" role="status">{{message}}</p>
    <template v-if="book">
      <p v-if="!quotes.length" class="muted">在估值中心保存一份已确认的单财年估值后，即可记录判断。继续观察、放弃或持有都可以不关联成交。</p>
      <form v-if="editing" @submit.prevent="save">
        <fieldset :disabled="saving||loading" class="stack">
          <label>关联单财年估值
            <select v-model="form.valuation_id" required>
              <option disabled value="">请选择已确认的版本</option>
              <option v-for="q in quotes" :key="q.id" :value="q.id">{{price(q)}}</option>
            </select>
          </label>
          <small v-if="quote">目标日 {{quote.target_date}}　买入上限 {{quote.buy_limit==null?'缺失':num(quote.buy_limit)+' 元'}}　保存于 {{quote.saved_at}}</small>
          <div class="fields">
            <label>决定日期<input v-model="form.date" type="date" :min="quote?.date" :max="book.today" required></label>
            <label>本人决定<select v-model="form.action">
              <option v-for="(label,key) in actions" :key="key" :value="key">{{label}}</option>
            </select></label>
          </div>
          <div class="inline">
            <label class="sim"><input type="checkbox" v-model="form.simulated"> 历史模拟</label>
            <small v-if="form.date&&form.date<book.today">早于今天的决定将标为补录，另存实际录入时间。</small>
            <small v-if="form.simulated">模拟记录不关联实际成交流水。</small>
          </div>
          <label>原判断来源<select v-model="form.opinion">
            <option value="">本人手填</option>
            <option v-for="v in opinions" :key="opinionId(v)" :value="opinionId(v)" :disabled="v.cutoff>form.date">
              {{v.skill_name}} · {{v.cutoff}} · {{stances[v.stance]}} · v{{v.revision}} · {{v.saved_at}}
            </option>
          </select></label>
          <div v-if="opinion" class="proof">
            <p>{{opinion.conclusion}}</p><small v-if="opinion.next">原核验条件　{{opinion.next}}</small>
            <span v-if="opinion.mode==='mock'" class="demo">原研究为本地演练</span>
          </div>
          <label v-else>原判断<textarea v-model.trim="form.judgment" required rows="2" maxlength="3000" placeholder="当时如何看待这家公司？"></textarea></label>
          <p v-if="form.date&&[quote?.saved_at,opinion?.saved_at].some(s=>s&&s.slice(0,10)>form.date)" class="notice">所选依据晚于决定日保存，将标明事后关联。</p>
          <div class="fields">
            <label>{{canTrade?'决定理由':'决定与未成交理由'}}<textarea v-model.trim="form.reason" required rows="3" maxlength="3000" placeholder="为什么选择这一行动？"></textarea></label>
            <label>反证<textarea v-model.trim="form.counter" required rows="3" maxlength="3000" placeholder="哪些事实可能推翻原判断？"></textarea></label>
            <label>下次核验条件<textarea v-model.trim="form.next" required rows="2" maxlength="1500" placeholder="例　年报披露后核对全年售电量"></textarea></label>
            <label>计划复核日（可选）<input v-model="form.check_date" type="date" :min="form.date"></label>
          </div>
          <label v-if="canTrade">实际流水（可选）<select v-model="form.transaction_id">
            <option value="">暂不关联</option>
            <option v-for="e in trades" :value="e.id" :key="e.id">{{transaction(e)}} · {{e.id.slice(0,8)}}</option>
          </select></label>
          <div class="inline">
            <button class="primary" type="submit">{{saving?'保存中…':'保存私人决定'}}</button>
            <button type="button" @click="cancel">取消</button>
          </div>
        </fieldset>
      </form>
      <div v-if="periods.length" class="stack">
        <label>从年报回看原判断<select v-model="period">
          <option value="">全部决定（{{book.decisions.length}}）</option>
          <option v-for="p in periods" :key="p" :value="p">{{p.slice(0,4)}} 年报</option>
        </select></label>
        <div v-if="period" class="proof">
          <small>截至 {{book.date}} 收盘的披露，按时间倒序列出。以下实绩与当时判断分开保存。</small>
          <p v-for="r in reports" :key="r.pub">
            <b>{{r.pub}}</b> · {{r.cancelled?'已撤销':Object.keys(r.conflicts).length?'来源冲突':r.verified?'已核验':'待核验'}}
            <template v-if="!r.cancelled"> · 营收 {{num(r.revenue)}} 亿元 · 归母净利润 {{num(r.profit)}} 亿元</template>
            <br><small>来源　{{r.sources.filter(Boolean).join(' / ')||'未标明'}}</small>
          </p>
        </div>
      </div>
      <article v-for="d in records" :key="d.id" class="stack">
        <div class="edge">
          <strong>{{d.date}}　{{actions[d.action]}}</strong>
          <div class="inline">
            <span class="tag">{{timings[d.timing]}}{{d.timing==='simulation'&&d.backfilled?' · 补录':''}}</span>
            <small>录入于 {{d.recorded_at}}</small>
          </div>
        </div>
        <p v-if="d.late_source" class="warn">存在事后关联的估值或原判断。</p>
        <dl>
          <dt>原判断</dt><dd>{{d.judgment}}</dd>
          <dt>理由</dt><dd>{{d.reason}}</dd>
          <dt>反证</dt><dd>{{d.counter}}</dd>
          <dt>下次核验</dt><dd>{{d.next}} <b v-if="d.check_date"> · {{d.check_date}}</b></dd>
          <dt>实际流水</dt><dd>{{d.transaction?transaction(d.transaction)+' · '+d.transaction_status:'未关联'}}</dd>
        </dl>
        <details>
          <summary>{{price(d.valuation)}}</summary>
          <p>目标日 {{d.valuation.target_date}}　买入上限 {{d.valuation.buy_limit==null?'缺失':num(d.valuation.buy_limit)+' 元'}}</p>
          <p>估值 {{d.valuation.id}}　预测 {{d.valuation.forecast_id}}　行情 {{d.valuation.release_id}}</p>
          <button type="button" class="text" @click="replay(d.valuation)">回放决定所用估值 <Ico name="arrow"/></button>
          <p v-if="d.conclusion">{{d.conclusion.skill_name}} · v{{d.conclusion.revision}} · {{d.conclusion.saved_at}} · {{d.conclusion.mode==='mock'?'本地演练':'流派研究'}} · {{d.conclusion.id}}</p>
          <p v-if="d.transaction">原始流水 {{d.transaction.id}}　成交金额 {{num(d.transaction.amount_fen/100)}} 元</p>
          <p>决定 {{d.id}}　录入时行情 {{d.release_id}}</p>
        </details>
      </article>
    </template>
  </section>
</template>

<style scoped>
.decisions{overflow-wrap:anywhere}
.fields{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:14px}
.sim{display:inline-flex;align-items:center;gap:6px}
.sim input{width:auto;margin:0;min-height:0}
article{padding-top:16px;border-top:1px solid var(--line);gap:12px}
dl{display:grid;grid-template-columns:max-content 1fr;gap:8px 16px}
dd,.proof p{white-space:pre-wrap}
dt{color:var(--muted)}
details p{margin-top:8px}
@media(max-width:640px){.fields{grid-template-columns:1fr}dl{grid-template-columns:1fr;gap:5px}dd{margin-bottom:6px}}
</style>
