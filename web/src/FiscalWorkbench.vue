<script setup lang="ts">
import {computed,defineAsyncComponent,ref,watch} from 'vue'
import {api,errorText,num,params,type Stock,type Session} from './api'
import {cleanPrices,copy,draftRequest,identity,linked,matches,newDraft,newPrices,prefill,priceIssue,priceRequest,
  fiscalPeriod,labels,newReview,operatingConflict,quoteMatches,requestId,reviewInput,reviewRecord,savedForecast,snapshot,sources,
  type Analysis,type Archive,type Context,type Evaluation,type FiscalLink,type Forecast,type Quote,type Valuation} from './fiscal'
import type {DocumentInfo} from './lens'
import {bindRequest,trialDraft,verifyTrial,type Change,type TrackingData,type Trial} from './tracking'
import StockPicker from './StockPicker.vue'
import TradingDayPicker from './TradingDayPicker.vue'
import FiscalPeriodPicker from './FiscalPeriodPicker.vue'
import FiscalMaterials from './FiscalMaterials.vue'
import FiscalDraft from './FiscalDraft.vue'
import FiscalResults from './FiscalResults.vue'
import FiscalPrices from './FiscalPrices.vue'

const FiscalAdvisor=defineAsyncComponent(()=>import('./FiscalAdvisor.vue'))
const FiscalReview=defineAsyncComponent(()=>import('./FiscalReview.vue'))

