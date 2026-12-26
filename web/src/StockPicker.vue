<script setup lang="ts">
import {computed,nextTick,ref,watch} from 'vue'
import type {Stock} from './api'

const props=defineProps<{
  stocks:Pick<Stock,'code'|'name'>[];modelValue:string;label:string
  disabled?:boolean;empty?:string;fallbackName?:string
}>()
const emit=defineEmits<{'update:modelValue':[code:string]}>()
const box=ref<HTMLElement>(),trigger=ref<HTMLButtonElement>(),input=ref<HTMLInputElement>(),list=ref<HTMLElement>()
const expanded=ref(false),query=ref(''),cursor=ref(0)
const selected=computed(()=>props.stocks.find(s=>s.code===props.modelValue))
const caption=computed(()=>props.modelValue?[selected.value?.name||props.fallbackName,props.modelValue].filter(Boolean).join(' · '):props.empty||'选择公司')
const matches=computed(()=>{
  const q=query.value.trim().toLowerCase()
  return q?props.stocks.filter(s=>s.code.includes(q)||s.name.toLowerCase().includes(q)):props.stocks
})
const results=computed(()=>matches.value.slice(0,30))
const listId=computed(()=>'choices-'+props.label)
watch(query,()=>{cursor.value=0;if(list.value)list.value.scrollTop=0})
watch(()=>props.disabled,busy=>{if(busy)expanded.value=false})
async function show(){
  if(props.disabled)return
  query.value='';cursor.value=0;expanded.value=true
  await nextTick()
  input.value?.focus()
}
function close(){
  expanded.value=false
  trigger.value?.focus()
}
function blur(event:FocusEvent){
  if(!box.value?.contains(event.relatedTarget as Node|null))expanded.value=false
}
function select(code?:string){
  if(!code||props.disabled)return
  close()
  if(code!==props.modelValue)emit('update:modelValue',code)
}
function nativeChange(event:Event){
  const field=event.target as HTMLSelectElement,code=field.value
  field.value=props.modelValue
  select(code)
}
function keydown(e:KeyboardEvent){
  if(e.isComposing)return
  if(e.key==='Escape'){e.preventDefault();close();return}
  if(e.key==='Enter'){e.preventDefault();select(results.value[cursor.value]?.code);return}
  if(!['ArrowUp','ArrowDown'].includes(e.key))return
  e.preventDefault()
  cursor.value=Math.max(0,Math.min(results.value.length-1,cursor.value+(e.key==='ArrowDown'?1:-1)))
  list.value?.children[cursor.value]?.scrollIntoView({block:'nearest'})
}
</script>
<template>
  <select v-if="stocks.length<=80" :aria-label="label" :value="modelValue" :disabled="disabled" @change="nativeChange">
    <option v-if="!modelValue||empty" value="" disabled>{{empty||'选择公司'}}</option>
    <option v-if="modelValue&&!selected" :value="modelValue">{{caption}}</option>
    <option v-for="s in stocks" :value="s.code" :key="s.code">{{s.name}} · {{s.code}}</option>
  </select>
  <div v-else ref="box" class="picker" @focusout="blur">
    <button type="button" class="trigger" ref="trigger" :aria-label="label" aria-haspopup="listbox" :aria-expanded="expanded"
      :disabled="disabled" :title="caption" @click="expanded?close():show()" @keydown.down.prevent="show">
      <span>{{caption}}</span><Ico :name="modelValue?'down':'search'"/>
    </button>
    <div v-if="expanded" class="popup">
      <input type="search" role="combobox" ref="input" autocomplete="off" :aria-label="'搜索'+label" placeholder="代码或名称"
        v-model="query" :aria-controls="listId" aria-expanded="true" aria-autocomplete="list"
        :aria-activedescendant="results[cursor]?listId+'-'+cursor:undefined" @keydown="keydown">
      <ul ref="list" role="listbox" :aria-label="label" :id="listId">
        <li v-for="(s,i) in results" :key="s.code" role="option" :id="listId+'-'+i" :aria-selected="s.code===modelValue"
          :class="{active:i===cursor}" @mousedown.prevent @click="select(s.code)">{{s.name}} <small>{{s.code}}</small></li>
      </ul>
      <small v-if="!matches.length" role="status">未找到匹配的股票</small>
      <small v-else-if="matches.length>results.length" role="status">共 {{matches.length}} 家，仅列前 {{results.length}} 家</small>
    </div>
  </div>
</template>
<style scoped>
.picker{width:210px;max-width:100%;position:relative;text-align:left;font-weight:400}
.trigger{display:flex;align-items:center;justify-content:space-between;font-weight:400;width:100%}
.trigger span{overflow:hidden;text-overflow:ellipsis}
.popup{position:absolute;left:0;top:calc(100% + 4px);z-index:12;background:#fff;border:1px solid var(--line);box-shadow:0 6px 20px #0a392721;border-radius:9px;padding:10px;min-width:min(204px,88vw);width:100%}
.popup input{display:block;width:100%;padding:6px 9px;min-height:35px}
.popup ul{list-style:none;margin:7px -3px 0;padding:0;overflow:auto;max-height:min(250px,35vh)}
.popup li{cursor:pointer;display:flex;align-items:center;justify-content:space-between;gap:4px;padding:8px 6px;border-radius:5px;font-size:13px}
.popup li:hover,.popup li.active{background:var(--light);color:var(--sea)}
.popup li[aria-selected=true]{font-weight:650}
.popup>small{display:block;text-align:center;padding-top:8px}
@media(max-width:610px){.trigger{font-size:13px;padding-inline:7px}}
</style>
