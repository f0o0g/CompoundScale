<script setup lang="ts">
import {ref,computed,watch} from 'vue'
import {api,metrics,names,basisNames,params,display,dpsDisplay,num,errorText,type Detail,type Basis,type Key,type View} from './api'
import FinancialHistory from './FinancialHistory.vue'
import DisclosureHistory from './DisclosureHistory.vue'
import Liquidity from './Liquidity.vue'
import TradingDayPicker from './TradingDayPicker.vue'
const props=defineProps<{code:string;initialDate:string;initialView:View;basis:Basis;initialMetric?:Key;release?:string;watched?:boolean;fromPortfolio:boolean;saving:boolean}>()
const emit=defineEmits<{back:[];research:[stats?:boolean];valuation:[];favorite:[];rules:[]}>()
const date=ref(props.initialDate),view=ref(props.initialView),detail=ref<Detail>(),error=ref(''),busy=ref(false)
const context=computed(()=>{
 const row=detail.value
 if(!row||busy.value||error.value||row.code!==props.code)return
 return {code:row.code,date:row.date,release:row.release_id}
})
defineExpose({context})
const pages={summary:'估值概览',financials:'十年财务',disclosures:'披露核验',liquidity:'偿债压力',forecast:'买入价与反向估值'} as const
const page=ref<keyof typeof pages>('summary'),openedLiquidity=ref(false)
function switchPage(next:keyof typeof pages){
  if(next==='forecast'){if(context.value)emit('valuation');return}
  if(next==='liquidity')openedLiquidity.value=true
  page.value=next
}
const annual=computed(()=>detail.value?.financials)
let revision=0
async function load(){
 const id=++revision
 busy.value=true;error.value=''
 try{
  const result=await api<Detail>('/securities/'+encodeURIComponent(props.code)+'/history?'+params({date:date.value,view:view.value,release_id:props.release||''}))
  if(id===revision){detail.value=result;hovered.value=null}
 }catch(e){if(id===revision)error.value=errorText(e)}
 finally{if(id===revision)busy.value=false}
}
watch([date,view,()=>props.release,()=>props.code],load,{immediate:true})
const metric=ref<Key>(props.initialMetric??'pe'),basis=ref(props.basis),choices:Basis[]=['rolling','annual']
const proof=computed(()=>detail.value?.evidence?.[basis.value]?.[metric.value])
const seriesKey=ref<Key|'close'>(props.initialMetric??'pe')
const seriesNames={...names,close:'收盘价'}
const hovered=ref<number|null>(null)
const chart=computed(()=>{
  const rows=(detail.value?.history || []).map(r=>basis.value==='annual'?{...r,...r.annual}:r)
  const vals = rows.map(r=>r[seriesKey.value])
  const valid=vals.filter((v):v is number=>v!=null)
  const high=Math.max(...valid),low=Math.min(...valid),spread=high-low || 1
  const x=(i:number)=>vals.length<=1?350:10+680*i/(vals.length-1)
  const y=(v:number)=>high===low?100:182-164*(v-low)/spread
  const path=vals.map((v,i)=>v==null?'':(vals[i-1]==null?'M':'L')+x(i)+' '+y(v)).join(' ')
  const points=vals.flatMap((v,i)=>v!=null&&(vals.length<70||vals[i+1]==null||vals[i-1]==null)?[{x:x(i),y:y(v)}]:[])
  const index=hovered.value??(rows.length-1)
  const active=vals[index]
  return {path,points,high,low,row:rows[index],first:rows[0]?.date,last:rows.at(-1)?.date,x:x(index),y:active==null?null:y(active),count:rows.length}
})
function track(event:PointerEvent){
 const bounds=(event.currentTarget as Element).getBoundingClientRect()
 const ratio=((event.clientX-bounds.left)/bounds.width*700-10)/680
 hovered.value=Math.round(Math.max(0,Math.min(1,ratio))*(chart.value.count-1))
}
function safeLink(value:string){return /^https?:\/\/\S+$/i.test(value)}
</script>
<template>
  <button class="text" @click="$emit('back')"><Ico name="back"/> {{fromPortfolio?'返回我的组合':'返回筛选结果'}}</button>
  <p v-if="error" class="notice" role="alert">{{error}} <button @click="load">重试</button></p>
  <div class="empty" v-if="!detail&&busy">正在读取个股数据…</div>
  <div v-if="detail&&!error" class="stack" :inert="busy" :class="{loading:busy}">
    <div class="titlebar">
      <div><h1>{{detail.name}} <small>{{code}}</small></h1><p class="muted">{{detail.industry}}　/　收盘 {{num(detail.rolling.close)}} 元</p></div>
      <div class="inline">
        <button class="star" :aria-pressed="watched" :disabled="saving" @click="$emit('favorite')"><Ico name="star"/>{{watched?'移出自选':'加入自选'}}</button>
        <button v-if="watched" @click="$emit('rules')">设置提醒</button>
        <TradingDayPicker v-model="date" label="个股交易日" :dates="detail.dates||[detail.date]" :disabled="busy"/>
        <select v-model="view" aria-label="个股估值视角"><option value="a">A 股视角</option><option value="whole">公司整体</option></select>
        <button @click="$emit('research',true)">个股统计</button>
        <button class="primary" @click="$emit('research')">发起研究<Ico name="arrow"/></button>
      </div>
    </div>
    <div class="toggle pages" role="group" aria-label="个股研究">
      <button v-for="(title,key) in pages" :key="key" :aria-pressed="page===key" @click="switchPage(key)">{{title}}</button>
    </div>
    <FinancialHistory v-if="annual" v-show="page==='financials'" :data="annual" :date="detail.date" @forecast="switchPage('forecast')" @liquidity="switchPage('liquidity')"/>
    <DisclosureHistory v-if="page==='disclosures'" :code="detail.code" :date="detail.date" :release="detail.release_id"/>
    <Liquidity v-if="annual&&openedLiquidity" v-show="page==='liquidity'" :key="code+detail.date" :code="code" :name="detail.name" :release="release" :date="detail.date" :data="annual"/>
    <template v-if="page==='summary'">
    <div class="split">
      <section class="panel stack">
        <div><h2>估值对照</h2><small>选择市盈率、市净率或总额股息率查看计算依据</small></div>
        <table class="comparison">
          <thead><tr><th>指标</th><th>滚动 / 最新</th><th>年报</th></tr></thead>
          <tbody>
            <tr v-for="k in metrics" :key="k"><td>{{names[k]}}</td>
            <td v-for="b in choices" :key="b"><button :aria-pressed="basis===b&&metric===k" @click="metric=k;basis=b" :class="{warn:detail[b][k]==null}">{{display(detail[b],k)}}</button></td></tr>
            <tr><td>每股派息率</td><td v-for="b in choices" :key="b" :class="{warn:detail[b].dps_yield==null}">{{dpsDisplay(detail[b])}}</td></tr>
            <tr><td>报告期</td><td v-for="b in choices" :key="b">{{detail[b].period||'—'}}</td></tr>
          </tbody>
        </table>
        <div class="proof">
          <p>每股派息率 = A 股已实施的税前每股派息合计 ÷ 当日收盘价 × 100%，未复权。送转股前后的每股金额可能不可比。</p>
          <p>滚动派息 {{num(detail.rolling.dps_total,4)}} 元/股　年报派息 {{num(detail.annual.dps_total,4)}} 元/股</p>
          <small>总额股息率单独核算。派现总额无法核实时，不以每股派息率代替。</small>
        </div>
      </section>
      <section class="panel stack">
        <div class="edge"><h2>计算依据</h2><span class="tag">{{metric==='pb'&&basis==='rolling'?'最新':basisNames[basis]}}{{names[metric]}}</span></div>
        <template v-if="proof">
          <p v-if="proof.reason" class="warn">{{proof.reason}}</p>
          <div class="proof"><p>{{proof.formula}}</p><p>分子 {{typeof proof.numerator==='number'?num(proof.numerator):'—'}} 元<br>分母 {{typeof proof.denominator==='number'?num(proof.denominator):'—'}} 元</p></div>
          <div class="sources"><p v-for="(item,i) in proof.sources" :key="i">
            <a v-if="safeLink(item)" :href="item" target="_blank" rel="noopener noreferrer">{{item}}</a><span v-else>{{item}}</span>
          </p></div>
        </template><p v-else>暂无可核对的依据</p>
      </section>
    </div>
    <section class="panel stack">
      <div class="edge"><div><h2>历史走势</h2><small>{{basis==='annual'?'年报':'滚动及最新'}}口径 · 选择上表口径切换走势 · 缺失区间断开显示</small></div>
        <select aria-label="走势图指标" v-model="seriesKey"><option v-for="(label,key) in seriesNames" :value="key" :key="key">{{label}}</option></select>
      </div>
      <template v-if="chart.points.length">
        <div class="edge"><b>{{chart.row?.date}}　{{num(chart.row?.[seriesKey])}}{{seriesKey==='yield'?'%':''}}</b><small>最低 {{num(chart.low)}}　最高 {{num(chart.high)}}</small></div>
        <svg class="chart" viewBox="0 0 700 200" preserveAspectRatio="none" @pointermove="track" @pointerdown="track" @pointerleave="hovered=null" role="img" :aria-label="seriesNames[seriesKey]+'历史走势'">
          <path d="M0 18h700M0 59h700M0 100h700M0 141h700M0 182h700" stroke="#dfebe6"/>
          <path :d="chart.path" stroke="#197661" stroke-width="2.5" fill="none" vector-effect="non-scaling-stroke"/>
          <circle v-for="(point,i) in chart.points" :key="i" :cx="point.x" :cy="point.y" r="3" fill="#197661"/>
          <line :x1="chart.x" :x2="chart.x" y1="0" y2="200" stroke-dasharray="4" stroke="#618f83"/>
          <circle v-if="chart.y!=null" :cx="chart.x" :cy="chart.y" r="5" fill="#184e41" stroke="white" stroke-width="2"/>
        </svg>
        <div class="edge"><small>{{chart.first}}</small><small>{{chart.last}}</small></div>
      </template>
      <p v-else class="empty">所选期间暂无可用的{{seriesNames[seriesKey]}}数据</p>
    </section>
    <div class="split">
      <details class="panel stack"><summary>历史财报 · {{detail.filings.length}} 份</summary>
        <small>按所选日收盘前可核实的记录展示。归母净利润为年初至报告期末累计值。</small>
        <div v-for="f in detail.filings" :key="f.period+f.pub" class="proof">
          <b>{{f.period}}</b>　<a v-if="safeLink(f.source)" :href="f.source" target="_blank" rel="noopener noreferrer">资料来源 ↗</a>
          <p>采用的公开时间 {{f.pub}}</p>
          <p>归母净利润 {{num(f.profit)}} 元<br>普通股净资产 {{num(f.equity)}} 元</p>
        </div>
      </details>
      <details class="panel stack"><summary>已实施分红 · {{detail.dividends.length}} 笔</summary>
        <small>只列已收录事件。没有记录时，仍需核实该期间是否分红。</small>
        <div v-for="(d,i) in detail.dividends" :key="d.ex+'-'+i" class="proof">
          <b>{{d.ex}} 除息</b>　<span>{{d.paid ? d.paid+(d.paid>detail.date?' 计划发放':' 发放') : '发放日待核实'}}</span>　<a v-if="safeLink(d.source)" :href="d.source" target="_blank" rel="noopener noreferrer">派息来源 ↗</a>
          <p>所属财年 {{d.year}}　<span v-if="d.cash_a!=null">A 股税前派现 {{num(d.cash_a)}} 元　</span><span v-if="d.per_ten!=null">每 10 股派 {{d.per_ten}} 元</span><span v-else-if="d.dps_a!=null">每股派 {{d.dps_a}} 元</span></p>
        </div>
      </details>
    </div>
    </template>
  </div>
</template>
<style scoped>
.pages{max-width:740px;margin-top:0}
.pages button{min-height:37px}
.pages button:last-child{flex:1.55}
@media(max-width:580px){.pages{display:grid;grid-template-columns:repeat(3,minmax(0,1fr))}.pages button{padding:2px}.pages button:last-child{grid-column:span 2}}
</style>
