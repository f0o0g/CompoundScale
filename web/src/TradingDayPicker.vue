<script setup lang="ts">
import {computed,nextTick,onUnmounted,ref,useId,watch} from 'vue'
import {dayInPeriod,daysOfMonth,shiftWeek,tradingDays} from './tradingDays'

const props=defineProps<{
  label:string;modelValue:string;dates:string[];disabled?:boolean;showLabel?:boolean;followLatest?:boolean;outdated?:boolean
}>()
const emit=defineEmits<{'update:modelValue':[day:string];refresh:[]}>()
const id=useId()
const root=ref<HTMLElement>(),trigger=ref<HTMLButtonElement>(),popup=ref<HTMLElement>()
const opened=ref(false),cursor=ref('')
const calendar=computed(()=>tradingDays(props.dates))
const days=computed(()=>calendar.value.days)
const last=computed(()=>days.value.at(-1)||'')
const selected=computed(()=>props.modelValue||(props.followLatest?last.value:''))
const index=computed(()=>days.value.indexOf(selected.value))
const month=computed(()=>cursor.value.slice(0,7))
const year=computed(()=>month.value.slice(0,4))
const months=computed(()=>calendar.value.months.filter(m=>m.startsWith(year.value)))
const monthIndex=computed(()=>calendar.value.months.indexOf(month.value))
const available=computed(()=>calendar.value.byMonth.get(month.value)||[])
const cells=computed(()=>daysOfMonth(month.value))
const weekdays=['一','二','三','四','五','六','日']

