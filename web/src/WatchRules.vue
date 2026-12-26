<script setup lang="ts">
import {computed,onMounted,ref} from 'vue'
import {api,errorText,params} from './api'
import type {Plan} from './forecast'
import {labels,labelLimit,priceKeys,ratios,formatLimit,unit,type Rule,type WatchItem} from './portfolio'

const props=defineProps<{
  code:string;name:string;item?:WatchItem;plan?:Plan;date:string;groups:string[];busy:boolean;error:string
}>()
const emit=defineEmits<{save:[body:Record<string,unknown>];cancel:[]}>()
const row=props.item
const plans=ref<Plan[]>(props.plan?[props.plan]:[]),loading=ref(false),planError=ref('')
const existing=row?.plan_id||''
const draft=ref({
  group:row?.group||'',note:row?.note||'',basis:row?.basis||'rolling',
  reports:row?.reports??true,enabled:row?.enabled??true,
  plan_id:props.plan?.id||existing,
  limits:Object.fromEntries([...priceKeys,...ratios].map(k=>[k,row?.[k]??''])) as Record<Rule,number|''>
})
const start=JSON.stringify(draft.value)
const changed=computed(()=>start!==JSON.stringify(draft.value)||!!props.plan)
function canLeave(){return !props.busy&&(!changed.value||window.confirm('提醒条件尚未保存，确定放弃修改吗？'))}
defineExpose({canLeave})
const plan=computed(()=>plans.value.find(p=>p.id===draft.value.plan_id))
const fromSnapshot=computed(()=>existing&&existing===draft.value.plan_id)
const prices=computed(()=>{
  const p=plan.value
  if(fromSnapshot.value||!p)return {buy:row?.buy??null,review:row?.review??null,exit:row?.exit??null}
  return {buy:p.discipline.ceiling,review:p.base.review_price,exit:p.base.exit_price}
})
const valid=computed(()=>{
  if(!draft.value.plan_id){
    let last=0
    for(const k of priceKeys){
      const v=draft.value.limits[k]
      if(v==='')continue
      if(v<last)return false
      last=v
    }
  }
  return true
})
async function read(){
  loading.value=true;planError.value=''
  try{
    plans.value=(await api<{plans:Plan[]}>('/valuation/plans?'+params({code:props.code}))).plans
  }catch(e){planError.value=errorText(e)}
  finally{loading.value=false}
}
onMounted(read)
function submit(){
  if(props.busy||!valid.value)return
  const d=draft.value
  const body:Record<string,unknown>={action:row?'update':'add',code:props.code,group:d.group.trim(),note:d.note.trim(),basis:d.basis,reports:d.reports,enabled:d.enabled}
  if(d.plan_id!==existing)body.plan_id=d.plan_id
  for(const k of [...priceKeys,...ratios]){
    if(d.plan_id&&priceKeys.some(x=>x===k))continue
    body[k]=d.limits[k]===''?null:d.limits[k]
  }
  emit('save',body)
}
</script>
<template>
<form class="panel stack settings" @submit.prevent="submit">
  <div class="edge">
    <div><h2>{{name}} · {{code}}</h2><small>{{item?'设置收盘提醒':'加入自选并配置提醒'}} · 最新收盘 {{date}}</small></div>
    <button type="button" class="text" :disabled="busy" @click="emit('cancel')"><Ico name="close"/>取消</button>
  </div>
  <fieldset class="stack" :disabled="busy">
    <div class="cols">
      <label>自选分组<input v-model="draft.group" maxlength="30" list="watch-groups" placeholder="例如，高股息"></label>
      <datalist id="watch-groups"><option v-for="group in groups" :key="group" :value="group"/></datalist>
      <label>指标口径<select aria-label="指标口径" v-model="draft.basis"><option value="rolling">A 股 · 滚动</option><option value="annual">A 股 · 年报</option></select></label>
    </div>
    <div>
      <label>价格来源<select aria-label="价格来源" v-model="draft.plan_id">
        <option value="">手工填写</option>
        <option v-if="existing&&!plans.some(p=>p.id===existing)" :value="existing">已绑定快照 · {{item?.plan_date}} · {{item?.plan_saved_at}}</option>
        <option v-for="p in plans" :key="p.id" :value="p.id" :disabled="p.date>date">{{p.date}} 估值 · {{p.saved_at}} 保存 · 上限 {{formatLimit(p.discipline.ceiling)}} 元</option>
      </select></label>
      <small v-if="planError" class="warn">{{planError}}</small>
      <small v-else-if="draft.plan_id">保存后固定这版估值假设，买入观察价取满足安全边际和悲观回报的价格上限。可切换至手工填写解除绑定。</small>
      <small v-else-if="!loading&&!plans.length">在估值中心保存该公司的估值后，可直接选用对应的三档价格。</small>
    </div>
    <div class="triplet">
      <label v-for="k in priceKeys" :key="k">{{labels[k]}} {{labelLimit(k)}} 元
        <input v-if="!draft.plan_id" :aria-label="labels[k]" type="number" step="any" min="0.00000001" max="1000000000" v-model.number="draft.limits[k]" placeholder="不限制">
        <output v-else>{{formatLimit(prices[k])}}</output>
      </label>
    </div>
    <p v-if="!valid" class="notice">请按买入观察价 ≤ 减仓复核价 ≤ 退出复核价设置。</p>
    <div class="triplet">
      <label v-for="k in ratios" :key="k">{{labels[k]}} {{labelLimit(k)}} {{unit(k)}}
        <input type="number" :aria-label="labels[k]" step="any" :min="k==='yield_min'?0:0.00000001" :max="k==='yield_min'?10000:1000000000" v-model.number="draft.limits[k]" placeholder="不限制">
      </label>
    </div>
    <label>观察理由<textarea rows="2" maxlength="750" v-model="draft.note" placeholder="要跟踪的风险、需要复核的假设或下一次关注的指标"></textarea></label>
    <div class="inline">
      <label class="check"><input type="checkbox" v-model="draft.enabled">启用提醒</label>
      <label class="check"><input type="checkbox" v-model="draft.reports">有新财报或披露修订时提醒</label>
    </div>
    <p class="proof">股息率提醒仅使用总额股息率，不使用每股派息率。各条件独立判断，留空即停用该项。保存时已满足的新增条件会立即提醒，持续满足不会重复提示。缺失或无效的指标跳过。</p>
    <p v-if="error" class="notice" role="alert">{{error}}</p>
    <div class="edge"><small>仅在网页内提醒，不执行交易。</small><button class="primary" :disabled="!valid||loading||(!fromSnapshot&&!!draft.plan_id&&!plan)">{{busy?'保存中…':'保存提醒'}}</button></div>
  </fieldset>
</form>
</template>
<style scoped>
.settings{max-width:900px;width:100%;margin:0 auto}
.triplet{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:14px}
output{display:block;padding:10px 12px;background:#f2f6f2;border-radius:8px;font-size:16px;margin-top:6px;color:var(--deep)}
@media(max-width:630px){.triplet,.cols{grid-template-columns:1fr}.settings,.settings fieldset{gap:12px}}
</style>
