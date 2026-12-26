<script setup lang="ts">
import {computed,ref} from 'vue'
import {num} from './api'
import type {Projection,Field} from './industry'

const props=defineProps<{
  result:Projection; drivers:Field[]; hydro:boolean; rest:string
  inputs:Record<string,number>; shockA:number; shockB:number
}>()
const emit=defineEmits<{'update:shockA':[value:number];'update:shockB':[value:number]}>()
const totals=[
  {key:'revenue',actual:'ytd_revenue',name:'营业收入'},
  {key:'net_profit',actual:'ytd_total',name:'合并净利润'},
  {key:'profit',actual:'ytd_parent',name:'归母净利润'},
] as const
const bridge=computed(()=>{
  const {remaining:r}=props.result,x=props.inputs
  return [
    ['营业收入',r.revenue],['减　营业成本',r.cost],['毛利',r.gross],
    ['减　税金及其他期间费用',x.expenses],['减　财务费用',x.finance],
    ['加　其他净收益',x.other],['税前利润',r.pretax],['减　所得税',r.tax],
    ['合并净利润',r.net_profit],['减　少数股东损益',x.minority],['归母净利润',r.profit],
  ] as const
})
const metrics={profit:'归母净利润',net_profit:'合并净利润',revenue:'营业收入',eps:'每股收益'}
const metric=ref<keyof typeof metrics>('profit')
const levels=[-1,0,1]
const selected=ref({i:0,j:0})
function cell(i:number,j:number){return props.result.grid.find(c=>c.i===i&&c.j===j)}
const focus=computed(()=>cell(selected.value.i,selected.value.j))
const scenarios=computed(()=>{
  const direction=props.hydro?1:-1
  return [
    {label:'下行',sample:cell(-1,-direction)},
    {label:'基准',sample:cell(0,0)},
    {label:'上行',sample:cell(1,direction)},
  ]
})
function show(value:number|null|undefined,digits=2){
  if(value==null||!Number.isFinite(value))return '—'
  return (value!==0&&Math.abs(value)<0.5*10**-digits)||Math.abs(value)>=1e7?value.toPrecision(3):num(value,digits)
}
const format=(n:number|null|undefined)=>show(n,metric.value==='eps'?4:2)
const change=(n:number)=>n===0?'基准':(n>0?'+':'')+n+'%'
function tone(i:number,j:number){
  const value=cell(i,j)?.annual?.[metric.value]
  if(value==null)return 'unavailable'
  if(!i&&!j)return 'base'
  const base=props.result.annual[metric.value]
  return value>base?'high':value<base?'low':'flat'
}
function adjust(index:number,event:Event){
  const n=(event.target as HTMLInputElement).valueAsNumber
  if(index===0)emit('update:shockA',n)
  else emit('update:shockB',n)
}
</script>