const props=defineProps<{pricing?:boolean;link?:FiscalLink;stocks:Stock[];date:string;code:string;release:string;active:boolean;session:Session}>()
const emit=defineEmits<{value:[link:FiscalLink];uploaded:[doc:DocumentInfo]}>()
const steps={materials:'研究资料',draft:'预测审查',prices:'单财年估值',review:'版本与复盘'}
type Step=keyof typeof steps
const step=ref<Step>('materials'),busy=ref(false),error=ref(''),message=ref(''),started=ref(false)
const context=ref<Context>(),saved=ref<Forecast>(),original=ref<Forecast>(),archive=ref<Archive>()
const periodInfo=computed(()=>context.value&&fiscalPeriod(context.value.period))
const pinnedPeriod=ref('')
const retrySelection=ref<()=>void>()
const edit=ref(sources({})),draft=ref(newDraft()),ai=ref<Analysis>(),prices=ref(newPrices()),quote=ref<Quote>()
const note=ref(newReview()),approved=ref(false),peConfirmed=ref(false)
const clean=ref(''),generation=ref(0)
const result=ref<Evaluation>(),previous=ref<Evaluation>(),calcError=ref(''),pending=ref(false)
const previousPrice=ref<Valuation>()
const binding=ref<TrackingData>(),trial=ref<Trial>(),trialChanges=ref<Change[]>([])
const stamp=computed(()=>JSON.stringify([edit.value,draft.value,prices.value]))
const pendingNote=computed(()=>!!(note.value.cause||note.value.lesson||note.value.source||Object.keys(reviewInput(note.value).observed).length))
const sourceChange=computed(()=>!!context.value&&JSON.stringify(edit.value)!==JSON.stringify(sources(context.value)))
const stale=computed(()=>{
  const v=saved.value,a=archive.value
  if(!v||!a)return ''
  if(v.release_id!==a.release_id)return '行情批次已更新。请使用当前批次新建预测后再确认 PE。'
  return a.versions.some(row=>matches(row.context,identity(v.context))&&row.revision>v.revision)?
    '已有更新的预测版本。原记录保留，请从版本列表选择最新稿重新确认 PE。':''
})
const record=computed(()=>saved.value&&archive.value?reviewRecord(saved.value,archive.value):undefined)
const issue=computed(()=>context.value?priceIssue(context.value,prices.value):'')
const working=computed(()=>busy.value||pending.value)
const conflict=computed(()=>context.value&&!saved.value?operatingConflict(context.value,draft.value):undefined)
const warning=computed(()=>Object.entries(draft.value.review).find(([,d])=>d.action==='edit'&&!d.reason.trim())?.[0])
const key=ref(requestId()),priceKey=ref(requestId())
watch(stamp,()=>{approved.value=false;peConfirmed.value=false;message.value='';key.value=requestId();priceKey.value=requestId()},{flush:'sync'})
function canLeave(){
  return !busy.value&&(!context.value||(!pendingNote.value&&clean.value===stamp.value)||window.confirm('单财年研究有未保存的修改。确定放弃吗？'))
}
async function act(fn:()=>Promise<void>,retry?:()=>void){
  if(busy.value)return
  busy.value=true;error.value='';message.value='';retrySelection.value=undefined
  try{await fn()}catch(e){error.value=errorText(e);retrySelection.value=retry}finally{busy.value=false}
}
const post=<T,>(name:string,body:object)=>api<T>('/fiscal/'+name,'POST',body)
const versions=(code:string)=>api<Archive>('/fiscal/versions?'+params({code}))
function display(c:Context,v?:Forecast,clone=false){
  binding.value=undefined;trial.value=undefined;trialChanges.value=[]
  context.value=c;edit.value=sources(c);saved.value=clone?undefined:v;original.value=v
  if(v)pinnedPeriod.value=c.period
  draft.value=v?copy(v.draft):newDraft();ai.value=v?.ai
  draft.value.review??={};draft.value.note??=''
  note.value=newReview();quote.value=undefined;prices.value=newPrices()
  generation.value++
  previous.value=undefined;previousPrice.value=undefined;result.value=v?{result:v.result,review_hash:v.review_hash}:undefined
  pending.value=false;calcError.value='';approved.value=false;peConfirmed.value=false
  key.value=requestId();priceKey.value=requestId();clean.value=stamp.value
}
function selectCompany(code:string,date:string,release:string,id='',selection:{period?:string;preferred_period?:string}={},valuationId=''){
  if(!canLeave())return false
  started.value=true
  void act(async()=>{
    if(id){
      const history=await versions(code),v=history.versions.find(row=>row.id===id)
      if(!v||!linked(v,{id,code,date,release_id:release}))throw new Error('未找到匹配的预测版本，请重新选择。')
      const q=history.valuations.find(r=>r.id===valuationId)
      if(valuationId&&(!q||!quoteMatches(v,q)))throw new Error('未找到与预测对应的原估值，请重新核对。')
      archive.value=history;display(v.context,v);step.value='prices'
      if(q)showPrice(q)
    }else{
      const q={code,date,release_id:release,...selection}
      const [c,history]=await Promise.all([api<Context>('/fiscal/context?'+params(q)),versions(code)])
      if(!matches(c,q))throw new Error('返回的证券、日期或行情批次不匹配。')
      archive.value=history;display(c);step.value='materials'
      const wanted=selection.period||selection.preferred_period
      pinnedPeriod.value=c.period===wanted?c.period:''
      if(wanted&&wanted!==c.period)message.value=wanted+' 在所选估值日不可选，已切换到 '+c.period+'。'
    }
  },()=>selectCompany(code,date,release,id,selection,valuationId))
  return true
}
const trackingData=(code:string)=>api<TrackingData>('/tracking?'+params({code}))
function openTrial(t:Trial,onReady:()=>void){
  if(!canLeave())return false
  started.value=true
  void act(async()=>{
    const [latest,history]=await Promise.all([trackingData(t.code),versions(t.code)])
    const selected=verifyTrial(t,latest)
    const v=history.versions.find(row=>row.id===t.forecast_id)
    const price=history.valuations.find(row=>row.id===t.source.valuation_id)
    if(!v||!price||!quoteMatches(v,price)||!linked(v,v)||v.evidence_warning||history.release_id!==t.release_id)
      throw new Error('原预测、引用或行情已变化，请重新核对。')
    const q={code:t.code,date:t.date,release_id:t.release_id,period:v.period}
    const input=sources(v.context)
    // Don't silently overlay a newly disclosed figure with an old manual override.
    if(input.manual.length){
      const market=await post<Context>('context',q)
      input.manual=input.manual.filter(row=>market.actual[row.field as keyof Context['actual']]==null)
    }
    const fresh=await post<Context>('context',{...q,...input})
    if(!matches(fresh,q))throw new Error('资料快照与试算交易日不匹配，请重新核对。')
    const prepared=trialDraft(v,fresh,selected)
    archive.value=history
    display(fresh)
    original.value=v;trial.value=t;trialChanges.value=selected
    draft.value=prepared;clean.value='';pinnedPeriod.value=fresh.period;step.value='draft'
    onReady()
    message.value='已生成独立试算草稿。可用的财报实绩优先于旧手填值，原估值和提醒绑定不变。'
  })
  return true
}
function followValuation(code:string,date:string,release:string){
  if(busy.value)return false
  const c=context.value
  if(c&&matches(c,{code,date,release_id:release}))return true
  return selectCompany(code,date,release,'',c?.code===code?{preferred_period:pinnedPeriod.value}:{})
}
defineExpose({canLeave,selectCompany,followValuation,openTrial})
watch(()=>[props.active,props.date,props.release,props.stocks.length],()=>{
  const code=props.code||props.stocks[0]?.code
  if(started.value||!props.active||!code||!props.date||!props.release)return
  selectCompany(code,props.date,props.release,props.link?.id)
},{immediate:true})
function applySources(){
  const c=context.value!
  const hasDraft=JSON.stringify([draft.value,prices.value])!==JSON.stringify([newDraft(),newPrices()])
  if(hasDraft&&!window.confirm('更换资料会重置预测、估值试算、备注和模型建议。继续吗？'))return
  void act(async()=>{
    const q=identity(c)
    const next=await post<Context>('context',{...q,...edit.value})
    if(!matches(next,q))throw new Error('更新后的资料与公司或报告期不匹配。')
    const before=clean.value
    display(next);clean.value=before;message.value='已重新核对时点和单位，请检查采用值。'
  })
}
function restore(v:Forecast,tab:Step){
  if(!canLeave())return
  if(v.code!==context.value?.code||!linked(v,v)){error.value='该记录的证券或资料快照不匹配，无法回放。';return}
  error.value=''
  display(v.context,v);step.value=tab
}
function duplicate(v:Forecast){
  if(!canLeave())return
  void act(async()=>{
    const fresh=await post<Context>('context',{...identity(v.context),...sources(v.context)})
    if(!matches(fresh,v.context))throw new Error('原版本资料无法核实，请保留原记录并另建研究。')
    display(fresh,v,true);step.value='draft'
  })
}
function use(run:Analysis,fill:boolean){
  const c=context.value!
  if(run.snapshot_id!==c.snapshot_id||run.purpose!=='analysis')return
  if(ai.value&&ai.value.id!==run.id&&Object.values(draft.value.review).some(r=>r.action==='adopt'||r.action==='edit')){
    error.value='已采用或改写另一原稿，请先清空相关采用值或另建手填稿。'
    return
  }
  error.value='';draft.value.ai_id=run.id;ai.value=run
  if(fill)prefill(c,draft.value,run)
}
function manual(){
  if(!window.confirm('重新手填将清空草稿的模型建议、已有输入和审查记录。继续吗？'))return
  ai.value=undefined;draft.value=newDraft();prices.value=newPrices();generation.value++
  result.value=undefined;previous.value=undefined;previousPrice.value=undefined
}
function changeStep(next:Step){
  if(sourceChange.value&&next!=='materials')return
  if(next==='review'&&context.value){
    void act(async()=>{archive.value=await versions(context.value!.code);step.value=next})
  }else step.value=next
  window.scrollTo(0,0)
}
// Notes do not change the formula. Replay reads stored results and never starts an AI request.
const question=computed(()=>{
  const c=context.value
  if(!c||sourceChange.value||quote.value||conflict.value||(!['prices','draft'].includes(step.value)))return ''
  const trial=step.value==='prices'&&Object.values(prices.value.pe).some(v=>typeof v==='number')
  if(saved.value&&!trial)return ''
  const d=draftRequest(draft.value)
  const p=trial?cleanPrices(prices.value,d):undefined
  return JSON.stringify({snapshot:c.snapshot_id,generation:generation.value,draft:{...d,note:''},prices:p?{...p,pe_reason:''}:undefined})
})
watch(question,(value,_,cancel)=>{
  pending.value=false;calcError.value=''
  if(!value)return
  pending.value=true
  let current=true
  const timer=window.setTimeout(async()=>{
    try{
      const data=await post<Evaluation>('evaluate',{...snapshot(context.value!),...JSON.parse(value)})
      if(!current)return
      if(saved.value&&saved.value.review_hash!==data.review_hash)throw new Error('原公式或依据已变化，请复制后重新审查。')
      // Forecast-only recalculations must not erase the previous price used for comparison.
      if(result.value?.valuation)previousPrice.value=result.value.valuation
      if(result.value?.review_hash!==data.review_hash)previous.value=result.value
      result.value=data
    }catch(e){if(current)calcError.value=errorText(e)}
    finally{if(current)pending.value=false}
  },260)
  cancel(()=>{current=false;window.clearTimeout(timer)})
})
const projection=computed(()=>saved.value?.result||(question.value&&!pending.value&&!calcError.value?result.value?.result:undefined))
const valuation=computed(()=>quote.value?.valuation||(question.value&&!pending.value&&!calcError.value?result.value?.valuation:undefined))
function save(){
  if(!approved.value||!context.value||!result.value||!projection.value||warning.value||working.value||sourceChange.value||saved.value||ai.value?.mode==='mock')return
  void act(async()=>{
    const c=context.value!,p=prices.value,review_hash=result.value!.review_hash,request_id=key.value
    const row=await post<Forecast>('save',{...snapshot(c),draft:draftRequest(draft.value),review_hash,confirmed:true,request_id,
      tracking:trial.value?.source})
    if(!savedForecast(row,c,review_hash,request_id))throw new Error('返回的版本不符，请重新读取记录。')
    display(row.context,row)
    if(props.pricing){prices.value=p;step.value='prices'}
    message.value='已保存独立预测版本 v'+row.revision+'。PE 尚未确认。'
    archive.value=await versions(c.code)
  })
}
function savePrice(){
  if(!peConfirmed.value||!saved.value||issue.value||working.value||valuation.value?.base_price==null||stale.value||quote.value)return
  void act(async()=>{
    const v=saved.value!,request_id=priceKey.value
    const q=await post<Quote>('price',priceRequest(v,prices.value,request_id))
    if(!quoteMatches(v,q)||q.request_id!==request_id)throw new Error('估值与预测或审查版本不一致，请重新读取。')
    quote.value=q;peConfirmed.value=false;message.value='PE 已独立确认，估值版本已保存。'
    clean.value=stamp.value;archive.value=await versions(v.code)
  })
}
function priceCopy(q?:Quote){
  if(busy.value||!saved.value||(q&&!quoteMatches(saved.value,q)))return
  if(clean.value!==stamp.value&&!window.confirm('当前估值试算未保存。确定放弃吗？'))return
  showPrice(q)
}
function showPrice(q?:Quote){
  binding.value=undefined;message.value=''
  prices.value=q?copy(q.prices):newPrices();quote.value=q;peConfirmed.value=false;clean.value=stamp.value
  result.value=saved.value?{result:saved.value.result,review_hash:saved.value.review_hash}:undefined
  previous.value=undefined;previousPrice.value=undefined
}
function prepareBind(){
  if(!quote.value||!saved.value||!props.pricing)return
  void act(async()=>{
    const q=quote.value!
    if(!quoteMatches(saved.value!,q))throw new Error('估值版本不匹配，请重新读取。')
    const data=await trackingData(q.code)
    if(data.current?.valuation_id===q.id){
      message.value='这份估值已绑定，请在研究工作台的基本面跟踪中查看。'
      return
    }
    bindRequest(data,q)
    binding.value=data
  })
}
function bind(){
  if(!binding.value||!quote.value||!saved.value||!props.pricing)return
  void act(async()=>{
    const q=quote.value!,data=binding.value!
    binding.value=undefined
    const updated=await api<TrackingData>('/tracking','POST',bindRequest(data,q))
    if(updated.current?.valuation_id!==q.id||updated.code!==q.code)throw new Error('未能核对绑定结果，请重新读取。')
    message.value=updated.current.pending?'已绑定。依据有变化，单财年价格提醒暂停，请前往基本面跟踪复核。':'已绑定。可在我的组合或研究工作台的基本面跟踪中查看。'
    window.dispatchEvent(new Event('cs-watch-changed'))
  })
}
function review(){
  const v=saved.value!
  void act(async()=>{
    await post('review',{id:v.id,code:v.code,...reviewInput(note.value)})
    note.value=newReview()
    archive.value=await versions(v.code)
    message.value='复盘记录已追加。'
  })
}
function download(){
  const v=saved.value!,data=record.value
  if(!data)return
  const link=document.createElement('a')
  link.href=URL.createObjectURL(new Blob([JSON.stringify(data,null,2)],{type:'application/json;charset=utf-8'}))
  link.download=v.code+'-'+v.target_year+'-'+v.id+'-复核记录.json'
  link.click()
  window.setTimeout(()=>URL.revokeObjectURL(link.href),1000)
}
</script>