function position(){
  const panel=popup.value,button=trigger.value
  if(!panel||!button||!root.value)return
  const anchor=button.getBoundingClientRect(),box=root.value.getBoundingClientRect()
  const margin=8,w=panel.offsetWidth,h=panel.offsetHeight
  const left=Math.max(margin,Math.min(anchor.left+(anchor.width-w)/2,document.documentElement.clientWidth-w-margin))
  const below=anchor.bottom+7,above=anchor.top-7-h
  const top=below+h<=window.innerHeight-margin?below:above>=margin?above:Math.max(margin,window.innerHeight-h-margin)
  panel.style.left=left-box.left+'px'
  panel.style.top=top-box.top+'px'
}
function outside(event:Event){
  if(!root.value?.contains(event.target as Node))close()
}
function close(focus=false){
  if(!opened.value)return
  opened.value=false
  document.removeEventListener('pointerdown',outside,true)
  document.removeEventListener('focusin',outside,true)
  window.removeEventListener('resize',position)
  if(focus)trigger.value?.focus({preventScroll:true})
}
async function focusDay(){
  await nextTick()
  position()
  popup.value?.querySelector<HTMLButtonElement>('.day[tabindex="0"]')?.focus({preventScroll:true})
}
function open(){
  if(opened.value||props.disabled||!days.value.length)return
  cursor.value=index.value>=0?selected.value:last.value
  opened.value=true
  document.addEventListener('pointerdown',outside,true)
  document.addEventListener('focusin',outside,true)
  window.addEventListener('resize',position)
  void focusDay()
}
watch([()=>props.disabled,()=>props.modelValue,days],()=>close())
onUnmounted(()=>close())
function choose(day:string){
  if(props.disabled||(!day&&!props.followLatest)||(day&&!days.value.includes(day)))return
  close(true)
  if(day!==props.modelValue)emit('update:modelValue',day)
  else if(props.followLatest&&day==='')emit('refresh')
}
function step(n:1|-1){
  const day=days.value[index.value+n]
  if(day&&index.value>=0)choose(day)
}
// Browsing months never commits a date or discards an unfinished valuation.
function browse(target?:string){
  if(!target)return
  cursor.value=dayInPeriod(calendar.value,cursor.value,target)||cursor.value
}
function moveMonth(n:1|-1){
  const next=monthIndex.value+n
  browse(calendar.value.months[next])
  // At the first or last month the clicked arrow becomes disabled and loses focus.
  if(next===0||next===calendar.value.months.length-1)void focusDay()
  else void nextTick(position)
}
function changePeriod(event:Event){
  browse((event.target as HTMLSelectElement).value)
  void nextTick(position)
}
function navigate(e:KeyboardEvent){
  const i=days.value.indexOf(cursor.value)
  let day:string|undefined
  switch(e.key){
    case 'ArrowLeft':day=days.value[i-1];break
    case 'ArrowRight':day=days.value[i+1];break
    case 'ArrowUp':day=shiftWeek(days.value,cursor.value,-1);break
    case 'ArrowDown':day=shiftWeek(days.value,cursor.value,1);break
    case 'Home':day=available.value[0];break
    case 'End':day=available.value.at(-1);break
    case 'PageUp':case 'PageDown':
      browse(calendar.value.months[monthIndex.value+(e.key==='PageUp'?-1:1)])
      break
    default:return
  }
  e.preventDefault()
  if(day)cursor.value=day
  void focusDay()
}
</script>
<template>
  <div ref="root" class="trading-date" :class="{field:showLabel}" @keydown.esc.stop.prevent="close(true)">
    <label v-if="showLabel" :for="id">{{label}}</label>
    <div class="date-bar" :class="{following:followLatest&&!modelValue}">
      <button type="button" class="step" aria-label="上一交易日" title="上一交易日"
        :disabled="disabled||index<=0" @click="step(-1)"><Ico name="prev"/></button>
      <button type="button" ref="trigger" :id="id" class="date-button" :aria-label="label"
        :title="label+' · '+(selected||'暂无数据')" aria-haspopup="dialog" :aria-expanded="opened"
        :aria-controls="opened?id+'-calendar':undefined" :disabled="disabled||!days.length"
        @click="opened?close():open()" @keydown.down.prevent="open"
        @keydown.left.prevent="step(-1)" @keydown.right.prevent="step(1)">
        <span v-if="followLatest&&!modelValue" class="latest">{{outdated?'旧版':'最新'}}</span>
        <Ico v-else name="date"/>{{selected||'暂无日期'}}<Ico name="down"/>
      </button>
      <button type="button" class="step" aria-label="下一交易日" title="下一交易日"
        :disabled="disabled||index<0||index===days.length-1" @click="step(1)"><Ico name="next"/></button>
    </div>
    <div v-if="opened" ref="popup" class="calendar" role="dialog" :aria-label="label+'日历'" :id="id+'-calendar'">
      <div class="period">
        <button type="button" aria-label="上个月" :disabled="monthIndex<=0"
          @click="moveMonth(-1)"><Ico name="prev"/></button>
        <div class="jump">
          <select aria-label="年份" :value="year" @change="changePeriod">
            <option v-for="y in calendar.years" :value="y" :key="y">{{y}} 年</option>
          </select>
          <select aria-label="月份" :value="month" @change="changePeriod">
            <option v-for="m in months" :value="m" :key="m">{{Number(m.slice(5))}} 月</option>
          </select>
        </div>
        <button type="button" aria-label="下个月" :disabled="monthIndex===calendar.months.length-1"
          @click="moveMonth(1)"><Ico name="next"/></button>
      </div>
      <div class="dates" role="group" :aria-label="month" @keydown="navigate">
        <span v-for="w in weekdays" :key="w" aria-hidden="true">{{w}}</span>
        <button type="button" v-for="cell in cells" :key="cell.date" class="day" :style="{gridColumn:cell.column}"
          :aria-label="cell.date+' 星期'+weekdays[cell.column-1]" :aria-pressed="cell.date===selected"
          :tabindex="cell.date===cursor?0:-1" :disabled="!available.includes(cell.date)"
          @click="choose(cell.date)">{{cell.day}}</button>
      </div>
      <div class="shortcuts">
        <button type="button" :title="days[0]" @click="choose(days[0])">最早</button>
        <small aria-live="polite">本月可选 {{available.length}} 天</small>
        <button type="button" :title="followLatest?'读取最新发布的行情':'当前版本最后一个交易日 · '+last" @click="choose(followLatest?'':last)">{{followLatest?'跟随最新':'最新'}}</button>
      </div>
    </div>
  </div>
