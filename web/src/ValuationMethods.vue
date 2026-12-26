<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num} from './api'
import {initialMethods,methodKeys,methodNames,type Entry,type MethodKey,type MethodsState} from './methods'

const props=defineProps<{
  price:Entry;required:Entry;margin:Entry;years:number;dividends:Entry[];eps:Entry|null;pe:Entry;example:boolean
}>()
const state=defineModel<MethodsState>({required:true})
const active=ref<MethodKey>('yield')
interface Estimate {
  value:number;buy_price:number;margin_pct:number;multiple:number|null
  explicit_pv:number|null;terminal_pv:number|null;terminal_value:number|null
}
type Estimates=Partial<Record<MethodKey,Estimate>>
const results=ref<Estimates>({})
const errors=ref<Partial<Record<MethodKey,string>>>({})
const retry=ref<Partial<Record<MethodKey,number>>>({})
const current=computed(()=>results.value[active.value])
const explanations={
  yield:'可持续每股分红 ÷ 目标税前股息率。结果是满足股息率的价格上限，请剔除一次性特别分红。',
  pe:'正常化 EPS × 估值倍数。默认沿用基期 EPS 与末年 PE，周期股可改用完整周期的平均盈利和独立倍数。',
  ddm:'按年末收息，预测期后按永续增长估算终值。请核对派息能力与长期增速，避免重复计算卖出价。',
  fcfe:'股权自由现金流折现（DCF）采用扣除再投资、计入净借款后可归属普通股股东的每股 FCFE。请单独估算，避免直接套用十年财务的简化 FCF。',
  pb:'合理 PB ＝（可持续 ROE − 长期增速）÷（目标年化 − 长期增速）。以当前每股净资产乘合理 PB。',
  justified:'合理 PE ＝ 稳态派息率 ×（1 ＋ 长期增速）÷（目标年化 − 长期增速）。以当期 EPS 乘该倍数。',
}
const inherited=(override:Entry,fallback:Entry|null|undefined)=>override===''?fallback??'':override
const hint=(x:Entry|null|undefined)=>typeof x==='number'?'沿用 '+x:'待填写'
const assumptions=computed(()=>{
  const s=state.value
  return {
    yield:{dps:inherited(s.yield.dps,props.dividends[0]),yield_pct:s.yield.yield_pct},
    pe:{eps:inherited(s.pe.eps,props.eps),pe:inherited(s.pe.pe,props.pe)},
    ddm:{flows:s.ddm.flows.slice(0,props.years).map((x,i)=>inherited(x,props.dividends[i])),growth_pct:s.ddm.growth_pct},
    fcfe:{flows:s.fcfe.flows.slice(0,props.years),growth_pct:s.fcfe.growth_pct},
    pb:{bvps:s.pb.bvps,roe_pct:s.pb.roe_pct,growth_pct:s.pb.growth_pct},
    justified:{eps:inherited(s.justified.eps,props.eps),payout_pct:s.justified.payout_pct,growth_pct:s.justified.growth_pct},
  }
})
function validation(key:MethodKey){
  const a=assumptions.value
  const positive=(n:Entry)=>n!==''&&n>0
  if(!positive(props.price))return '请先填写大于 0 的参考股价。'
  if(props.required===''||props.required<0||props.required>100)return '目标年化须在 0% 至 100% 之间。'
  if(props.margin===''||props.margin<0||props.margin>99)return '安全边际须在 0% 至 99% 之间。'
  if(key==='yield'){
    if(!positive(a.yield.dps))return '可持续分红须大于 0。'
    if(!positive(a.yield.yield_pct)||Number(a.yield.yield_pct)>100)return '目标股息率须大于 0 且不超过 100%。'
    return ''
  }
  if(key==='pe')return positive(a.pe.eps)&&positive(a.pe.pe)?'':'请填写正的正常化 EPS 和估值倍数。'
  const growth=a[key].growth_pct
  if(growth===''||growth<=-100||growth>=props.required)return '长期增速须高于 −100% 且低于目标年化。'
  if(key==='pb'){
    if(!positive(a.pb.bvps))return '每股净资产须大于 0。'
    if(!positive(a.pb.roe_pct)||Number(a.pb.roe_pct)<=growth)return '可持续 ROE 须为正且高于长期增速。'
  }else if(key==='justified'){
    if(!positive(a.justified.eps))return '当期 EPS 须大于 0。'
    if(!positive(a.justified.payout_pct)||Number(a.justified.payout_pct)>100)return '稳态派息率须大于 0 且不超过 100%。'
  }else{
    const flows=a[key].flows
    const i=flows.findIndex(x=>x===''||key==='ddm'&&x<0)
    if(i!==-1)return '请填写第 '+(i+1)+' 年的'+(key==='ddm'?'每股分红，不能为负。':'每股 FCFE，可填负数。')
    if(!positive(flows[flows.length-1]))return '永续增长模型需要正的末年'+(key==='ddm'?'每股分红。':'每股 FCFE。')
  }
  return ''
}

