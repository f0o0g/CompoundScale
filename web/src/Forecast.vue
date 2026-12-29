<script setup lang="ts">
import {computed,ref,watch,onMounted} from 'vue'
import {api,errorText,num,type Detail} from './api'
import {downloadNote} from './downloadNote'
import {initialMethods,validateMethods,type Entry} from './methods'
import {cases,show,moves,type ForecastResult,type Plan} from './forecast'
import ValuationMethods from './ValuationMethods.vue'
import Scenarios from './Scenarios.vue'
import HistoryBands from './HistoryBands.vue'

import type {IndustryAnchor} from './industry'
const props=defineProps<{detail:Detail;replay?:Plan;anchor?:IndustryAnchor}>()
defineEmits<{open:[plan:Plan];alert:[plan:Plan]}>()
const {code,name,date,release_id:release,rolling,financials}=props.detail
const pages={overview:'买卖价格',scenario:'情景与敏感性',methods:'多模型估值',history:'历史分位',records:'估值记录'}
const page=ref<keyof typeof pages>('overview')
const plans=ref<Plan[]>([]),archiveBusy=ref(false),archiveError=ref(''),saved=ref(''),memo=ref('')
const url='/valuation/plans?code='+code
const prior=computed(()=>plans.value.find(p=>p.date<=date))
const methodEditor=ref<InstanceType<typeof ValuationMethods>>()
const methods=ref(initialMethods(false))
const seed=ref(''),note=ref('')
const entry=(n:number|null):Entry=>n==null?'':Number(n.toPrecision(8))
function initial(example:boolean){
  const price=example?15:rolling.close,eps=example?2:financials.eps
  const positive=eps!=null&&eps>0
  const policy=example?undefined:prior.value?.inputs
  return {
    example,price:entry(price),eps:entry(eps),terminal_eps:entry(example?2.3:positive?eps:null),
    pe:entry(example?12:positive&&price!=null?price/eps:null),
    years:5,annual:entry(example?0.6:financials.dividend),custom:false,dividends:[] as Entry[],
    required_pct:(policy?.required_pct??10) as Entry,margin_pct:(policy?.margin_pct??20) as Entry,
    review_pct:(policy?.review_pct??6) as Entry,exit_pct:(policy?.exit_pct??3) as Entry,
    bear:moves(-20),bull:moves(20),
    shares_yi:entry(example?5:null),parent_margin_pct:entry(example?10:null),revenue_yi:entry(example?115:null)
  }
}
const form=ref(initial(false))
function editByYear(){
  const f=form.value
  if(!f.dividends.length)f.dividends=Array(20).fill(f.annual)
  f.custom=true
}
const body=computed(()=>{
  const f=form.value
  return {price:f.price,eps:f.eps===''?null:f.eps,terminal_eps:f.terminal_eps,pe:f.pe,
    required_pct:f.required_pct,margin_pct:f.margin_pct,review_pct:f.review_pct,exit_pct:f.exit_pct,
    dividends:f.custom?f.dividends.slice(0,f.years):Array<Entry>(f.years).fill(f.annual),
    shares_yi:f.shares_yi===''?null:f.shares_yi,parent_margin_pct:f.parent_margin_pct===''?null:f.parent_margin_pct,
    revenue_yi:f.revenue_yi===''?null:f.revenue_yi,bear:{...f.bear},bull:{...f.bull}}
})
const validation=computed(()=>{
  const v=body.value
  const positive=(n:Entry)=>typeof n==='number'&&Number.isFinite(n)&&n>0
  const between=(n:Entry,min:number,max:number)=>typeof n==='number'&&n>=min&&n<=max
  if(!positive(v.price))return '请填写大于 0 的参考股价。'
  if(!between(v.required_pct,0,100))return '目标年化收益率须在 0% 至 100% 之间。'
  if(!between(v.margin_pct,0,99))return '安全边际须在 0% 至 99% 之间。'
  if(!between(v.review_pct,0,Number(v.required_pct))||!between(v.exit_pct,0,Number(v.review_pct)))
    return '年化回报门槛须满足 0% ≤ 退出复核 ≤ 减仓复核 ≤ 目标年化。'
  if(!positive(v.terminal_eps))return '请填写大于 0 的末年每股收益（EPS）。'
  if(!positive(v.pe))return '请填写大于 0 的末年市盈率（PE）。'
  if([v.shares_yi,v.revenue_yi,v.parent_margin_pct].some(n=>n!=null&&!positive(n))||Number(v.parent_margin_pct)>100)
    return '请检查「反推经营指标」中的股数、营收和归母净利率。可留空，填写时须为正，净利率不超过 100%。'
  const index=v.dividends.findIndex(d=>d!==0&&!positive(d))
  if(index>=0)return '请填写'+(form.value.custom?'第 '+(index+1)+' 年':'每年')+'的每股分红，假设不分红请填 0。'
  if(!Object.values(v.bear).every(n=>between(n,-100,0))||!Object.values(v.bull).every(n=>between(n,0,500)))
    return '在「情景与敏感性」中，悲观变动须在 −100% 至 0%，乐观变动须在 0% 至 500%。'
  return ''
})
const result=ref<ForecastResult>(),error=ref(''),retry=ref(0)
const base=computed(()=>result.value?.scenarios.base)
const safety=computed(()=>result.value?.discipline)
const reverse=computed(()=>result.value?.reverse)
const stance=computed(()=>{
  const b=base.value,p=form.value.price
  if(!b||p==='')return '等待计算'
  if(p>=b.exit_price)return '达到退出复核价'
  if(p>=b.review_price)return '达到减仓复核价'
  if(p<=b.buy_price)return safety.value?.bear_ok?'两项门槛均达标':'基准折价达标，悲观回报不足'
  if(p<=b.max_price)return '达到回报要求，折价不足'
  return '低于目标回报'
})
watch([body,retry],([inputs],_,onCleanup)=>{
  result.value=undefined
  error.value=''
  if(validation.value)return
  let active=true
  const timer=window.setTimeout(async()=>{
    try{
      const data=await api<ForecastResult>('/valuation/forecast','POST',inputs)
      if(active)result.value=data
    }catch(e){if(active)error.value=errorText(e)}
  },200)
  onCleanup(()=>{active=false;window.clearTimeout(timer)})
},{immediate:true})