</template>
<style scoped>
.trading-date{position:relative;width:214px;max-width:100%;font-size:14px;font-weight:400;color:var(--ink);text-align:left}
.trading-date.field{width:100%}
.trading-date>label{display:block;margin-bottom:6px}
.date-bar{display:flex;align-items:stretch;container-type:inline-size;border:1px solid #cfdcd5;background:#fff;border-radius:7px}
.date-bar:has([aria-expanded=true]){border-color:var(--sea);box-shadow:0 0 0 3px #0f664f17}
.trading-date .date-bar button{min-height:38px;border:none;background:none;padding:0;border-radius:6px;font-weight:500;gap:7px}
.trading-date .date-bar button:hover:enabled,.trading-date .calendar button:hover:enabled{background:var(--light);color:var(--sea)}
.date-bar .step{flex:0 0 34px;color:var(--sea)}
.date-bar .step:disabled{opacity:1;color:#b7c7be}
.date-bar .date-button{flex:1;position:relative}
.date-button:before,.date-button:after{content:'';position:absolute;top:9px;bottom:9px;width:1px;background:var(--line);left:0}
.date-button:after{left:auto;right:0}
.date-button .ico{color:var(--sea);width:16px}
.date-button .ico:last-child{width:14px;color:var(--muted)}
.latest{font-size:11px;color:var(--sea);font-weight:600;background:var(--light);border-radius:4px;padding:1px 4px}
.calendar{position:absolute;z-index:24;width:min(322px,100vw - 16px);max-height:calc(100dvh - 16px);overflow:auto;overscroll-behavior:contain;background:#fff;border:1px solid #d5e3db;border-radius:12px;box-shadow:0 8px 32px #103c3426,0 2px 5px #103c340a;padding:12px 14px 8px}
.period,.shortcuts,.jump{display:flex;align-items:center;justify-content:space-between}
.trading-date .calendar button{border:0;padding:0;min-height:32px;font-size:14px;background:none;color:var(--sea)}
.calendar .period button{width:32px}
.jump{gap:4px}
.calendar .jump select{font-size:15px;font-weight:600;color:var(--ink);background:transparent;border:1px solid transparent;padding:3px 5px;min-height:32px}
.calendar .jump select:hover{background:#f1f6f2}
.dates{display:grid;grid-template-columns:repeat(7,minmax(0,1fr));justify-items:center;align-items:center;row-gap:2px;margin:6px 0 10px}
.dates span{font-size:12px;line-height:28px;color:var(--muted)}
.trading-date .dates .day{border-radius:8px;color:var(--ink);font-weight:500;width:36px;min-height:34px}
.trading-date .dates .day:disabled{color:#b6bfbd;opacity:1}
.trading-date .dates .day[aria-pressed=true]:enabled{background:var(--sea);color:white;font-weight:650}
.dates .day:focus-visible{outline-width:2px;outline-offset:0}
.shortcuts{border-top:1px solid var(--line);padding-top:7px}
.trading-date .shortcuts button{font-size:13px;padding:0 8px}
@container (max-width:207px){
 .date-button .ico:last-child{display:none}
 .date-bar .step{flex-basis:29px}
 .trading-date .date-bar button{gap:4px}
}
@container (max-width:172px){
 .date-button .ico{display:none}
 .date-bar .step{flex-basis:26px}
 .date-bar .date-button{font-size:13px}
 .latest{padding-inline:1px}
}
@container (max-width:153px){.following .step{display:none}}
@container (max-width:137px){.date-bar .step{display:none}}
@media(max-height:545px){
 .trading-date .dates .day{min-height:29px}
 .dates{row-gap:1px;margin:2px 0 6px}
}
</style>