<template>
  <fieldset class="stack fiscal" :disabled="busy" :inert="busy">
    <section class="panel stack">
      <div class="edge">
        <h2>{{pricing?'按目标日估值':'单财年预测'}}</h2>
        <div class="inline">
          <StockPicker :stocks="stocks" label="单财年公司" :model-value="context?.code||code" :disabled="busy"
            @update:model-value="selectCompany($event,date,release)"/>
          <template v-if="context">
            <TradingDayPicker v-if="!saved" label="单财年估值日" :dates="context.dates" :model-value="context.date"
              @update:model-value="selectCompany(context.code,$event,context.release_id,'',{preferred_period:pinnedPeriod})"/>
            <FiscalPeriodPicker v-if="!saved" :model-value="context.period" :periods="context.periods"
              :reported="context.reported_periods" :disabled="busy||!active"
              @update:model-value="selectCompany(context.code,context.date,context.release_id,'',{period:$event})"/>
            <button v-if="saved||context.release_id!==release" @click="selectCompany(context.code,date,release)">新建预测</button>
          </template>
        </div>
      </div>
      <template v-if="context">
        <div class="edge">
          <div v-if="periodInfo">
            <b>{{context.name}} · 预测 {{context.target_year}} 年 {{periodInfo.months}}</b>
            <p class="muted">起点 {{periodInfo.report}}（{{context.period}}） · 估值日 {{context.date}} · A 股收盘 {{num(context.close)}} 元</p>
            <small v-if="!saved&&context.reported_periods&&!context.reported_periods.includes(context.period)&&!context.manual.length" class="warn">截至估值日收盘，本期财报未收录，可在研究资料中补录。</small>
          </div>
          <div class="inline" v-if="saved">
            <span class="tag">只读 v{{saved.revision}} · {{saved.saved_at}}</span>
            <button @click="duplicate(saved)" :disabled="!!saved.evidence_warning">复制为新草稿</button>
            <button @click="download">导出复核记录</button>
            <button v-if="!pricing" class="primary" @click="$emit('value',{code:saved.code,date:saved.date,release_id:saved.release_id,id:saved.id})">前往估值中心 <Ico name="arrow"/></button>
          </div>
        </div>
        <small>批次 {{context.release_id}} · 快照 {{context.snapshot_id.slice(0,12)}}{{saved?' · 预测 '+saved.id+' · 审查 '+saved.review_id:''}}</small>
        <div v-if="trial" class="proof">
          <b>来自估值 {{trial.source.valuation_id}} · {{trialChanges.length}} 项变化</b>
          <p v-for="c in trialChanges" :key="c.id">{{c.label}} · {{c.field?'已试填基准情景 '+c.value+' '+c.unit:'请手动核对'}} · {{c.affected}} · {{c.source}}</p>
          <p>请核对其他情景和股息权益。原版模型建议未带入，变化的证据需重新勾选。另存预测后还需独立确认 PE、除息口径和提醒绑定。</p>
        </div>
        <p v-else-if="saved?.tracking" class="proof">由估值 {{saved.tracking.valuation_id}} 复核并另存 · {{saved.tracking.change_ids.length}} 项变化</p>
        <p v-if="saved?.evidence_warning" class="notice">{{saved.evidence_warning}}</p>
        <p v-if="stale" class="notice">{{stale}}</p>
        <div class="toggle" role="group" aria-label="单财年研究步骤">
          <button v-for="(name,k) in steps" :key="k" :aria-pressed="step===k" :disabled="sourceChange&&k!=='materials'" @click="changeStep(k)">{{name}}</button>
        </div>
      </template>
    </section>
    <p v-if="busy" role="status" class="muted">正在读取或保存单财年研究…</p>
    <div v-if="error" role="alert" class="notice edge">{{error}}
      <button v-if="retrySelection" @click="retrySelection()">重试</button>
      <button v-else @click="selectCompany(context?.code||code||stocks[0]?.code,date,release)">重新读取</button>
    </div>
    <p v-if="message" role="status" class="proof">{{message}}</p>
    <p v-if="conflict&&(step==='prices'||step==='draft')" role="alert" class="notice">{{labels[conflict.scenario]}}情景的「{{conflict.field}}」已包含实际月份，试算已暂停。请在预测审查中改填剩余月份的数值或清空该项。</p>
    <template v-if="context">
      <template v-if="step==='materials'">
        <FiscalMaterials :key="generation" :context="context" :edit="edit" :readonly="!!saved" @busy="busy=$event" @uploaded="$emit('uploaded',$event)"/>
        <div class="edge">
          <p class="muted" v-if="sourceChange">更改尚未纳入快照，页面数字仍为上次核对结果。</p>
          <button v-if="sourceChange" @click="edit=sources(context)">撤销资料更改</button>
          <button v-if="sourceChange" class="primary" @click="applySources">核对并更新资料快照</button>
          <button v-else class="primary" @click="changeStep('draft')">{{saved?'查看预测依据':'开始手填或审查 AI 建议'}} <Ico name="arrow"/></button>
        </div>
      </template>
      <template v-if="step==='draft'">
        <FiscalAdvisor v-if="!saved||ai" :key="generation" :context="context" :session="session" :active="active" :base="draft.scenarios.base"
          :readonly="!!saved" :ai="ai" @busy="busy=$event" @use="use"/>
        <div v-if="ai&&!saved" class="edge" :class="ai.mode==='mock'?'notice':'proof'">
          <span>{{ai.mode==='mock'?'模拟演练 · 不可保存为正式预测':ai.model}} · {{ai.id}}</span><button @click="manual">清空并全手填</button>
        </div>
        <FiscalDraft :key="generation" :draft="draft" :original="original?.draft" :context="context" :ai="ai" :readonly="!!saved"
          @removed="s=>delete prices.pe[s]"/>
        <FiscalResults v-if="projection" :context="context" :result="projection" :previous="previous?.result"/>
      </template>
      <template v-if="step==='prices'">
        <div v-if="saved" class="inline">
          <button @click="priceCopy()">新估值试算</button>
          <button v-for="q in record?.valuations" :key="q.id" :aria-pressed="quote?.id===q.id" @click="priceCopy(q)">回放 {{q.saved_at}} · {{q.id.slice(-6)}}</button>
        </div>
        <div v-if="quote" class="proof edge">
          <span>估值编号 {{quote.id}} · 公式 {{quote.valuation.formula}} · {{quote.saved_at}}</span>
          <button v-if="pricing&&!binding" @click="prepareBind" :disabled="!!saved?.evidence_warning"><Ico name="bell"/>绑定单财年提醒</button>
        </div>
        <section v-if="binding&&quote" class="panel stack" aria-label="确认估值绑定">
          <div class="edge">
            <h2>{{context.name}} · {{quote.code}} {{quote.share_class}} 股 · {{quote.target_year}} 财年</h2>
            <span class="tag">估值日 {{quote.date}} · 目标日 {{quote.prices.target_date}}</span>
          </div>
          <div class="inline">
            <b>买入观察 {{quote.valuation.buy_limit==null?'缺悲观约束，留空':num(quote.valuation.buy_limit,4)+' 元'}}</b>
            <b>减仓复核 {{num(quote.valuation.reduce_price,4)}} 元</b>
            <b>退出复核 {{num(quote.valuation.exit_price,4)}} 元</b>
          </div>
          <p v-if="binding.current" class="notice">将替换单财年绑定 {{binding.current.valuation_id}}。旧估值及复核记录会保留。</p>
          <p>以 {{binding.date}} 收盘批次核对。绑定后加入自选，保留手填与多年估值提醒。发现影响估值的变化会先暂停相应价格提醒。</p>
          <div class="inline">
            <button class="primary" @click="bind">{{binding.current?'确认改绑':'确认绑定'}}</button>
            <button @click="binding=undefined">取消</button>
          </div>
        </section>
        <p v-if="!saved" class="proof">这是未确认的预测试算。请先在预测审查中保存，再独立确认 PE。</p>
        <details v-if="projection" class="panel"><summary>基准 EPS {{num(projection.scenarios.base?.eps,4)}} 元 · 查看上游计算</summary>
          <FiscalResults :context="context" :result="projection" :previous="previous?.result"/>
        </details>
        <FiscalPrices :context="context" :draft="draft" :input="prices" :ai="ai" :result="valuation" :previous="previousPrice" :readonly="!!quote"/>
        <div v-if="saved&&!quote&&pricing&&!stale" class="panel stack">
          <p class="warn" v-if="issue">{{issue}}</p>
          <label class="check"><input type="checkbox" :disabled="!!issue||working||valuation?.base_price==null" v-model="peConfirmed">本人独立确认采用上述 PE、目标日及回报门槛</label>
          <button class="primary" :disabled="!peConfirmed||!!issue||working||valuation?.base_price==null" @click="savePrice">确认 PE 并保存估值</button>
        </div>
        <button v-if="!saved" @click="changeStep('draft')">返回预测审查</button>
      </template>
      <div v-if="calcError" role="alert" class="notice">{{calcError}}</div>
      <p v-if="pending" class="muted" role="status">正在本地复算…</p>
      <div v-if="step==='draft'" class="panel stack">
        <button @click="changeStep('prices')">试算单财年参考价</button>
        <template v-if="!saved">
          <p v-if="warning" class="warn">{{warning}} 改写后需填写理由。</p>
          <p v-if="ai?.mode==='mock'" class="notice">模拟稿不能确认为正式预测。可清空后改用全手填。</p>
          <template v-else>
            <label class="check"><input type="checkbox" v-model="approved" :disabled="!projection||!!warning">已核对资料、缺口、假设及审查记录，本次仅确认预测</label>
            <button class="primary" :disabled="working||!approved||!projection||!!warning" @click="save">确认并保存预测</button>
          </template>
        </template>
      </div>
      <template v-if="step==='review'&&archive">
        <section class="panel stack">
          <h2>预测版本 · {{context.name}}</h2>
          <p v-if="!archive.versions.length" class="muted">尚无单财年预测。多年模型仍在原估值记录中，旧记录没有单财年审查编号。</p>
          <div class="edge record" v-for="v in archive.versions.slice().reverse()" :key="v.id">
            <div><b>{{v.target_year}} 年 · 起点 {{v.period}} · v{{v.revision}}</b>
              <p class="muted">{{v.date}} 收盘 · {{v.release_id}} · {{v.saved_at}} · {{v.ai?'AI 辅助':'纯手填'}}</p>
            </div>
            <div class="inline">
              <button @click="restore(v,'draft')">回放假设</button>
              <button @click="restore(v,'prices')">查看估值</button>
              <button @click="restore(v,'review')">复盘</button>
            </div>
          </div>
        </section>
        <FiscalReview v-if="saved" :archive="archive" :version="saved" :note="note" @save="review"/>
      </template>
    </template>
  </fieldset>
</template>
<style scoped>
.fiscal{overflow-wrap:anywhere}
.fiscal .toggle{max-width:620px;margin:0}
.record{border-top:1px solid var(--line);padding-top:12px}
button[aria-pressed=true]{color:var(--sea);background:var(--light)}
@media(max-width:550px){
 .fiscal .toggle{display:grid;grid-template-columns:1fr 1fr}
 .fiscal .inline button{padding-inline:8px;font-size:13px}
 .fiscal .inline>select,.fiscal :deep(.trading-date),.fiscal :deep(.picker){width:100%}
}
</style>