<template>
  <div class="stack industry-results">
    <section class="panel stack headline">
      <div class="edge"><h2>全年盈利预测</h2><span class="tag">基准情景</span></div>
      <div class="trio">
        <div>归母净利（亿元）<strong>{{show(result.annual.profit)}}</strong></div>
        <div>每股收益（元）<strong>{{show(result.annual.eps,4)}}</strong></div>
        <div>每股股息（元）<strong>{{show(result.annual.dps,4)}}</strong></div>
      </div>
      <small>全年归母扣除其他权益工具分配后，除以加权平均普通股数。股息按正的每股收益和 {{show(inputs.payout_pct)}}% 分红率试算。</small>
    </section>
    <section class="panel stack">
      <div class="edge"><h2>利润拆解</h2><small>单位为亿元</small></div>
      <div class="table-wrap">
        <table aria-label="累计实绩与全年预测">
          <thead><tr><th scope="col">项目</th><th scope="col">累计实绩</th><th scope="col">{{rest}}预测</th><th scope="col">全年预测</th></tr></thead>
          <tbody>
            <tr v-for="row in totals" :key="row.key">
              <th scope="row">{{row.name}}</th>
              <td>{{show(inputs[row.actual])}}</td>
              <td>{{show(result.remaining[row.key])}}</td>
              <td class="emphasis">{{show(result.annual[row.key])}}</td>
            </tr>
          </tbody>
        </table>
      </div>
      <details>
        <summary>{{rest}} · {{hydro?'水电量价与营业成本':'各板块量价、成本与内部抵销'}}</summary>
        <dl>
          <template v-for="(line,index) in result.lines" :key="index">
            <dt>{{line.label}}</dt><dd>{{show(line.value)}} {{line.unit}}</dd>
          </template>
        </dl>
      </details>
      <details>
        <summary>{{rest}} · 从营业收入到归母净利润</summary>
        <dl>
          <template v-for="([label,value],index) in bridge" :key="label">
            <dt :class="{subtotal:[2,6,8,10].includes(index)}">{{label}}</dt>
            <dd :class="{subtotal:[2,6,8,10].includes(index)}">{{show(value)}} 亿元</dd>
          </template>
        </dl>
        <small>所得税按正的税前利润乘 {{show(inputs.tax_pct)}}% 加调整额 {{show(inputs.tax_adjustment)}} 亿元估算。各行使用原始精度计算。</small>
      </details>
      <div v-if="result.warnings.length" class="checks">
        <p v-for="(warning,i) in result.warnings" :key="i">{{warning}}</p>
      </div>
    </section>
    <section v-if="drivers.length===2" class="panel stack analysis">
      <div class="edge"><h2>三种情景对照</h2><small>只改变{{rest}}的两项假设</small></div>
      <div class="sliders">
        <label v-for="(d,index) in drivers" :key="d.key">
          <span class="edge">{{d.label}}<b>±{{index===0?shockA:shockB}}%</b></span>
          <input type="range" min="0" max="50" step="1" :value="index===0?shockA:shockB"
            :aria-label="d.label+'变动幅度'" @input="adjust(index,$event)">
        </label>
      </div>
      <p class="muted">下行时{{drivers[0].label}}下调 {{shockA}}%，{{drivers[1].label}}{{hydro?'下调':'上调'}} {{shockB}}%。上行时方向相反，其他输入保持不变。</p>
      <div class="table-wrap">
        <table class="compare" aria-label="行业三情景年度预测">
          <thead><tr><th scope="col">全年指标</th><th v-for="s in scenarios" :key="s.label" scope="col">{{s.label}}</th></tr></thead>
          <tbody>
            <tr v-for="row in totals" :key="row.key">
              <th scope="row">{{row.name}}</th>
              <td v-for="s in scenarios" :key="s.label">{{show(s.sample?.annual?.[row.key])}}</td>
            </tr>
            <tr><th scope="row">EPS（元）</th><td v-for="s in scenarios" :key="s.label">{{show(s.sample?.annual?.eps,4)}}</td></tr>
            <tr><th scope="row">股息（元/股）</th><td v-for="s in scenarios" :key="s.label">{{show(s.sample?.annual?.dps,4)}}</td></tr>
          </tbody>
        </table>
      </div>
      <small>营收及利润单位为亿元。情景名称按输入方向划分，结果受成本、销量和税负影响。</small>
      <template v-for="s in scenarios" :key="s.label">
        <p v-if="s.sample?.error" class="warn">{{s.label}}情景无法计算。{{s.sample.error}}</p>
      </template>
      <div class="edge matrix-title">
        <h2>盈利敏感性</h2>
        <select v-model="metric" aria-label="行业敏感性指标">
          <option v-for="(label,k) in metrics" :key="k" :value="k">{{label}}（{{k==='eps'?'元':'亿元'}}）</option>
        </select>
      </div>
      <small>行 ↓ {{drivers[0].label}}　列 → {{drivers[1].label}}。点击格子查看两项假设。</small>
      <table class="matrix" :aria-label="metrics[metric]+'敏感性'">
        <thead><tr><th scope="col">变动</th><th v-for="j in levels" :key="j" scope="col">{{change(j*shockB)}}</th></tr></thead>
        <tbody>
          <tr v-for="i in levels" :key="i">
            <th scope="row">{{change(i*shockA)}}</th>
            <td v-for="j in levels" :key="j">
              <button type="button" :class="tone(i,j)" :aria-pressed="selected.i===i&&selected.j===j"
                :aria-label="drivers[0].label+change(i*shockA)+'，'+drivers[1].label+change(j*shockB)+'，'+format(cell(i,j)?.annual?.[metric])"
                @click="selected={i,j}">{{format(cell(i,j)?.annual?.[metric])}}</button>
            </td>
          </tr>
        </tbody>
      </table>
      <div v-if="focus" class="proof" aria-live="polite">
        <div class="edge">
          <span>{{drivers[0].label}} <b>{{show(focus.a)}}</b> {{drivers[0].unit}}</span>
          <span>{{drivers[1].label}} <b>{{show(focus.b,4)}}</b> {{drivers[1].unit}}</span>
        </div>
        <p v-if="focus.annual">全年{{metrics[metric]}} <b>{{format(focus.annual[metric])}}</b>，较基准变化 <b>{{format(focus.annual[metric]-result.annual[metric])}}</b> {{metric==='eps'?'元':'亿元'}}。</p>
        <p v-else class="warn">{{focus.error||'该情景缺少有效结果。'}}</p>
      </div>
    </section>
  </div>