const snapshot=computed(()=>JSON.stringify({date,release_id:release,inputs:body.value,methods:methods.value,memo:memo.value}))
const dirty=computed(()=>!form.value.example&&seed.value!==snapshot.value)
seed.value=snapshot.value
function canLeave(){
  if(archiveBusy.value)return false
  return !dirty.value||window.confirm('本次估值尚未保存。确定放弃修改吗？')
}
defineExpose({canLeave,example:computed(()=>form.value.example)})
function defaults(example:boolean){
  if(!canLeave())return
  form.value=initial(example)
  methods.value=initialMethods(example)
  memo.value='';note.value='';saved.value=''
  seed.value=snapshot.value
  page.value='overview'
}
function restore(p:Plan,current=false){
  if(!validateMethods(p.methods)){archiveError.value='记录的多模型格式不兼容。';return}
  if(current&&!canLeave())return
  const input=p.inputs,dividends=input.dividends
  const isFlat=dividends.every(n=>n===dividends[0])
  form.value={...initial(false),...input,eps:input.eps??'',price:current?rolling.close??'':input.price,
    shares_yi:input.shares_yi??'',parent_margin_pct:input.parent_margin_pct??'',revenue_yi:input.revenue_yi??'',
    years:dividends.length,annual:dividends[0],custom:!isFlat,
    dividends:isFlat?[]:Array.from({length:20},(_,i)=>dividends[i]??dividends.at(-1)!),
    bear:{...input.bear},bull:{...input.bull}}
  methods.value=JSON.parse(JSON.stringify(p.methods))
  memo.value=p.memo
  note.value=(current?'按所选日收盘价重算，其他假设沿用 ':'已还原 ')+p.date+' 的估值 · 保存于 '+p.saved_at
  if(!current)seed.value=snapshot.value
  saved.value='';page.value='overview'
}
async function archive(action:'GET'|'POST'|'DELETE',id=''){
  if(archiveBusy.value)return
  if(action==='POST'&&(form.value.example||!result.value))return
  if(action==='DELETE'&&!window.confirm('确定删除这条估值记录吗？删除后无法恢复。'))return
  archiveBusy.value=true;archiveError.value='';saved.value=''
  const data=snapshot.value
  try{
    const reply=await api<{plans:Plan[]}>(url+(id?'&id='+id:''),action,action==='POST'?JSON.parse(data):undefined)
    plans.value=reply.plans
    if(action==='GET'&&!dirty.value&&!form.value.example&&!props.replay&&!note.value){
      form.value=initial(false)
      seed.value=snapshot.value
    }
    if(action==='POST'){seed.value=data;saved.value='已保存 · '+plans.value[0].saved_at}
    if(action==='DELETE')saved.value='已删除所选版本'
  }catch(e){archiveError.value=errorText(e)}
  finally{archiveBusy.value=false}
}
onMounted(async()=>{
  if(props.replay)restore(props.replay)
  await archive('GET')
  if(props.anchor&&!props.replay&&!dirty.value&&!form.value.example){
    const p=props.anchor
    if(p.code!==code||p.date!==date||p.release!==release){
      archiveError.value='行业预测与当前证券、日期或批次不匹配。'
      return
    }
    form.value.terminal_eps=''
    form.value.pe=''
    form.value.annual=''
    note.value='关联 '+p.year+' 年行业预测 v'+p.version+'，EPS '+num(p.eps,4)+' 元，DPS '+num(p.dps,4)+' 元。基期保留年报实绩。'
    memo.value=note.value+' 预测编号 '+p.id
  }
})
function useMedian(pe:number){
  form.value.pe=Number(pe.toPrecision(8))
  page.value='overview'
  note.value='已填入所选窗口的历史 PE 中位数，请复核盈利口径与可比性。'
}
const comparison={terminal_price:'期末卖出价',max_price:'折现价值',buy_price:'折后买入价',review_price:'减仓复核价',exit_price:'退出复核价',margin_pct:'当前安全边际',irr_pct:'预期年化回报'}
function exportNote(){
  const model=result.value,f=body.value
  const title=form.value.example?'教学示例':name+' '+code
  const lines=[
    '# '+title+' · '+form.value.years+' 年估值测算',
    form.value.example?'独立教学假设，与个股无关。':'行情基准日 '+date+' · 收盘 '+show(rolling.close,' 元')+' · 数据版本 '+release,
    '', '## 测算假设',
    '- 参考股价 '+f.price+' 元，持有 '+form.value.years+' 年',
    '- 目标年化 '+f.required_pct+'%，额外安全边际 '+f.margin_pct+'%，减仓复核 '+f.review_pct+'%，退出复核 '+f.exit_pct+'%',
    '- 基期 EPS '+(f.eps??'未填')+'，末年 EPS '+(f.terminal_eps||'未填')+' 元，末年 PE '+(f.pe||'未填')+' 倍',
    '- 各年末每股分红（元） '+f.dividends.map(n=>n===''?'未填':n).join('、'),
    '', '## 情景对照','按年末分红、末年除息后卖出测算，未计税费。复核价按今天的预期回报倒推，供重新评估使用。'
  ]
  if(model){
    for(const key of Object.keys(cases) as (keyof typeof cases)[]){
      const s=model.scenarios[key]
      lines.push('','### '+cases[key]+'情景',
        '- 末年 EPS '+show(s.terminal_eps)+'，PE '+show(s.pe)+' 倍，各年股息 '+s.dividends.map(n=>show(n)).join('、'),
        '- 折现价值 '+show(s.max_price)+' 元，安全边际 '+show(s.margin_pct,'%')+'，年化回报 '+show(s.irr_pct,'%'),
        '- 折后买入价 '+show(s.buy_price)+' 元，减仓复核 '+show(s.review_price)+' 元，退出复核 '+show(s.exit_price)+' 元，期末卖出价 '+show(s.terminal_price)+' 元')
      if(!s.max_price)lines.push('全部回款为零，按本金全损显示 −100%。')
    }
    const r=model.reverse
    const d=model.discipline
    lines.push('', '## 双重条件与经营假设',
      '- 同时满足基准安全边际与悲观回报的价格上限约 '+num(d.ceiling,4)+' 元。基准折价'+(d.base_ok?'达标':'不足')+'，悲观回报'+(d.bear_ok?'达标':'不足')+'。按未舍入值判断。',
      '- 保留折价所需最低现值 '+show(d.required_value,' 元')+'，末年 EPS 至少 '+num(d.terminal_eps,4)+' 元，或固定盈利时 PE 至少 '+show(d.pe,' 倍'),
      '- 加权平均股数（亿股） '+(f.shares_yi??'未填')+'，假设归母净利率 '+show(f.parent_margin_pct,'%')+'，末年营收 '+show(f.revenue_yi,' 亿元'),
      '- 固定归母净利率所需营收 '+show(d.revenue_yi,' 亿元')+'，固定营收所需归母净利率 '+show(d.parent_margin_pct,'%'),
      '', '## 反向估值',
      '- 按设定分红，所需末年股价 '+show(r.terminal_price,' 元'),
      '- 固定末年 PE，所需 EPS '+show(r.terminal_eps,' 元')+'，隐含年复合增速 '+show(r.growth_pct,'%'),
      '- 固定末年 EPS，所需 PE '+show(r.pe,' 倍'),
      '- 固定基准终值，所需等额年股息 '+show(r.level_dividend,' 元'),r.reason)
  }else lines.push(validation.value||error.value||'主模型尚未完成计算。')
  lines.push(...(methodEditor.value?.noteLines()??[]),'','## 复盘',memo.value||'哪些经营假设需要验证？哪些变化会推翻判断？')
  downloadNote((form.value.example?'教学示例':code+'-'+date)+'-估值测算.md',lines)
}
</script>
<template>
  <div class="stack forecast">
    <div class="edge tools">
      <div class="inline">
        <button type="button" v-if="!form.example" @click="defaults(true)">载入教学示例</button>
        <span v-else class="demo">教学示例 · 与个股无关</span>
        <button type="button" class="text" @click="defaults(false)"><Ico name="refresh"/>恢复个股基准</button>
      </div>
      <div class="inline">
        <small v-if="!form.example" role="status">{{dirty?'修改未保存':saved||(!replay&&prior?'已沿用该公司的回报门槛与安全边际':'')}}</small>
        <button type="button" class="text" :disabled="methodEditor?.pending||(!result&&!validation&&!error)" @click="exportNote"><Ico name="notes"/>导出测算笔记 (.md)</button>
        <button type="button" class="primary" :disabled="form.example||archiveBusy||!result" @click="archive('POST')">保存估值</button>
        <button v-if="!form.example&&saved.startsWith('已保存')&&!dirty&&plans[0]" type="button" @click="$emit('alert',plans[0])"><Ico name="bell"/>设置估值提醒</button>
      </div>
    </div>
    <p v-if="archiveError" class="notice" role="alert">{{archiveError}} <button class="text" @click="archive('GET')">重读记录</button></p>
    <div class="inputs common cols four">
      <label>参考股价（元）<input v-model.number="form.price" type="number" min="0" step="any" placeholder="待填写"></label>
      <label>持有年限<select v-model.number="form.years"><option v-for="y in 20" :key="y" :value="y">{{y}} 年</option></select></label>
      <label>目标年化收益率（%）<input v-model.number="form.required_pct" type="number" min="0" max="100" step="any"></label>
      <label>安全边际（%）<input v-model.number="form.margin_pct" type="number" min="0" max="99" step="any"></label>
    </div>
    <div class="subnav" role="group" aria-label="估值工具">
      <button v-for="(label,key) in pages" :key="key" :disabled="key==='history'&&form.example" :aria-pressed="page===key" @click="page=key">{{label}}<small v-if="key==='records'">{{plans.length}}</small></button>
    </div>
    <p v-if="note" class="muted">{{note}}</p>
    <p v-if="validation||error" class="notice" role="alert">买卖价格暂不可用。{{validation||error}}
      <button v-if="error" type="button" class="text" @click="retry++">重试</button>
      <button v-else-if="page!=='overview'" type="button" class="text" @click="page='overview'">查看基准假设</button>
    </p>
    <div v-show="page==='overview'" class="model">
      <section class="panel stack inputs">
        <div class="edge">
          <h2>基准假设</h2>
          <small role="status">{{error?'计算失败':validation?'待补充':result?'已自动计算':'计算中…'}}</small>
        </div>
        <div class="cols">
          <label>基期 EPS（元）<input v-model.number="form.eps" type="number" step="any" placeholder="可选"></label>
          <label>末年 EPS（元）<input v-model.number="form.terminal_eps" type="number" step="any" min="0" placeholder="待填写"></label>
          <label>末年 PE（倍）<input v-model.number="form.pe" type="number" step="any" min="0" placeholder="待填写"></label>
          <div>
            <span class="label">年末分红方式</span>
            <div class="toggle">
              <button type="button" :aria-pressed="!form.custom" @click="form.custom=false">等额</button>
              <button type="button" :aria-pressed="form.custom" @click="editByYear">逐年</button>
            </div>
          </div>
          <label v-if="!form.custom" class="full">每年每股分红（元）<input v-model.number="form.annual" type="number" step="any" min="0" placeholder="待填写，不分红填 0"></label>
          <fieldset v-else class="full">
            <legend class="label">逐年每股分红（元）</legend>
            <div class="annual">
              <label v-for="y in form.years" :key="y">第 {{y}} 年<input v-model.number="form.dividends[y-1]" type="number" step="any" min="0" placeholder="待填写"></label>
            </div>
          </fieldset>
        </div>
        <small v-if="!form.example&&props.anchor&&memo.includes(props.anchor.id)">行业预测仅供单年对照。请独立填写末年 EPS、PE 和持有期分红。按收款日折现请使用「单财年估值」。</small>
        <small v-else-if="!form.example">初始末年 EPS 和 PE 按基期盈利与收盘价估算，年股息默认沿用滚动派现。请按经营预期调整，留意特别分红。</small>
        <div class="stack divided">
          <h2>持有回报门槛</h2>
          <div class="cols">
            <label>减仓复核年化（%）<input v-model.number="form.review_pct" type="number" min="0" max="100" step="any"></label>
            <label>退出复核年化（%）<input v-model.number="form.exit_pct" type="number" min="0" max="100" step="any"></label>
          </div>
          <small>从参考价继续持有的预期回报降至门槛时，复核投资逻辑、机会成本和持仓集中度。门槛仅供试算。</small>
          <label>假设与复核笔记<textarea rows="3" v-model="memo" maxlength="1200" placeholder="盈利依据、风险、需要重新估值的条件…"></textarea></label>
        </div>
      </section>
      <div class="stack results-side">
        <section class="panel stack forward">
          <div class="edge"><h2>{{form.years}} 年 · 基准估值</h2><span class="tag">{{stance}}</span></div>
          <div class="headline">
            <div>折后买入价（元）<strong>{{show(base?.buy_price)}}</strong></div>
            <div>当前安全边际<strong>{{show(base?.margin_pct,'%')}}</strong></div>
            <div>预期年化回报<strong>{{show(base?.irr_pct,'%')}}</strong></div>
          </div>
          <div class="edge breakdown"><span>股息现值 {{show(base?.dividend_pv,' 元')}}</span><span>终值现值 {{show(base?.terminal_pv,' 元')}} · 占比 {{show(base?.terminal_weight_pct,'%')}}</span></div>
          <div class="composition" aria-hidden="true"><span v-if="base" :style="{width:100*base.dividend_pv/base.max_price+'%'}"></span></div>
          <div class="edge conservative">
            <div>同时满足基准折价和悲观回报的价格上限
              <p>基准折后价与悲观现值取低，按未舍入值判断</p>
            </div>
            <b>{{num(safety?.ceiling,4)}} 元</b>
          </div>
        </section>
        <section class="panel stack pricing">
          <div class="edge"><h2>价格与持有回报</h2><small>元 / 股 · 按估值基准日折现</small></div>
          <div class="levels">
            <div><small>买入价上限</small><b>{{show(base?.max_price)}}</b><span>年化 {{form.required_pct}}%</span></div>
            <div><small>减仓复核价</small><b>{{show(base?.review_price)}}</b><span>年化 {{form.review_pct}}%</span></div>
            <div><small>退出复核价</small><b>{{show(base?.exit_price)}}</b><span>年化 {{form.exit_pct}}%</span></div>
          </div>
          <small>按复核价买入并持有至期末，预期年化回报恰好达到对应门槛。第 {{form.years}} 年收息后的预计卖出价为 {{show(base?.terminal_price,' 元')}}。均未扣税费。</small>
          <details>
            <summary>查看不同回报要求对应的价格</summary>
            <div class="ladder" v-for="x in result?.ladder" :key="x.rate_pct">
              <b>{{x.rate_pct}}%</b><span><i :style="{width:100*x.price/(result?.ladder[0].price||1)+'%'}"></i></span><b>{{show(x.price,' 元')}}</b>
            </div>
            <small>按目标年化折现每年股息和末年卖出价，得出买入价上限。折后买入价再乘以一减安全边际，其他复核价不再打折。</small>
          </details>
        </section>
        <section class="panel stack reverse">
          <div class="edge"><h2>反向估值</h2><span class="tag">参考价 {{show(body.price,' 元')}}</span></div>
          <div class="reverse-body">
            <div>
              <small>所需 EPS 复合增速</small>
              <strong>{{show(reverse?.growth_pct,'%')}}</strong>
            </div>
            <dl>
              <dt>按设定分红，末年股价</dt><dd>{{show(reverse?.terminal_price,' 元')}}</dd>
              <dt>固定末年 PE，所需 EPS</dt><dd>{{show(reverse?.terminal_eps,' 元')}}</dd>
              <dt>固定末年 EPS，所需 PE</dt><dd>{{show(reverse?.pe,' 倍')}}</dd>
              <dt>固定基准终值，等额年股息</dt><dd>{{show(reverse?.level_dividend,' 元')}}</dd>
            </dl>
          </div>
          <p v-if="reverse?.reason" class="warn">{{reverse.reason}}</p>
          <details><summary>如何理解隐含预期？</summary>
            <p>按目标年化将参考价减股息现值后的差额复利 {{form.years}} 年，反推所需末年股价。分别固定末年 PE 或 EPS 求另一项。计算盈利增速需基期 EPS 为正。</p>
            <p>等额股息单独反推，固定基准终值后求每年需要收到的金额。反向估值不再扣安全边际，横线表示无合适的非负解或数据不足。</p>
          </details>
        </section>
      </div>
    </div>
    <section v-show="page==='overview'" class="panel stack business">
      <div class="edge"><h2>反推经营指标</h2><small>在目标回报之外，保留额外 {{form.margin_pct}}% 安全边际</small></div>
      <div class="cols four">
        <div>所需最低现值<b>{{show(safety?.required_value,' 元')}}</b></div>
        <div>固定 PE，末年 EPS 至少<b>{{num(safety?.terminal_eps,4)}} 元</b></div>
        <div>固定 EPS，末年 PE 至少<b>{{show(safety?.pe,' 倍')}}</b></div>
        <div>{{(safety?.eps_room_pct??0)<0?'末年 EPS 还需上调':'末年 EPS 可下调'}}<b>{{show(safety?Math.abs(safety.eps_room_pct):null,'%')}}</b></div>
      </div>
      <div class="cols business-inputs">
        <label>加权平均股数（亿股）<input v-model.number="form.shares_yi" type="number" min="0" step="any" placeholder="可选"></label>
        <label>末年归母净利率（%）<input v-model.number="form.parent_margin_pct" type="number" min="0" max="100" step="any" placeholder="可选"></label>
        <label>末年营业收入（亿元）<input v-model.number="form.revenue_yi" type="number" min="0" step="any" placeholder="可选"></label>
      </div>
      <div class="inline">
        <span>固定利润率，所需营收 <b>{{show(safety?.revenue_yi,' 亿元')}}</b></span>
        <span>固定营收，所需归母净利率 <b>{{show(safety?.parent_margin_pct,'%')}}</b></span>
      </div>
      <small>用参考价除以一减安全边际得到最低现值，扣除股息现值后反推末年股价。分别固定一个变量，其他假设不变。若股息现值已足够，所需末年股价下限按零计。股数与营收、净利率均可手填，请核对未来股本变化。</small>
    </section>
    <Scenarios v-show="page==='scenario'" v-model:bear="form.bear" v-model:bull="form.bull" :price="form.price" :result="result"/>
    <section v-if="page==='scenario'||page==='overview'" class="panel stack comparison">
      <div class="edge">
        <h2>三种情景对照 <small>元 / 股</small></h2>
        <button v-if="page==='overview'" class="text" @click="page='scenario'">调整情景与敏感性 <Ico name="arrow"/></button>
      </div>
      <div class="table-wrap">
        <table><thead><tr><th scope="col">指标</th><th v-for="(label,key) in cases" :key="key" scope="col">{{label}}</th></tr></thead>
          <tbody><tr v-for="(label,field) in comparison" :key="field">
            <th scope="row">{{label}}</th>
            <td v-for="(_,key) in cases" :key="key">{{show(result?.scenarios[key][field],field.endsWith('_pct')?'%':'')}}</td>
          </tr></tbody>
        </table>
      </div>
      <small>悲观与乐观情景可独立调整末年 EPS、PE 和每年分红。年化回报以参考价和未来现金回款计算内部收益率，全部回款为零时按全损显示 −100%。</small>
    </section>
    <ValuationMethods v-show="page==='methods'" ref="methodEditor" v-model="methods" :price="form.price" :required="form.required_pct" :margin="form.margin_pct" :years="form.years" :dividends="body.dividends" :eps="form.eps" :pe="form.pe" :example="form.example"/>
    <HistoryBands v-if="page==='history'&&!form.example" :data="detail.percentiles" :date="date" @use="useMedian"/>
    <section v-if="page==='records'" class="panel stack records">
      <div class="edge"><h2>{{name}} · 私人估值记录</h2><button class="text" :disabled="archiveBusy" @click="archive('GET')"><Ico name="refresh"/>刷新记录</button></div>
      <p class="muted">每次保存新增一个版本，记录基准估值、情景参数、多模型输入和复核笔记。下次打开该公司时，只沿用交易日不晚于所选日的最近保存版本中的回报门槛和安全边际。教学示例仅可导出。</p>
      <p v-if="!plans.length" class="empty">{{archiveBusy?'正在读取记录…':'尚无记录。完成买卖价格测算后，点击上方「保存估值」。'}}</p>
      <article v-for="p in plans" :key="p.id" class="stack saved">
        <div class="edge">
          <div><b>{{p.date}} · {{p.inputs.dividends.length}} 年</b> <small>保存于 {{p.saved_at}}　{{p.formula}}</small></div>
          <div class="inline">
            <button :disabled="archiveBusy" @click="$emit('open',p)">按原版本复算</button>
            <button :disabled="archiveBusy" @click="$emit('alert',p)">设置估值提醒</button>
            <button :disabled="archiveBusy||rolling.close==null||p.date>date" @click="restore(p,true)">沿用假设换收盘价</button>
            <button class="text warn" :disabled="archiveBusy" @click="archive('DELETE',p.id)">删除</button>
          </div>
        </div>
        <div class="cols four">
          <div>参考价 <b>{{show(p.inputs.price,' 元')}}</b></div>
          <div>折后买入 <b>{{show(p.base.buy_price,' 元')}}</b></div>
          <div>减仓复核 <b>{{show(p.base.review_price,' 元')}}</b></div>
          <div>退出复核 <b>{{show(p.base.exit_price,' 元')}}</b></div>
        </div>
        <small>目标 {{p.inputs.required_pct}}% · 安全边际 {{p.inputs.margin_pct}}% · 双重条件上限 {{show(p.discipline.ceiling,' 元')}} · 预期年化 {{show(p.base.irr_pct,'%')}} · 数据版本 {{p.release_id}}</small>
        <p v-if="p.memo">{{p.memo}}</p>
      </article>
    </section>
  </div>
