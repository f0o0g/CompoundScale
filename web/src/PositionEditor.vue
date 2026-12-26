<script setup lang="ts">
import {computed,onMounted,ref} from 'vue'
import {num,type Stock} from './api'
import StockPicker from './StockPicker.vue'
import {dimensions,kinds,trade,type Ledger,type Transaction,type Kind,type Dimension} from './positions'

const props=defineProps<{
  book:Ledger;stocks:Stock[];code:string;mode:'entry'|'limits'|'risk';entry?:Transaction
}>()
const emit=defineEmits<{cancel:[];save:[body:Record<string,unknown>]}>()
const form=ref<HTMLFormElement>()
const t=props.entry
const code=ref(t?.code||props.code||'')
const date=ref(t?.date||props.book.date)
const kind=ref<Kind>(t?.kind||'buy')
type Input=number|''
const shares=ref<Input>(t?.shares||''),price=ref<Input>(t?.price||''),fee=ref<Input>(t?.fee||0),amount=ref<Input>(t?.kind==='dividend'?t.amount:'')
const memo=ref(t?.memo||'')
const position=computed(()=>props.book.positions.find(p=>p.code===code.value))
const risk=ref(position.value?.risk||'')
const tags=computed(()=>[...new Set(props.book.positions.map(p=>p.risk).filter(Boolean))])
const limits=ref<Record<Dimension,Input>>({...props.book.limits})
const isTrade=computed(()=>trade(kind.value))
const isAdjust=computed(()=>kind.value==='adjust')
const body=computed<Record<string,unknown>>(()=>{
  if(props.mode==='risk')return {action:'risk',code:code.value,risk:risk.value.trim()}
  if(props.mode==='limits')return {action:'limits',...limits.value}
  const details=isTrade.value?{shares:shares.value,price:price.value,fee:fee.value}
    :isAdjust.value?{shares:shares.value}:{amount:amount.value}
  return {action:t?'update':'add',...(t?{id:t.id}:{}),code:code.value,date:date.value,kind:kind.value,memo:memo.value.trim(),...details}
})
const baseline=JSON.stringify(body.value)
const dirty=computed(()=>JSON.stringify(body.value)!==baseline)
function canLeave(){return !dirty.value||window.confirm('账本修改尚未保存，确定放弃吗？')}
defineExpose({canLeave})
onMounted(()=>form.value?.scrollIntoView({block:'nearest'}))
const estimate=computed(()=>{
  if(!isTrade.value||!price.value||!shares.value||fee.value==='')return null
  const gross=Math.round(price.value*100)*shares.value
  return ((kind.value==='buy'?-gross:gross)-Math.round(fee.value*100))/100
})
const duplicate=computed(()=>props.mode==='entry'&&props.book.transactions.some(r=>
  r.id!==t?.id&&r.code===code.value&&r.date===date.value&&r.kind===kind.value&&
  (r.kind==='dividend'?r.amount===amount.value:r.shares===shares.value&&(!trade(r.kind)||r.price===price.value&&r.fee===fee.value))))
const valid=computed(()=>{
  if(!dirty.value)return false
  if(props.mode==='limits')return Object.values(limits.value).every(n=>typeof n==='number'&&n>=0&&n<=100)
  if(!code.value)return false
  if(props.mode==='risk')return true
  if(!date.value||date.value>props.book.date)return false
  if(kind.value==='dividend')return Number(amount.value)>0
  if(!shares.value||!Number.isInteger(shares.value))return false
  return isAdjust.value||(shares.value>0&&Number(price.value)>0&&fee.value!==''&&fee.value>=0)
})
function changeKind(k:Kind){
  if(k===kind.value)return
  if(isAdjust.value||k==='adjust')shares.value=''
  kind.value=k
}
function save(){
  if(!valid.value)return
  if(duplicate.value&&!window.confirm('当日已有相同证券、类型和金额或股数的流水，请确认是否仍要保存？'))return
  emit('save',body.value)
}
</script>

