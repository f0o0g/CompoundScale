<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,type Financials} from './api'
import {downloadNote} from './downloadNote'

const props=defineProps<{code:string;name:string;release?:string;date:string;data:Financials}>()
type Entry=number|''
interface Year {
  cut:Entry;interest:Entry;capex:Entry;principal:Entry;payments:Entry[]|null
}
interface Liquidity {
  rows:{month:number;net_flow:number;balance:number;gap:number}[]
  peak_gap:number;peak_month:number|null;first_gap:number|null;ending_cash:number
  total_principal:number;total_interest:number;total_capex:number;total_ocf:number
}

const report=props.data.rows[0]
const source=report?.restricted_source
const link=typeof source==='string'&&/^https?:\/\/\S+$/i.test(source)?source:''
function amount(key:string):Entry{
  const value=report?.[key]
  // Ten decimals in 亿元 retain the original precision down to one fen.
  return typeof value==='number'&&Number.isFinite(value)?Number((value/1e8).toFixed(10)):''
}
const debts={short_loan:'短期借款',short_bonds:'短期应付债券',due:'一年内到期的非流动负债'}
const missing=Object.entries(debts).filter(([key])=>amount(key)==='').map(([,label])=>label)
function total(values:Entry[]):Entry{
  if(values.some(v=>v===''))return ''
  return Number(values.reduce<number>((sum,v)=>sum+Number(v),0).toPrecision(12))
}
function initial(){
  const known=Object.keys(debts).map(amount).filter(v=>v!=='')
  const debt=amount('short_debt')
  return {
    cash:amount('cash'),restricted:amount('restricted_cash'),ocf:amount('ocf'),
    years:Array.from({length:3},(_,i):Year=>({
      cut:0,interest:amount('interest_expense'),capex:amount('capex'),
      principal:i?'':debt!==''?debt:known.length?total(known):'',payments:null,
    })),
  }
}
const form=ref(initial()),duration=ref(12)
const years=computed(()=>form.value.years.slice(0,duration.value/12))
const available=computed(()=>{
  const {cash,restricted}=form.value
  return cash===''||restricted===''||cash<0||restricted<0||restricted>cash?null:cash-restricted
})
function stressed(y:Year):Entry{
  const base=form.value.ocf
  if(base===''||y.cut===''||y.cut<0||y.cut>100)return ''
  return base-Math.abs(base)*y.cut/100
}
const share=(v:Entry):Entry=>v===''?'':v/12
const months=computed(()=>years.value.flatMap(y=>Array.from({length:12},(_,i)=>({
  principal:y.payments?.[i]??share(y.principal),
  interest:share(y.interest),capex:share(y.capex),ocf:share(stressed(y)),
}))))
function editPayment(i:number,event:Event){
  const y=years.value[Math.floor(i/12)]
  if(!y.payments)y.payments=Array<Entry>(12).fill(share(y.principal))
  const input=event.target as HTMLInputElement
  y.payments[i%12]=input.value===''?'':input.valueAsNumber
}
function valid(n:Entry):n is number{
  return typeof n==='number'&&Number.isFinite(n)&&n>=0
}
const validation=computed(()=>{
  const {cash,restricted,ocf}=form.value
  if(!valid(cash))return '请填写非负的期初货币资金。'
  if(!valid(restricted))return '请补填受限资金，确认没有受限资金可填 0。'
  if(restricted>cash)return '受限资金不能超过期初货币资金。'
  if(!Number.isFinite(ocf))return '请填写付息前的年度经营净流入，净流出用负数。'
  for(const [i,y] of years.value.entries()){
    const prefix='第 '+(i+1)+' 年'
    if(!valid(y.cut)||y.cut>100)return prefix+'的经营降幅须在 0% 至 100% 之间。'
    if(!valid(y.interest)||!valid(y.capex))return '请填写'+prefix+'的利息和必要资本开支，金额须非负。'
    if(y.payments){
      const j=y.payments.findIndex(p=>!valid(p))
      if(j>=0)return '请在月表填写第 '+(12*i+j+1)+' 月的到期本金，金额须非负。'
    }else if(!valid(y.principal))return '请补填'+prefix+'到期本金，无需还本可填 0。'
  }
  return ''
})
const body=computed(()=>validation.value?null:{cash:available.value,months:months.value})
const result=ref<Liquidity>(),error=ref(''),retry=ref(0)
watch([body,retry],([inputs],_,onCleanup)=>{
  result.value=undefined
  error.value=''
  if(!inputs)return
  let active=true
  const timer=window.setTimeout(async()=>{
    try{
      const data=await api<Liquidity>('/valuation/liquidity','POST',inputs)
      if(active)result.value=data
    }catch(e){if(active)error.value=errorText(e)}
  },220)
  onCleanup(()=>{active=false;window.clearTimeout(timer)})
},{immediate:true})

