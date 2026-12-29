<script setup lang="ts">
import {computed,nextTick,ref,useId,watch} from 'vue'
import {fiscalPeriod,fiscalYears} from './fiscal'
import {usePickerPopup} from './usePickerPopup'

const props=defineProps<{modelValue:string;periods:string[];reported?:string[];disabled?:boolean}>()
const emit=defineEmits<{'update:modelValue':[period:string]}>()
const root=ref<HTMLElement>(),trigger=ref<HTMLButtonElement>(),popup=ref<HTMLElement>()
const {opened,position,show,close}=usePickerPopup(root,trigger,popup)
const id=useId(),year=ref(0)
const selected=computed(()=>fiscalPeriod(props.modelValue))
const groups=computed(()=>fiscalYears(props.periods))
const years=computed(()=>[...groups.value.keys()])
const index=computed(()=>years.value.indexOf(year.value))
const options=computed(()=>groups.value.get(year.value)||[])
const latest=computed(()=>props.reported?.[0]&&fiscalPeriod(props.reported[0]))

function focusOption(row?:number){
  const buttons=popup.value?.querySelectorAll<HTMLButtonElement>('.choice')
  if(!buttons?.length)return
  const current=options.value.findIndex(p=>p.period===props.modelValue)
  buttons[Math.max(0,Math.min(row??current,buttons.length-1))]?.focus()
}
function open(){
  if(opened.value||props.disabled||!years.value.length)return
  year.value=selected.value.year
  show()
  void nextTick(()=>{position();focusOption()})
}
// Only choosing a report commits a change. Browsing years preserves unsaved work.
function browse(delta:number){
  const next=years.value[index.value+delta]
  if(next==null)return
  year.value=next
  void nextTick(()=>focusOption())
}
function choose(period:string){
  close(true)
  if(!props.disabled&&period!==props.modelValue)emit('update:modelValue',period)
}
watch(year,()=>void nextTick(()=>{
  position()
  // Replacing the focused report row or disabling an end arrow can drop focus.
  if(opened.value&&!popup.value?.contains(document.activeElement))focusOption()
}))
watch([()=>props.disabled,()=>props.modelValue,groups],()=>close())
</script>
<template>
  <div class="fiscal-period" ref="root" @keydown.esc.stop.prevent="close(true)">
    <button ref="trigger" type="button" class="trigger" aria-label="起点报告期" aria-haspopup="dialog"
      :aria-expanded="opened" :aria-controls="opened?id:undefined" :disabled="disabled||!years.length"
      :title="selected.report+'（'+modelValue+'） · 预测 '+selected.year+' 年 '+selected.months"
      @click="opened?close():open()" @keydown.down.prevent="open">
      <span>{{selected.year}} 财年</span><span class="report">{{selected.report}}</span><Ico name="down"/>
    </button>
    <div v-if="opened" ref="popup" :id="id" class="menu" role="dialog" aria-label="选择财年和起点报告">
      <div class="heading">
        <button type="button" aria-label="上一财年" :disabled="index===years.length-1" @click="browse(1)"><Ico name="prev"/></button>
        <label>目标财年
          <select v-model.number="year" aria-label="目标财年">
            <option v-for="y in years" :key="y" :value="y">{{y}} 年</option>
          </select>
        </label>
        <button type="button" aria-label="下一财年" :disabled="index===0" @click="browse(-1)"><Ico name="next"/></button>
      </div>
      <div class="row columns"><span>起点报告</span><span>预测区间</span><span v-if="reported">财报资料</span></div>
      <div role="group" :aria-label="year+' 财年'" @keydown.left.prevent="browse(1)" @keydown.right.prevent="browse(-1)">
        <button type="button" v-for="(p,i) in options" :key="p.period" class="row choice"
          :aria-pressed="p.period===modelValue" @click="choose(p.period)"
          @keydown.down.prevent="focusOption(i+1)" @keydown.up.prevent="focusOption(i-1)"
          @keydown.home.prevent="focusOption(0)" @keydown.end.prevent="focusOption(options.length-1)">
          <span>{{p.report}}<small>{{p.period}}</small></span>
          <span>{{p.forecast}}<small>{{p.months}}</small></span>
          <span v-if="reported" class="status" :class="{missing:!reported.includes(p.period)}">{{reported.includes(p.period)?'已收录':'可补录'}}</span>
          <Ico v-if="p.period===modelValue" name="check"/>
        </button>
      </div>
      <div v-if="latest" class="foot">
        <small>最新已收录</small>
        <button type="button" class="text" @click="choose(latest.period)">{{latest.report}}<Ico name="arrow"/></button>
      </div>
      <small v-else-if="reported" class="foot">暂无已收录的财报，可选择报告期手动补录。</small>
    </div>
  </div>
</template>
<style scoped>
.fiscal-period{width:232px;max-width:100%;position:relative}
.trigger{width:100%;justify-content:space-between;font-weight:500}
.report{border-left:1px solid var(--line);padding-left:12px;color:var(--sea)}
.trigger[aria-expanded=true]{border-color:var(--sea);box-shadow:0 0 0 3px #0f664f17}
.menu{position:absolute;z-index:24;width:min(356px,100vw - 16px);max-height:calc(100dvh - 16px);overflow:auto;background:white;border:1px solid var(--line);border-radius:12px;box-shadow:0 8px 32px #103c3426,0 2px 5px #103c340a;padding:10px}
.heading,.heading label,.foot{display:flex;justify-content:space-between;align-items:center;gap:8px}
.menu .heading button{min-height:32px;padding:5px;border:0;color:var(--sea)}
.heading label{font-size:13px;color:var(--muted);font-weight:500}
.menu .heading select{width:auto;margin:0;padding:3px 7px;min-height:32px;border-color:transparent;font-size:15px;font-weight:650;color:var(--ink)}
.menu .heading select:hover{background:var(--light)}
.row{display:grid;grid-template-columns:1fr 1fr 52px 16px;gap:5px;align-items:center;text-align:left;padding:8px 10px}
.columns{color:var(--muted);font-size:12px;margin-top:4px}
.choice{width:100%;font-size:14px;font-weight:550;border:0}
.choice small{display:block;margin-top:1px}
.choice[aria-pressed=true]{color:var(--sea);background:var(--light)}
.choice:focus-visible{outline-offset:-2px;outline-width:2px}
.status{font-size:12px;color:var(--sea)}
.status.missing{color:var(--muted);font-weight:400}
.foot{border-top:1px solid var(--line);padding:7px 10px 0;margin-top:5px}
@media(max-width:550px){.fiscal-period{width:100%}.trigger{justify-content:center;gap:14px}}
@media(max-width:380px){.row{grid-template-columns:1fr 1fr 48px 15px;padding-inline:4px;gap:3px}.choice{font-size:13px}}
</style>
