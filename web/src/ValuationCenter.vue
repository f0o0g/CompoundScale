<script setup lang="ts">
import {onMounted,ref} from 'vue'
import {api,errorText,num,params,type Screen,type Detail,type Stock,type Session} from './api'
import type {Plan} from './forecast'
import Forecast from './Forecast.vue'
import StockPicker from './StockPicker.vue'
import TradingDayPicker from './TradingDayPicker.vue'
import FiscalWorkbench from './FiscalWorkbench.vue'
import type {FiscalLink} from './fiscal'

import type {IndustryAnchor} from './industry'
const anchor=ref<IndustryAnchor>()
const props=defineProps<{initial:{code:string;date:string;anchor?:IndustryAnchor;release?:string;fiscal?:FiscalLink};latestRelease?:string;returnTo:string;stocks:Stock[];session:Session;active:boolean}>()
defineEmits<{back:[];alert:[plan:Plan]}>()
const screen=ref<Screen>(),stock=ref<Detail>(),replay=ref<Plan>(),editor=ref<InstanceType<typeof Forecast>>()
const busy=ref(false),error=ref(''),generation=ref(0)
const fiscal=ref<InstanceType<typeof FiscalWorkbench>>(),single=ref(!!props.initial.fiscal)
// Preserve a separate fiscal draft across tab switches until the user
// changes the underlying stock, close date or market release in this view.
let fiscalOrigin:Pick<Detail,'code'|'date'|'release_id'>|undefined=props.initial.fiscal
let request=0
function canLeave(){return editor.value?.canLeave()!==false&&fiscal.value?.canLeave()!==false}
function openFiscal(link:FiscalLink){
  if(fiscal.value?.selectCompany(link.code,link.date,link.release_id,link.id)===false)return false
  fiscalOrigin=stock.value||link
  single.value=true
  return true
}
function openSingle(){
  if(single.value||busy.value)return
  const s=stock.value
  if(s&&(s.code!==fiscalOrigin?.code||s.date!==fiscalOrigin.date||s.release_id!==fiscalOrigin.release_id)){
    if(fiscal.value?.followValuation(s.code,s.date,s.release_id)===false)return
    fiscalOrigin={code:s.code,date:s.date,release_id:s.release_id}
  }
  single.value=true
}
function openMulti(){
  single.value=false
  if(!stock.value&&!busy.value)void load(props.initial.code,props.initial.date,props.initial.anchor?.release||props.initial.release,undefined,props.initial.anchor)
}
async function load(code:string,date:string,version?:string,plan?:Plan,prediction?:IndustryAnchor){
  const id=++request
  busy.value=true
  error.value=''
  try{
    const pool=screen.value?.release_id===version&&screen.value?.date===date
      ? screen.value : await api<Screen>('/screens?'+params({date,release_id:version||''}))
    if(id!==request)return
    const which=code||pool.rows[0]?.code
    if(!pool.rows.some(row=>row.code===which))throw new Error('该证券在所选日尚未上市或无可用样本，请选择其他交易日。')
    const snapshot=await api<Detail>('/securities/'+which+'/history?'+params({date:pool.date,release_id:pool.release_id}))
    if(id!==request)return
    screen.value=pool
    stock.value=snapshot
    replay.value=plan
    anchor.value=prediction
    generation.value++
  }catch(e){if(id===request)error.value=errorText(e)}
  finally{if(id===request)busy.value=false}
}
function selectCompany(code:string,date:string,version?:string,plan?:Plan,prediction?:IndustryAnchor){
  if(!plan&&!prediction&&stock.value&&stock.value.code===code&&date===stock.value.date&&version===stock.value.release_id){single.value=false;return true}
  if(editor.value?.canLeave()===false)return false
  single.value=false
  void load(code,date,version,plan,prediction)
  return true
}
defineExpose({canLeave,selectCompany,openFiscal})
onMounted(()=>{if(!single.value)openMulti()})
</script>