function show(v:Entry|null|undefined){
  if(v==null||v==='')return '—'
  return v!==0&&Math.abs(v)<0.005?v.toPrecision(3):num(v)
}
const monthName=(n:number|null|undefined)=>n==null?(result.value?'无':'—'):'第 '+n+' 月'
function exportNote(){
  const r=result.value
  if(!r||!body.value)return
  const f=form.value
  const lines=[
    '# '+props.name+' '+props.code+' · '+duration.value+' 个月偿债压力测试',
    '交易日 '+props.date+' · 数据版本 '+(props.release||'未记录')+' · 单位为亿元',
    report?'参考财年 '+report.period+'，数据采用时间 '+report.pub:'无年报参考，全部手工输入',
    '', '## 不续借情景',
    '- 货币资金 '+f.cash+'，扣减受限资金 '+f.restricted+'，期初可用现金 '+show(available.value),
    '- 付息前年度经营净流入基准 '+f.ocf+'，各年降幅均相对此基准',
    '- 本金按月表，其他年度收支均摊到各月。余额为负时结转到下月。'
  ]
  if(link)lines.push('- 年报受限资金参考 '+amount('restricted_cash')+'，原文 '+link)
  if(missing.length)lines.push('- 年报缺少'+missing.join('、')+'，需核对实际到期本金。')
  years.value.forEach((y,i)=>lines.push('- 第 '+(i+1)+' 年经营降幅 '+y.cut+'%，利息 '+y.interest+
    '，必要资本开支 '+y.capex+'，到期本金 '+(y.payments?total(y.payments)+'（按月调整）':y.principal+'（均摊）')))
  lines.push('', '## 资金缺口',
    '- 首次缺口月 '+monthName(r.first_gap)+'，最大缺口 '+show(r.peak_gap)+'，峰值月 '+monthName(r.peak_month),
    '- 期末余额 '+show(r.ending_cash)+'，全期还本 '+show(r.total_principal)+'，付息 '+show(r.total_interest),
    '', '## 月度明细')
  r.rows.forEach((row,i)=>lines.push('- 第 '+row.month+' 月本金 '+Number(Number(months.value[i].principal).toFixed(10))+
    '，净流入 '+show(row.net_flow)+'，月末余额 '+show(row.balance)+'，缺口 '+show(row.gap)))
  lines.push('', '请对照合同核实到期日、利息与必要支出。各项为情景假设，显示值按精度取舍。')
  downloadNote(props.code+'-'+props.date+'-'+duration.value+'个月偿债压力.md',lines)
}
const plot=computed(()=>{
  const balances=result.value?.rows.map(r=>r.balance)??[]
  const high=Math.max(0,...balances),low=Math.min(0,...balances)
  const span=high-low||1
  return {baseline:-low/span*100,bars:balances.map(n=>({
    bottom:(Math.min(n,0)-low)/span*100+'%',height:Math.abs(n)/span*100+'%',
  }))}
})
</script>