// Compare serialized inputs per model so editing one row does not reprice the others.
for(const key of methodKeys){
  const request=computed(()=>state.value.enabled[key]&&!validation(key)?JSON.stringify({
    price:props.price,required_pct:props.required,margin_pct:props.margin,models:{[key]:assumptions.value[key]},
  }):'')
  watch([request,()=>retry.value[key]],([payload],_,onCleanup)=>{
    delete results.value[key]
    delete errors.value[key]
    if(!payload)return
    let live=true
    const timer=window.setTimeout(async()=>{
      try{
        const response=await api<{models:Estimates}>('/valuation/models','POST',JSON.parse(payload))
        const value=response.models[key]
        if(!value)throw new Error('未取得模型结果，请重试。')
        if(live)results.value[key]=value
      }catch(e){if(live)errors.value[key]=errorText(e)}
    },220)
    onCleanup(()=>{live=false;window.clearTimeout(timer)})
  },{immediate:true})
}
function reset(){
  const key=active.value
  const defaults=initialMethods(props.example)
  state.value={...state.value,[key]:defaults[key]}
}
function fillFcfe(){
  const flows=state.value.fcfe.flows
  for(let i=1;i<props.years;i++)if(flows[i]==='')flows[i]=flows[0]
}
function show(x:number|null|undefined,suffix=''){
  if(x==null)return '—'
  return (x!==0&&Math.abs(x)<0.005||Math.abs(x)>=1e7?x.toPrecision(3):num(x))+suffix
}
const scale=computed(()=>Math.max(Number(props.price),...methodKeys.map(k=>results.value[k]?.value??0),1e-10))
const multipleName=(k:MethodKey)=>k==='pb'?'PB':'PE'
function describe(key:MethodKey){
  const a=assumptions.value
  const input=(x:Entry)=>x===''?'未填':String(x)
  if(key==='yield')return '可持续每股分红 '+input(a.yield.dps)+' 元，目标股息率 '+input(a.yield.yield_pct)+'%'
  if(key==='pe')return '正常化 EPS '+input(a.pe.eps)+' 元，PE '+input(a.pe.pe)+' 倍'
  const g='，长期增速 '+input(a[key].growth_pct)+'%'
  if(key==='pb')return '每股净资产 '+input(a.pb.bvps)+' 元，可持续 ROE '+input(a.pb.roe_pct)+'%'+g
  if(key==='justified')return '当期 EPS '+input(a.justified.eps)+' 元，稳态派息率 '+input(a.justified.payout_pct)+'%'+g
  return (key==='ddm'?'逐年每股分红':'逐年每股 FCFE')+'（元） '+a[key].flows.map(input).join('、')+g
}
function noteLines():string[]{
  const enabled=methodKeys.filter(k=>state.value.enabled[k])
  if(!enabled.length)return []
  const lines=['','## 多模型交叉估值','各项独立试算。股息率法给出价格上限，折价按参考股价计算。']
  for(const key of enabled){
    const r=results.value[key]
    lines.push('','### '+methodNames[key],describe(key))
    if(!r){
      lines.push(validation(key)||errors.value[key]||'计算中，未记录结果。')
      continue
    }
    lines.push('- '+(key==='yield'?'价格上限':'每股估值')+' '+show(r.value,' 元')+'，当前折价 '+show(r.margin_pct,'%')+'，折后价 '+show(r.buy_price,' 元'))
    if(r.multiple!=null)lines.push('- '+multipleName(key)+' '+show(r.multiple,' 倍'))
    if(r.terminal_pv!=null)lines.push('- 预测期现值 '+show(r.explicit_pv,' 元')+'，末年终值 '+show(r.terminal_value,' 元')+'，终值现值 '+show(r.terminal_pv,' 元'))
  }
  return lines
}
const pending=computed(()=>methodKeys.some(k=>state.value.enabled[k]&&!validation(k)&&!errors.value[k]&&!results.value[k]))
defineExpose({noteLines,pending})
</script>

