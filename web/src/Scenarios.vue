<script setup lang="ts">
import {computed,ref} from 'vue'
import {num} from './api'
import type {ForecastResult,Adjust} from './forecast'

const props=defineProps<{result?:ForecastResult;price:number|''}>()
const bear=defineModel<Adjust>('bear',{required:true})
const bull=defineModel<Adjust>('bull',{required:true})
const models={bear,bull}
const cases=[
  {key:'bear',label:'悲观',low:-100,high:0},
  {key:'bull',label:'乐观',low:0,high:500},
] as const
const labels={eps_pct:'末年 EPS',pe_pct:'末年 PE',dividend_pct:'各年股息'}
function change(key:keyof typeof models,field:keyof Adjust,event:Event){
  const input=event.target as HTMLInputElement
  const model=models[key]
  model.value={...model.value,[field]:Number.isFinite(input.valueAsNumber)?input.valueAsNumber:''}
}
function reset(){
  bear.value={eps_pct:-20,pe_pct:-20,dividend_pct:-20}
  bull.value={eps_pct:20,pe_pct:20,dividend_pct:20}
}

const outputs={buy_price:'折后买入价',irr_pct:'年化回报',max_price:'买入价上限'}
const metric=ref<keyof typeof outputs>('buy_price')
const levels=[-20,-10,0,10,20]
const axis=(x:number)=>(x>0?'+':'')+x+'%'
const show=(n:number|null|undefined,unit='')=>n==null?'—':
  (n!==0&&Math.abs(n)<.005?n.toPrecision(3):num(n))+unit
const cells=computed(()=>props.result?.sensitivity)
const selected=ref(12)
const focus=computed(()=>cells.value?.[selected.value])
const base=computed(()=>props.result?.scenarios.base)
function shade(index:number){
  const cell=cells.value?.[index]
  if(!cell||!base.value)return ''
  // 正的基准 EPS 与 PE 保证每个输出均随末年股价同向变动。
  const ratio=cell.terminal_eps*cell.pe/base.value.terminal_price
  return ratio<.8?'low':ratio<1?'lower':ratio>1.2?'high':ratio>1?'higher':''
}
</script>

<template>
  <div class="scenario-grid">
    <section class="panel stack">
      <div class="edge">
        <h2>情景假设</h2>
        <button class="text" type="button" @click="reset"><Ico name="refresh"/>恢复默认变动</button>
      </div>
      <p class="muted">相对基准分别调整盈利、估值和分红。股息变动比例应用于每一年。</p>
      <fieldset v-for="s in cases" :key="s.key">
        <legend :class="s.key==='bear'?'warn':'emphasis'">{{s.label}}情景 <small>{{s.low}}% 至 {{s.high}}%</small></legend>
        <div class="trio">
          <label v-for="(name,k) in labels" :key="k">{{name}}
            <span class="percent">
              <input type="number" step="any" :min="s.low" :max="s.high" placeholder="待填"
                :aria-label="s.label+'情景'+name+'变动（%）'" :value="models[s.key].value[k]" @input="change(s.key,k,$event)">
              <span aria-hidden="true">%</span>
            </span>
          </label>
        </div>
        <div class="trio summary">
          <div><small>末年股价</small><strong>{{show(result?.scenarios[s.key].terminal_price)}}</strong></div>
          <div><small>折后买入价</small><strong>{{show(result?.scenarios[s.key].buy_price)}}</strong></div>
          <div><small>年化回报</small><strong :class="{warn:(result?.scenarios[s.key].irr_pct??0)<0}">{{show(result?.scenarios[s.key].irr_pct,'%')}}</strong></div>
        </div>
      </fieldset>
      <p v-if="result?.scenarios.bear.max_price===0" class="notice" role="status">悲观情景下股息和末年股价均为零，本金全部损失。此时没有可求解的 IRR，按损失下限 −100% 显示，当前安全边际和终值占比留空。</p>
      <small>金额均为元 / 股。设置 −100% 可模拟对应项目降至零，填 0 表示维持基准。</small>
    </section>
    <section class="panel stack">
      <div class="edge">
        <h2>估值敏感性</h2>
        <span class="tag">参考价 {{show(price===''?null:price,' 元')}}</span>
      </div>
      <div class="toggle" role="group" aria-label="敏感性表指标">
        <button v-for="(name,k) in outputs" :key="k" type="button" :aria-pressed="metric===k" @click="metric=k">{{name}}</button>
      </div>
      <p class="muted">固定基准股息，按行改变末年 EPS，按列改变末年 PE。选择格子查看明细。</p>
      <div class="table-wrap">
        <table :aria-label="'末年 EPS 与 PE 变动对'+outputs[metric]+'的影响'">
          <thead><tr><th scope="col">EPS ↓<br>PE →</th><th v-for="p in levels" :key="p" scope="col">{{axis(p)}}</th></tr></thead>
          <tbody>
            <tr v-for="(e,i) in levels" :key="e">
              <th scope="row">{{axis(e)}}</th>
              <td v-for="(p,j) in levels" :key="p">
                <button type="button" :disabled="!cells" :class="[shade(i*5+j),{center:e===0&&p===0}]"
                  :aria-pressed="selected===i*5+j" @click="selected=i*5+j">
                  {{show(cells?.[i*5+j]?.[metric],metric==='irr_pct'?'%':'')}}
                </button>
              </td>
            </tr>
          </tbody>
        </table>
      </div>
      <div class="key"><small class="lower">低于基准</small><small class="center">基准</small><small class="higher">高于基准</small>
        <small>{{metric==='irr_pct'?'年化回报以参考价计算':'单位为元 / 股'}}</small>
      </div>
      <div class="proof" aria-live="polite">
        <p v-if="focus">末年 EPS <b>{{show(focus.terminal_eps,' 元')}}</b>（{{axis(focus.eps_pct)}}）　PE <b>{{show(focus.pe,' 倍')}}</b>（{{axis(focus.pe_pct)}}）</p>
        <p v-else>测算完成后显示所选组合。</p>
        <div class="trio summary">
          <div><small>买入价上限</small><strong>{{show(focus?.max_price)}}</strong></div>
          <div><small>折后买入价</small><strong>{{show(focus?.buy_price)}}</strong></div>
          <div><small>年化回报</small><strong>{{show(focus?.irr_pct,'%')}}</strong></div>
        </div>
      </div>
    </section>
  </div>