<template>
  <div class="stack liquidity">
    <section class="panel stack">
      <div class="edge">
        <div>
          <h2>不续借压力测试 <small>金额单位为亿元</small></h2>
          <small>{{code}} · {{date}}　{{report?report.period.slice(0,4)+' 年报参考':'暂无可用年报，请手动填写'}}</small>
        </div>
        <div class="inline">
          <div class="toggle" role="group" aria-label="压力测试期限">
            <button v-for="n in [12,24,36]" :key="n" :aria-pressed="duration===n" @click="duration=n">{{n}} 个月</button>
          </div>
          <button class="text" @click="form=initial()"><Ico name="refresh"/>恢复年报参考</button>
        </div>
      </div>
      <div class="cols four">
        <label>期初货币资金<input type="number" step="any" min="0" placeholder="待填写" v-model.number="form.cash"></label>
        <label>扣减受限资金<input type="number" step="any" min="0" placeholder="待核实" v-model.number="form.restricted"></label>
        <div class="available"><span class="label">期初可用现金</span><strong>{{show(available)}}</strong></div>
        <label>年经营净流入（付息前）<input type="number" step="any" placeholder="净流出填负数" v-model.number="form.ocf"></label>
      </div>
      <div v-if="amount('restricted_cash')===''" class="notice">受限资金未知，直接使用全部货币资金可能高估偿债能力。请核实年报附注后填写扣减金额。</div>
      <p v-else class="muted">年报受限资金 {{show(amount('restricted_cash'))}} 亿元。{{report.restricted_note}}
        <a v-if="link" :href="link" target="_blank" rel="noopener noreferrer">核对年报附注 ↗</a>
      </p>
      <div v-for="(y,i) in years" :key="i" class="year">
        <b>第 {{i+1}} 年</b>
        <label>经营降幅（%）<input type="number" step="any" min="0" max="100" v-model.number="y.cut"></label>
        <div class="available"><span class="label">压力后经营净流入</span><strong>{{show(stressed(y))}}</strong></div>
        <label>应付利息<input type="number" step="any" min="0" placeholder="待填写" v-model.number="y.interest"></label>
        <label>必要资本开支<input type="number" step="any" min="0" placeholder="待填写" v-model.number="y.capex"></label>
        <label v-if="!y.payments">到期本金<input type="number" step="any" min="0" placeholder="待填写" v-model.number="y.principal"></label>
        <div v-else>
          <span class="label">月表本金合计 {{show(total(y.payments))}}</span>
          <button class="text" @click="y.payments=null">恢复原年度均摊</button>
        </div>
      </div>
      <div class="proof">
        <p>首年本金按年报已列示的短期借款、短期应付债券和一年内到期的非流动负债合计估算。后续年份请按合同补填。</p>
        <p v-if="missing.length" class="warn">{{missing.join('、')}}缺失，请核实首年本金是否完整。</p>
        <p>基准暂用年报经营现金流净额，若已扣息请调回付息前口径。各年降幅均相对该基准，净流出时按降幅放大流出。</p>
        <p>应付利息和必要开支暂用年报利息费用和购建长期资产付现估算，请按实际情况调整。</p>
      </div>
      <p v-if="validation" class="notice" role="status">{{validation}}</p>
      <p v-else-if="error" role="alert" class="notice">{{error}} <button class="text" @click="retry++">重试</button></p>
    </section>
    <section class="panel stack summary">
      <div class="edge">
        <h2>{{duration}} 个月现金余缺 <small>亿元</small></h2>
        <small role="status">{{error?'计算失败':validation?'待补充':result?'已自动计算':'计算中…'}}</small>
      </div>
      <div class="cols four">
        <div>最大资金缺口<strong :class="{deficit:result?.peak_gap}">{{show(result?.peak_gap)}}</strong></div>
        <div>首次缺口月<strong>{{monthName(result?.first_gap)}}</strong></div>
        <div>缺口峰值月<strong>{{monthName(result?.peak_month)}}</strong></div>
        <div>期末现金<strong :class="{deficit:(result?.ending_cash??0)<0}">{{show(result?.ending_cash)}}</strong></div>
      </div>
      <div v-if="result">
        <div class="plot" role="img" aria-label="逐月期末现金余额，负余额表示缺口">
          <span class="baseline" :style="{bottom:plot.baseline+'%'}"></span>
          <div v-for="(row,i) in result.rows" :key="row.month" class="track" :title="'第 '+row.month+' 月余额 '+show(row.balance)+' 亿元'">
            <span :class="{negative:row.balance<0}" :style="plot.bars[i]"></span>
          </div>
        </div>
        <div class="edge"><small>第 1 月</small><small>月末余额 · 橙色表示缺口</small><small>第 {{duration}} 月</small></div>
      </div>
      <div v-else class="placeholder"><small>{{validation?'补全输入后显示各月现金余额':error?'暂时无法显示各月余额':'正在更新各月余额…'}}</small></div>
    </section>
    <section class="panel stack">
      <div>
        <div class="edge">
          <h2>逐月还本与现金余额 <small>亿元</small></h2>
          <button class="text" :disabled="!result" @click="exportNote">导出压力测试笔记 (.md)</button>
        </div>
        <p class="muted">年度金额默认按月均摊，仅为试算假设。可按合同直接修改各月本金，该年合计随之更新。月份从测算起点顺序编号，实际到期日需另行核对。</p>
      </div>
      <div class="table-wrap">
        <table>
          <thead><tr>
            <th scope="col">月份</th><th scope="col">到期本金</th><th scope="col">利息</th><th scope="col">必要资本开支</th>
            <th scope="col">经营净流入</th><th scope="col">当月净流入</th><th scope="col">期末余额</th><th scope="col">月末缺口</th>
          </tr></thead>
          <tbody>
            <tr v-for="(m,i) in months" :key="i" :class="{peak:result?.peak_month===i+1}">
              <th scope="row">第 {{i+1}} 月</th>
              <td><input type="number" step="any" min="0" :aria-label="'第 '+(i+1)+' 月到期本金'" placeholder="待填写"
                :value="m.principal===''?'':Number(m.principal.toPrecision(10))" @input="editPayment(i,$event)"></td>
              <td>{{show(m.interest)}}</td><td>{{show(m.capex)}}</td><td>{{show(m.ocf)}}</td>
              <td>{{show(result?.rows[i].net_flow)}}</td>
              <td :class="{warn:result?.rows[i].gap}">{{show(result?.rows[i].balance)}}</td>
              <td :class="{warn:result?.rows[i].gap}">{{show(result?.rows[i].gap)}}</td>
            </tr>
          </tbody>
          <tfoot><tr>
            <th scope="row">全期</th><td>{{show(result?.total_principal)}}</td><td>{{show(result?.total_interest)}}</td>
            <td>{{show(result?.total_capex)}}</td><td>{{show(result?.total_ocf)}}</td><td colspan="2">期末 {{show(result?.ending_cash)}}</td>
            <td>峰值 {{show(result?.peak_gap)}}</td>
          </tr></tfoot>
        </table>
      </div>
      <small>期初只扣一次受限资金。每月用上月余额加付息前经营净流入，减本金、利息和必要资本开支。负余额的绝对值为当月末累计缺口。仅供情景分析，不构成财务建议。</small>
    </section>
  </div>