<template>
  <section class="panel stack methods">
    <div class="edge">
      <h2>多模型交叉估值</h2>
      <small>参考股价 {{show(price===''?null:price,' 元')}}　目标年化 {{show(required===''?null:required,'%')}}　安全边际 {{show(margin===''?null:margin,'%')}}</small>
    </div>
    <div class="workbench">
      <div class="stack editor">
        <div class="edge">
          <select v-model="active" aria-label="编辑估值模型">
            <option v-for="key in methodKeys" :key="key" :value="key">{{methodNames[key]}}</option>
          </select>
          <button class="text" type="button" @click="reset"><Ico name="refresh"/>重置本项</button>
        </div>
        <div class="cols fields">
          <template v-if="active==='yield'">
            <label>可持续每股分红（元）<input type="number" min="0" step="any" v-model.number="state.yield.dps" :placeholder="hint(dividends[0])"></label>
            <label>目标税前股息率（%）<input type="number" min="0" max="100" step="any" v-model.number="state.yield.yield_pct"></label>
          </template>
          <template v-else-if="active==='pe'">
            <label>正常化 EPS（元）<input type="number" min="0" step="any" v-model.number="state.pe.eps" :placeholder="hint(eps)"></label>
            <label>估值倍数 PE<input type="number" min="0" step="any" v-model.number="state.pe.pe" :placeholder="hint(pe)"></label>
          </template>
          <template v-else>
            <template v-if="active==='pb'">
              <label>每股净资产（元）<input type="number" min="0" step="any" v-model.number="state.pb.bvps" placeholder="待填写"></label>
              <label>可持续 ROE（%）<input type="number" min="0" step="any" v-model.number="state.pb.roe_pct" placeholder="待填写"></label>
            </template>
            <template v-if="active==='justified'">
              <label>当期 EPS（元）<input type="number" min="0" step="any" v-model.number="state.justified.eps" :placeholder="hint(eps)"></label>
              <label>稳态派息率（%）<input type="number" min="0" max="100" step="any" v-model.number="state.justified.payout_pct" placeholder="待填写"></label>
            </template>
            <label>长期增速（%）<input type="number" step="any" v-model.number="state[active].growth_pct"></label>
            <div v-if="current?.multiple!=null" class="multiple">
              <small>合理 {{multipleName(active)}}</small><strong>{{show(current.multiple,' 倍')}}</strong>
            </div>
            <fieldset v-if="active==='ddm'||active==='fcfe'">
              <legend class="label">{{years}} 年每股{{active==='ddm'?'分红':' FCFE'}}（元）</legend>
              <div class="flows">
                <label v-for="i in years" :key="i">第 {{i}} 年
                  <input v-if="active==='ddm'" type="number" min="0" step="any" v-model.number="state.ddm.flows[i-1]" :placeholder="hint(dividends[i-1])">
                  <input v-else type="number" step="any" v-model.number="state.fcfe.flows[i-1]" placeholder="待填写">
                </label>
              </div>
              <button v-if="active==='fcfe'&&state.fcfe.flows.slice(1,years).includes('')" type="button" class="text fill"
                :disabled="state.fcfe.flows[0]===''" @click="fillFcfe">用首年 FCFE 填补空白年份</button>
            </fieldset>
          </template>
        </div>
        <small v-if="active==='ddm'||active==='pe'||active==='yield'||active==='justified'">标有「沿用」的输入框留空时跟随{{active==='yield'?'首年分红':active==='ddm'?'各年基准分红':'主模型假设'}}，填入数值可单独调整。</small>
        <p class="muted">{{explanations[active]}}</p>
        <p v-if="active==='ddm'||active==='fcfe'" class="muted">终值从第 {{years+1}} 年起计，等于末年流量 ×（1 ＋ 长期增速）÷（目标年化 − 长期增速）。两项比率越接近，估值波动越大。</p>
        <button v-if="!state.enabled[active]" class="primary" type="button" @click="state.enabled[active]=true">加入对照</button>
        <p v-else-if="validation(active)" role="status" class="notice">{{validation(active)}}</p>
        <p v-else-if="errors[active]" role="alert" class="notice">{{errors[active]}}
          <button class="text" type="button" @click="retry[active]=(retry[active]??0)+1">重试</button>
        </p>
        <dl v-else-if="current?.terminal_pv!=null">
          <dt>预测期现值</dt><dd>{{show(current.explicit_pv,' 元')}}</dd>
          <dt>末年终值</dt><dd>{{show(current.terminal_value,' 元')}}</dd>
          <dt>终值现值</dt><dd>{{show(current.terminal_pv,' 元')}}</dd>
        </dl>
      </div>
      <div class="stack overview">
        <div class="table-wrap">
          <table>
            <thead><tr><th>参与对照</th><th>估值 / 元</th><th>当前折价</th><th>折后价 / 元</th></tr></thead>
            <tbody>
              <tr v-for="k in methodKeys" :key="k" :class="{selected:k===active}">
                <th scope="row"><div class="inline">
                  <input type="checkbox" :aria-label="'对照'+methodNames[k]" v-model="state.enabled[k]" @change="active=k">
                  <button type="button" :aria-pressed="active===k" @click="active=k">{{methodNames[k]}}</button>
                </div></th>
                <td v-if="!state.enabled[k]" colspan="3" class="muted">未选择</td>
                <td v-else-if="validation(k)||errors[k]" colspan="3"><button type="button" class="text warn" @click="active=k">{{errors[k]?'检查输入或重试':'待补充假设'}}</button></td>
                <template v-else-if="results[k]">
                  <td>{{show(results[k]?.value)}}
                    <div class="track" aria-hidden="true">
                      <span :style="{width:100*(results[k]?.value??0)/scale+'%'}"></span>
                      <i :style="{left:100*Number(price)/scale+'%'}"></i>
                    </div>
                  </td>
                  <td :class="{warn:(results[k]?.margin_pct??0)<0}">{{show(results[k]?.margin_pct,'%')}}</td>
                  <td class="emphasis">{{show(results[k]?.buy_price)}}</td>
                </template>
                <td v-else colspan="3" class="muted">计算中…</td>
              </tr>
            </tbody>
          </table>
        </div>
        <small>勾选模型加入对照，点击名称调整假设。<span class="legend">绿条表示估值，竖线标记参考股价。</span>股息率法显示价格上限。折价为负表示参考股价高于该项估值。折后价已扣除设定的安全边际。</small>
      </div>
    </div>
  </section>