<template>
  <div class="stack center">
    <div class="titlebar">
      <div class="inline">
        <h1>估值中心</h1>
        <div class="toggle models" role="group" aria-label="估值期限">
          <button :aria-pressed="!single" @click="openMulti">多年估值</button>
          <button :aria-pressed="single" :disabled="busy" @click="openSingle">单财年估值</button>
        </div>
        <button v-if="returnTo" class="text" @click="$emit('back')"><Ico name="back"/>返回 {{returnTo}} 详情</button>
      </div>
      <div v-if="screen&&stock&&!single" class="inline selectors">
        <StockPicker :stocks="screen.rows" label="估值公司" :model-value="stock.code" :disabled="busy"
          @update:model-value="selectCompany($event,stock.date,stock.release_id)"/>
        <TradingDayPicker label="估值交易日" :model-value="stock.date" :dates="stock.dates" :disabled="busy"
          @update:model-value="selectCompany(stock.code,$event,stock.release_id)"/>
        <button v-if="stock.date!==screen.dates.at(-1)||latestRelease!==stock.release_id" :disabled="busy" @click="selectCompany(stock.code,'')">回到最新</button>
      </div>
    </div>
    <FiscalWorkbench ref="fiscal" v-show="single" pricing :active="single&&active"
      :code="stock?.code||initial.code" :date="stock?.date||initial.date" :release="stock?.release_id||initial.release||''"
      :session="session" :stocks="stocks" :link="initial.fiscal"/>
    <div v-if="error&&!single" class="notice" role="alert">{{error}} <button class="text" @click="selectCompany(stock?.code||'','')">读取最新交易日</button></div>
    <div v-if="busy&&!single" role="status" class="muted">正在按交易日读取财报、派息与估值历史…</div>
    <div v-if="stock" v-show="!single" class="stack" :class="{loading:busy}" :inert="busy">
      <div v-if="!editor?.example" class="market">
        <div class="inline">
          <strong>{{stock.name}}</strong>
          <span>A 股收盘 <b>{{num(stock.rolling.close)}} 元</b></span>
          <span>{{stock.financials.rows[0]?.period.slice(0,4)}} 年报 EPS <b>{{num(stock.financials.eps,4)}} 元</b></span>
          <span>滚动每股派现 <b>{{num(stock.financials.dividend,4)}} 元</b></span>
        </div>
        <details><summary>数据口径</summary>
          <p>截至 {{stock.date}} 收盘，按 A 股每股口径测算。{{stock.financials.eps_basis||'暂无可用年报每股收益'}}。过去一年已实施的 A 股税前派现按所选日 A 股股数折算。{{stock.financials.dividend_reason}} 参考值仅作初始假设，历史资料可能缺失或修订。</p>
          <small>数据版本 {{stock.release_id}}</small>
        </details>
      </div>
      <Forecast ref="editor" :key="generation" :detail="stock" :replay="replay" :anchor="anchor" @open="p=>selectCompany(p.code,p.date,p.release_id,p)" @alert="$emit('alert',$event)"/>
    </div>
  </div>
</template>
<style scoped>
.center,.center>.stack{gap:14px}
.models{width:194px;margin:0}
.selectors{margin-left:auto}
@media(min-width:651px){.selectors>button{order:-1}}
.market{background:#e4efe7;color:#4a655c;border-radius:10px;padding:12px 18px;font-size:13px;display:flex;align-items:baseline;justify-content:space-between;gap:10px;flex-wrap:wrap}
.market .inline{gap:8px 24px}
.market strong{font-size:18px;color:var(--ink)}
.market b{color:var(--sea);margin-left:4px}
.market summary{color:var(--sea)}
.market details[open]{flex-basis:100%}
.market p{margin:6px 0}
@media(max-width:650px){
 .selectors{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1.1fr);width:100%;gap:8px}
 .selectors>:nth-child(-n+2){width:100%}
 .selectors>button{grid-column:1/-1}
 .selectors select{font-size:13px;padding-inline:6px;width:100%}
 .market{padding:10px;position:relative;font-size:12px}
 .market .inline{display:grid;grid-template-columns:1fr 1fr 1fr;gap:7px;width:100%}
 .market strong{grid-column:1/-1;font-size:16px}
 .market details:not([open]){position:absolute;right:8px;top:6px;padding:0}
 .market summary{padding:4px 8px;font-size:12px}
 .market b{display:block;margin-left:0}
 .center,.center>.stack{gap:10px}
}
</style>