</template>

<style scoped>
.liquidity{overflow-wrap:anywhere}
.toggle{width:auto;margin:0;gap:3px}
.toggle button{padding-inline:12px}
.year{display:grid;grid-template-columns:auto repeat(5,minmax(0,1fr));align-items:center;gap:16px;border-top:1px solid var(--line);padding-top:14px}
.available strong,.summary strong{display:block;color:var(--sea);font-size:21px;line-height:40px;margin-top:6px}
.summary{background:var(--deep);color:#d3e6de}
.summary h2{color:white}
.summary small{color:#d3e6de}
.summary strong{font-size:clamp(21px,2.4vw,30px);color:#d1eab2;line-height:1.3}
.summary .deficit{color:#ffd394}
.placeholder{height:140px;display:grid;place-items:center}
.plot{position:relative;height:106px;display:flex;margin:5px 0 10px}
.baseline{position:absolute;width:100%;height:1px;background:#b4d6c8}
.track{flex:1;position:relative}
.track span{width:68%;left:16%;position:absolute;background:#92ccb2}
.track span.negative{background:#f2b569}
.table-wrap{max-height:540px}
td,th{padding:6px 10px}
td input{width:132px;text-align:right;min-height:34px;padding:4px 6px}
thead th,tfoot tr>*{position:sticky;top:0;background:#f6f8f6;z-index:1;padding-block:11px}
tfoot tr>*{top:auto;bottom:0;font-weight:600}
th:first-child{position:sticky;left:0}
thead th:first-child,tfoot th{z-index:2}
.peak td,.peak th{background:#fff3dc;font-weight:600}
@media(max-width:975px){
  .year{grid-template-columns:repeat(3,minmax(0,1fr));gap:10px}
}
@media(max-width:600px){
  .year{grid-template-columns:repeat(2,minmax(0,1fr))}
  .year>b{grid-column:1/-1}
  .available strong{font-size:17px}
  .year input,.four input{font-size:16px;padding-inline:6px;appearance:textfield}
  input::-webkit-inner-spin-button{appearance:none}
  .toggle button{padding-inline:8px}
  .plot+.edge{gap:4px}
  td,th{padding:6px;font-size:12px}
  td input{width:105px}
}
</style>