</template>

<style scoped>
.industry-results,.industry-results .stack{gap:13px;overflow-wrap:anywhere}
.headline{background:var(--deep);color:white;border-color:transparent}
.headline .tag{color:#d1eab2;background:#ffffff17}
.headline small,.trio{color:#d3e6de}
.trio{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));font-size:13px;gap:10px}
.trio div+div{border-left:1px solid #ffffff35;padding-left:14px}
.trio strong{display:block;color:#d1eab2;font-size:clamp(21px,2.1vw,28px);line-height:1.4;margin-top:2px}
th,td{font-size:13px;padding:9px 8px}
th[scope=row]{font-weight:500;background:none;text-align:left}
.compare tr>:nth-child(3){background:var(--light);font-weight:650;color:var(--sea)}
dl{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,auto);gap:6px 10px;margin:12px 0 4px;font-size:13px}
dd{text-align:right}
.subtotal{font-weight:650;color:var(--sea);border-top:1px solid var(--line);padding-top:5px}
.checks{font-size:12px;color:var(--muted);padding-left:10px;border-left:3px solid #b1cbbf}
.checks p+p,.proof p{margin-top:5px}
.sliders{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:14px;background:#f4f7f4;border-radius:9px;padding:13px}
.sliders b{color:var(--sea)}
.sliders input{min-height:25px;accent-color:var(--sea);padding:0;cursor:pointer}
.sliders .edge,.proof .edge{gap:5px}
.matrix-title{border-top:1px solid var(--line);padding-top:14px}
.matrix-title select{font-size:13px;min-height:34px;padding:6px}
.matrix{table-layout:fixed;border-collapse:separate;border-spacing:4px}
.matrix th,.matrix td,.matrix th:first-child{padding:0;text-align:center;background:transparent;border:0}
.matrix th:first-child{width:50px}
.matrix td button{white-space:normal;overflow-wrap:anywhere;display:block;border:0;width:100%;min-height:42px;padding:6px 1px}
.matrix button[aria-pressed=true],.matrix button:hover{box-shadow:inset 0 0 0 2px var(--sea)}
.matrix .high{color:var(--sea);background:#dcf0e4}
.matrix .low{color:#884f12;background:#fbead4}
.matrix .flat,.matrix .unavailable{background:#eef1ee;color:var(--muted)}
.matrix .base{background:var(--deep);color:white}
.matrix .base[aria-pressed=true]{box-shadow:inset 0 0 0 2px #99c69c}
@media(max-width:600px){
 .trio{font-size:12px;gap:4px}
 .trio strong{font-size:clamp(16px,4.5vw,21px)}
 .trio div+div{padding-left:6px}
 .sliders{padding:10px;gap:10px}
 .sliders label,.matrix-title select{font-size:12px}
 .matrix th:first-child{width:35px}
 .matrix{border-spacing:3px}
 th,td,.matrix button{font-size:12px;padding:8px 4px}
 .industry-results .stack{gap:10px}
 details,.proof{padding:10px}
}
</style>