<template>
  <form ref="form" class="panel stack editor" @submit.prevent="save">
    <div class="edge">
      <h2>{{mode==='entry'?(t?'编辑流水':'新增流水'):mode==='limits'?'设置仓位上限':'设置风险来源'}}</h2>
      <button type="button" class="text" @click="emit('cancel')">取消 <Ico name="close"/></button>
    </div>
    <template v-if="mode==='limits'">
      <div class="limits">
        <label v-for="(label,key) in dimensions" :key="key">{{label}}上限（%）
          <input type="number" v-model.number="limits[key]" min="0" max="100" step="0.01" required>
        </label>
      </div>
      <p class="muted">占比严格超过上限时提示。填 100 可关闭对应提示，填 0 时任何正仓位都会提示。未分类的风险来源不触发提示。</p>
    </template>
    <template v-else-if="mode==='risk'">
      <label>{{position?.name}} · {{code}} 的主要风险来源
        <input aria-label="主要风险来源" type="text" v-model="risk" placeholder="如 利率上行、铝价下跌、地产需求" maxlength="60" list="position-risks">
      </label>
      <datalist id="position-risks"><option v-for="tag in tags" :key="tag" :value="tag"/></datalist>
      <p class="muted">每只证券可指定一个主要风险来源。相同标签的持仓按市值合并，留空可取消分类。</p>
    </template>
    <template v-else>
      <div class="entry-top">
        <div class="security"><span class="label">证券</span>
          <StockPicker v-model="code" label="流水证券" :stocks="stocks" :fallback-name="position?.name"/>
        </div>
        <label>日期<input type="date" aria-label="流水日期" v-model="date" :max="book.date" required></label>
        <div class="label">流水类型
          <div class="toggle" role="group" aria-label="流水类型">
            <button v-for="(label,key) in kinds" :key="key" type="button" :aria-pressed="kind===key" @click="changeKind(key)">{{label}}</button>
          </div>
        </div>
      </div>
      <div class="entry-values" :class="{trade:isTrade}">
        <label v-if="kind==='dividend'">实际到账总额（元）
          <input type="number" min="0.01" step=".01" placeholder="税后现金总额" required v-model.number="amount">
        </label>
        <label v-else>{{isAdjust?'股数变化（股）':'成交数量（股）'}}
          <input type="number" :min="isAdjust?-1000000000:1" max="1000000000" step="1" v-model.number="shares" :placeholder="isAdjust?'增加填正，减少填负':'按股填写'" required>
        </label>
        <template v-if="isTrade">
          <label>成交单价（元）<input type="number" step=".01" min=".01" required v-model.number="price" placeholder="每股价格"></label>
          <label>税费合计（元）<input type="number" step=".01" min="0" required v-model.number="fee"></label>
        </template>
        <label>备注（选填）<input type="text" v-model="memo" maxlength="500" placeholder="交易理由或对账单编号"></label>
      </div>
      <div class="edge info">
        <small>当前持有 {{num(position?.shares??0,0)}} 股 · 收盘价 {{num(position?position.close:stocks.find(s=>s.code===code)?.close)}} 元</small>
        <strong v-if="estimate!=null">本笔现金{{estimate<0?'支出':'收入'}} {{num(Math.abs(estimate))}} 元</strong>
      </div>
      <p v-if="duplicate" class="notice">已有相似流水，请对照成交记录避免重复。</p>
      <p v-if="kind==='dividend'" class="muted">仅录入实际到账的总额，不自动按历史派息推算。清仓后仍可补记与此前买入相关的分红。</p>
      <p v-else-if="isAdjust" class="muted">用于送转或拆合股，填写增减量。调整后股数须大于零，总成本保持不变。</p>
      <p v-else class="muted">按成交单录入，税费为这笔交易的全部费用。系统按日期重算，同日按首次录入顺序，卖出不能超过当时持股数。</p>
    </template>
    <button class="primary" :disabled="!valid">{{mode==='entry'?'保存流水':mode==='limits'?'保存上限':'保存风险来源'}}</button>
  </form>
</template>
<style scoped>
.editor{gap:14px;border-color:#8fb7a9;scroll-margin:14px}
.limits,.entry-top,.entry-values{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:14px}
.entry-top{grid-template-columns:1fr .85fr 1.65fr}
.security>:last-child{display:block;width:100%;margin-top:6px}
.entry-values{grid-template-columns:1fr 2fr}
.entry-values.trade{grid-template-columns:1fr 1fr 1fr 2fr}
.info{background:var(--light);padding:10px 14px;border-radius:8px}
.info small{color:var(--ink)}
.editor input,.editor select{min-height:40px}
@media(max-width:900px){
  .entry-top,.entry-values.trade{grid-template-columns:repeat(2,minmax(0,1fr))}
  .entry-top .label{grid-column:1/-1}
}
@media(max-width:600px){
  .limits,.entry-top,.entry-values,.entry-values.trade{grid-template-columns:minmax(0,1fr);gap:10px}
  .editor .toggle button{white-space:normal}
}
</style>