</template>

<style scoped>
.scenario-grid{display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1.25fr);gap:17px;overflow-wrap:anywhere}
.stack{gap:13px}
fieldset{min-inline-size:0;border-top:1px solid var(--line);padding-top:10px;margin-top:5px}
legend{font-weight:650;padding:0 9px 0 0}
legend small{margin-left:6px}
.trio{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:10px}
.percent{position:relative;display:block;margin-top:5px}
.percent input{width:100%;padding:7px 24px 7px 9px;font-weight:400;font-size:15px;appearance:textfield}
.percent input::-webkit-inner-spin-button{appearance:none}
.percent span{position:absolute;right:9px;top:10px;pointer-events:none;color:var(--muted)}
.summary{margin-top:10px}
.summary strong{display:block;font-size:18px}
fieldset .summary{padding:9px 10px;background:#f4f7f5;border-radius:8px}
.toggle{margin-top:0}
table{border-collapse:separate;border-spacing:3px;table-layout:fixed}
th,td{border:none;text-align:center;padding:0}
th,th:first-child{background:transparent;text-align:center;line-height:1.25;padding-bottom:3px}
th:first-child{width:51px}
td button{width:100%;padding:5px 1px;min-height:39px;white-space:normal;color:var(--muted);border:none}
td button[aria-pressed=true],td button:hover:not(:disabled),td button:focus-visible{box-shadow:inset 0 0 0 2px var(--sea);outline-offset:-3px}
.low{background:#f6d9b4;color:#693d0f}
.lower{background:#fcf1e1;color:#85541f}
.higher{background:#e0f1e7;color:#155b46}
.high{background:#bfe5d1;color:#134a38}
.center,.center:hover:not(:disabled){background:var(--deep);color:white}
.center[aria-pressed=true]{box-shadow:inset 0 0 0 2px #98c990}
.key{display:flex;gap:5px;align-items:center;flex-wrap:wrap}
.key small{padding:2px 6px;border-radius:4px}
.key small:last-child{margin-left:auto}
@media(max-width:985px){.scenario-grid{grid-template-columns:100%;gap:14px}}
@media(max-width:600px){
  .trio{gap:6px}
  .percent input{font-size:16px;padding-inline:6px 18px}
  .percent span{right:5px}
  .summary strong{font-size:15px}
  th,td button,th:first-child{font-size:clamp(10px,2.9vw,13px)}
  table{border-spacing:2px}
  th:first-child{width:36px}
  td button{min-height:39px;border-radius:5px}
  .stack{gap:10px}
  .proof{padding:11px}
  .key small{font-size:11px}
}
</style>