</template>

<style scoped>
.methods{overflow-wrap:anywhere}
.workbench{display:grid;grid-template-columns:minmax(342px,1fr) minmax(0,1.65fr);align-items:start;gap:24px}
.editor,.overview{gap:12px}
.editor{background:#f4f7f4;padding:16px;border-radius:10px}
.editor .edge{gap:6px}
.editor select{font-weight:600;color:var(--sea);flex:1}
.fields{gap:10px;align-items:end}
.fill{margin-top:6px;font-size:12px}
.flows{display:grid;grid-template-columns:repeat(auto-fit,minmax(92px,1fr));gap:8px;margin-top:6px}
.editor label input{padding-inline:7px}
.editor input::placeholder{color:var(--muted)}
.multiple strong{display:block;font-size:19px;line-height:40px;color:var(--sea);margin-top:6px}
fieldset{grid-column:1/-1}
dl{border-top:1px solid var(--line);padding-top:10px;gap:4px;font-size:13px}
th,td{padding:8px 10px;background:transparent}
thead{background:#f6f8f6}
th:first-child{text-align:left;width:32%}
th button{font-size:13px;min-height:30px;color:var(--ink)}
.selected{background:var(--light)}
.selected button{color:var(--sea);font-weight:650}
.inline{gap:9px;flex-wrap:nowrap}
input[type=checkbox]{accent-color:var(--sea);height:16px;width:16px;min-height:16px;flex:none;margin:0}
.track{height:4px;background:#dce7df;position:relative;margin-top:3px;border-radius:3px}
.track span{display:block;height:100%;background:#6ba692;border-radius:3px}
.track i{position:absolute;top:-3px;width:2px;height:10px;background:var(--ink);transform:translateX(-1px)}
@media(max-width:950px){
  .workbench{grid-template-columns:100%;gap:14px}
  .editor{padding:12px}
}
@media(max-width:660px){
  .fields label,.fields .label{font-size:12px}
  .fields input{font-size:16px}
  .editor .text{font-size:12px}
  .track,.legend{display:none}
  th,td,th button,td button{font-size:12px;white-space:normal;padding:6px 3px}
  th button{text-align:left;padding:0}
  .inline{gap:5px}
  table{table-layout:fixed}
  th:first-child{width:33%}
}
</style>