</template>
<style scoped>
.forecast{gap:14px;overflow-wrap:anywhere}
.tools{gap:8px}
.tools button{font-size:13px;min-height:34px}
.inputs.cols,.inputs .cols{gap:14px}
.common{padding:15px 20px;background:#fff;border:1px solid var(--line);border-radius:12px}
.subnav{display:flex;flex-wrap:wrap;gap:6px;border-bottom:1px solid var(--line)}
.subnav button{background:none;border:0;color:#59726a;min-height:40px;border-radius:0;border-bottom:3px solid transparent}
.subnav button[aria-pressed=true]{color:var(--sea);border-color:var(--sea)}
.subnav small{background:#e1ebe5;padding:0 6px;border-radius:5px}
.model{display:grid;grid-template-columns:minmax(335px,1fr) minmax(0,2fr);align-items:start;gap:16px}
.divided{border-top:1px solid var(--line);padding-top:16px}
.full{grid-column:1/-1}
.annual{display:grid;grid-template-columns:repeat(auto-fit,minmax(83px,1fr));gap:8px;margin-top:6px}
.annual input{padding-inline:6px}
.results-side,.pricing,.reverse,.forward,.comparison,.saved{gap:12px}
.forward{background:var(--deep);color:white;border-color:transparent}
.forward .tag{background:#ffffff18;color:#daf3bf}
.headline,.levels{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:10px;font-size:13px}
.headline{color:#d3e6de}
.headline strong,.reverse strong{display:block;font-size:clamp(26px,2.5vw,34px);line-height:1.3;color:#d1eab2;margin-top:4px}
.headline>div+div,.levels>div+div{border-left:1px solid #ffffff25;padding-left:18px}
.levels>div+div{border-color:var(--line)}
.levels b{display:block;font-size:22px;color:var(--sea)}
.levels span{color:var(--muted);font-size:12px}
.composition{height:6px;background:#6ba692;border-radius:4px;overflow:hidden}
.composition span{display:block;height:100%;background:#d1eab2}
.conservative{border-top:1px solid #ffffff35;padding-top:12px;font-size:13px}
.conservative p{font-size:12px;color:#c4e2d7;margin-top:2px}
.conservative b{font-size:22px;color:#d1eab2}
.business .four{background:#f3f7f4;padding:15px;border-radius:9px;font-size:13px}
.business .four b{display:block;font-size:21px;color:var(--sea);margin-top:3px}
.business-inputs{grid-template-columns:repeat(3,minmax(0,1fr))}
.business .inline{gap:12px 30px}
.business .inline b{color:var(--sea)}
.breakdown{font-size:12px;color:#d3e6de;gap:4px;margin:5px 0 -4px}
.breakdown span:before{content:"";display:inline-block;width:7px;height:7px;border-radius:50%;background:#d1eab2;margin-right:5px}
.breakdown span+span:before{background:#6ba692}
.reverse-body{display:grid;grid-template-columns:1fr 2fr;align-items:center;gap:12px}
.reverse strong{color:var(--sea)}
.reverse dl{grid-template-columns:minmax(0,1fr) minmax(0,auto);align-items:baseline;gap:6px}
.reverse dd{font-size:14px}
.ladder{display:grid;grid-template-columns:60px 1fr minmax(85px,auto);align-items:center;gap:10px;margin:8px 0;font-size:13px}
.ladder b:last-child{text-align:right}
.ladder span,.ladder i{display:block;height:8px;background:#e5f0ea;border-radius:4px}
.ladder i{background:#66a991}
.comparison table{table-layout:fixed;white-space:normal}
.comparison th,.comparison td{padding-block:7px}
.comparison th:first-child{width:29%}
.comparison tbody th{background:transparent}
.comparison tr>:nth-child(3){background:var(--light);color:var(--sea);font-weight:600}
details p{margin-top:8px}
.saved{border-top:1px solid var(--line);padding-top:16px}
.saved p{white-space:pre-wrap}
.saved .cols{padding:13px;border-radius:8px;background:#f4f7f5}
.saved .cols b{display:block;font-size:18px}
@media(max-width:990px){
 .model{grid-template-columns:100%}
 .model .inputs .cols{grid-template-columns:repeat(4,minmax(0,1fr))}
 .model .divided{padding-top:0;border:0}
 .divided textarea{min-height:65px}
}
@media(max-width:750px){
 .forecast{gap:10px}
 .forward{order:-1}
 .model,.results-side{display:contents}
 .model .inputs{order:0}
 .common,.tools,.subnav,.forecast>.notice,.forecast>.muted{order:-2}
 .business-inputs{grid-template-columns:1fr 1fr}
 .business .four b{font-size:17px}
 .model .inputs .cols,.inputs.common,.saved .cols{grid-template-columns:repeat(2,minmax(0,1fr));gap:10px}
 .inputs.common{padding:12px}
 .inputs input,.inputs select{font-size:16px;padding-inline:7px}
 .inputs label,.inputs .label{font-size:12px}
 .tools .inline{gap:5px}
 .tools button{font-size:12px;padding-inline:7px}
 .subnav{gap:3px;justify-content:space-between}
 .subnav button{font-size:12px;padding:4px 1px;gap:2px}
 .subnav small{padding:0 3px}
 .reverse-body{grid-template-columns:100%}
 .headline>div+div,.levels>div+div{padding-left:7px}
 .levels b,.headline strong{font-size:clamp(16px,4vw,22px)}
 .levels,.headline{font-size:12px;gap:4px}
 .comparison th,.comparison td{font-size:12px;padding-inline:3px}
 .saved button{padding-inline:6px;font-size:12px}
 .saved .inline{gap:5px}
}
</style>
