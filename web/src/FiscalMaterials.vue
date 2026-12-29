<script setup lang="ts">
import {computed,ref} from 'vue'
import {api,errorText,num} from './api'
import type {DocumentInfo} from './lens'
import type {Context,Sources,Material,Manual} from './fiscal'
const props=defineProps<{context:Context;edit:Sources;readonly:boolean}>()
const emit=defineEmits<{uploaded:[doc:DocumentInfo];busy:[value:boolean]}>()
const groups:Record<string,string>={filings:'财报',operations:'经营',shares:'股本',dividends:'派息',reference:'其他资料'}
const status:Record<string,string>={verified:'已核',pending:'待核',conflict:'冲突',missing:'缺失',na:'不适用'}
const fields:Record<string,string>={revenue:'累计营业收入',net_profit:'累计合并净利润',profit:'累计归母净利润',eps:'基本 EPS',shares:'普通股数',dividend:'现金派息',operations:'经营数据'}
const group=ref(''),state=ref(''),error=ref(''),parts=ref<Record<string,DocumentInfo['parts']>>({})
const docs=ref([...(props.context.documents||[])])
const cards=computed(()=>props.context.cards.filter(c=>(!group.value||c.group===group.value)&&(!state.value||c.status===state.value)))
function units(k:string){
  if(k==='eps')return ['元/股']
  if(k==='shares')return ['亿股','万股','股']
  return ['亿元','万元','元',...(k==='dividend'?['元/股']:[])]
}
function change(row:Manual){row.unit=row.field==='operations'?'':units(row.field)[0];row.value=''}
function add(){
  props.edit.manual.push({field:'profit',value:'',unit:'亿元',period:props.context.period,pub:'',locator:'',source:'',reason:''})
}
async function read(id:string){
  const doc=await api<DocumentInfo>('/documents/'+encodeURIComponent(id)+'/preview')
  if(doc.id!==id||!doc.parts?.length)throw new Error('资料原件或选段无法核实，请检查文档。')
  parts.value[id]=doc.parts
}
async function load(fn:()=>Promise<void>){
  emit('busy',true);error.value=''
  try{await fn()}catch(e){error.value=errorText(e)}finally{emit('busy',false)}
}
function select(id:string){
  if(!props.edit.materials.some(m=>m.id===id))props.edit.materials.push({id,period:props.context.period,pub:'',indices:[]})
}
function upload(e:Event){
  const input=e.target as HTMLInputElement,file=input.files?.[0]
  if(!file)return
  input.value=''
  void load(async()=>{
    const body=new FormData();body.append('file',file)
    const doc=await api<DocumentInfo>('/documents','POST',body)
    if(doc.status!=='ready')throw new Error(doc.warning||'文件内没有可提取的文字。')
    emit('uploaded',doc)
    if(!docs.value.some(d=>d.id===doc.id))docs.value.unshift(doc)
    await read(doc.id);select(doc.id)
  })
}
function choose(e:Event){
  const sel=e.target as HTMLSelectElement,id=sel.value
  sel.value=''
  if(id)void load(async()=>{await read(id);select(id)})
}
const name=(item:Material)=>docs.value.find(d=>d.id===item.id)?.filename||item.id
</script>
<template>
  <section class="panel stack">
    <div class="edge"><h2>收盘前可见的资料</h2>
      <small>上市日 {{context.listed}} · {{context.date}} 15:00 北京时间</small>
    </div>
    <div class="cols four">
      <div v-for="k in (['revenue','net_profit','profit','eps'] as const)" :key="k">
        <small>{{fields[k]}} · {{k==='eps'?'元/股':'亿元'}}</small><strong>{{num(context.actual[k],4)}}</strong>
      </div>
    </div>
    <div v-if="context.gaps.length" class="proof"><b>待核对</b>
      <p v-for="gap in context.gaps" :key="gap">{{gap}}</p>
    </div>
    <div class="inline">
      <select v-model="group" aria-label="资料类别"><option value="">全部类别</option><option v-for="(v,k) in groups" :key="k" :value="k">{{v}}</option></select>
      <select v-model="state" aria-label="核实状态"><option value="">全部状态</option><option v-for="(v,k) in status" :key="k" :value="k">{{v}}</option></select>
      <small>{{cards.length}} 条资料</small>
    </div>
    <div class="records">
      <details v-for="card in cards" :key="card.id">
        <summary><span :class="card.status==='verified'?'tag':'warn'">{{status[card.status]}}</span>　{{card.title}}</summary>
        <p>{{card.body}}</p>
        <p v-if="card.reason">采用理由　{{card.reason}}</p>
        <small>{{groups[card.group]}} · {{card.period}} · {{card.pub||'公布时间待核'}} · {{card.source}} {{card.locator}}</small>
        <small v-if="card.captured_at">采集于 {{card.captured_at}}</small>
        <small>证据编号 {{card.id}}　{{card.sha256||card.raw_sha256}}</small>
      </details>
    </div>
    <template v-if="!readonly">
      <details :open="!!edit.manual.length">
        <summary>手动摘录与冲突裁定 · {{edit.manual.length}} 条</summary>
        <p>财报摘录只填所选报告期年初至期末累计值。若与原披露冲突，须填写采用理由，原披露仍可查阅。仅知日期时从下一交易日可用。</p>
        <div v-for="(row,i) in edit.manual" :key="i" class="entry stack">
          <div class="cols four">
            <label>摘录字段<select v-model="row.field" @change="change(row)"><option v-for="(name,key) in fields" :key="key" :value="key">{{name}}</option></select></label>
            <label>原文数值<input v-model.number="row.value" type="number" step="any"></label>
            <label>原文单位<input v-if="row.field==='operations'" v-model.trim="row.unit">
              <select v-else v-model="row.unit"><option v-for="u in units(row.field)" :key="u">{{u}}</option></select></label>
            <label>统计期末<input v-model="row.period" type="date"></label>
            <label>公布时间<input v-model.trim="row.pub" placeholder="YYYY-MM-DD HH:mm:ss"></label>
            <label>来源<input v-model.trim="row.source" placeholder="公告或报告名称"></label>
            <label>原文位置<input v-model.trim="row.locator" placeholder="页码或表格位置"></label>
            <label>采用理由<input v-model="row.reason"></label>
          </div>
          <button class="text" @click="edit.manual.splice(i,1)">移除本条</button>
        </div>
        <button @click="add"><Ico name="plus"/>添加摘录</button>
      </details>
      <details :open="!!(edit.materials.length+edit.project_ids.length)">
        <summary>选取文档与既有研究 · {{edit.materials.length+edit.project_ids.length}} 份</summary>
        <p>仅上传到个人资料库。可选用授权归档整理的 TXT、财报 PDF 或表格。上传后还需勾选段落，模型请求需另行确认。</p>
        <div class="cols">
          <label>上传个人资料<input type="file" accept=".pdf,.txt,.csv,.xlsx,.md,.json" @change="upload"></label>
          <label>已有资料<select @change="choose"><option value="">选择一份文件</option><option v-for="doc in docs" :key="doc.id" :value="doc.id">{{doc.filename}}</option></select></label>
        </div>
        <p role="alert" class="warn" v-if="error">{{error}}</p>
        <div v-for="(item,i) in edit.materials" :key="item.id" class="entry">
          <div class="edge"><b>{{name(item)}} · {{item.indices.length}} 段</b><button @click="edit.materials.splice(i,1)">移除</button></div>
          <div class="cols"><label>资料期末<input type="date" v-model="item.period"></label>
            <label>公开时间<input v-model.trim="item.pub" placeholder="YYYY-MM-DD 或精确时间"></label></div>
          <button v-if="!parts[item.id]" @click="load(()=>read(item.id))">展开原文</button>
          <div v-else class="parts">
            <label v-for="p in parts[item.id]" class="check" :key="p.index"><input type="checkbox" v-model="item.indices" :value="p.index"><span>{{p.label}} · {{p.text}}</span></label>
          </div>
        </div>
        <label v-for="proj in context.projects" class="check" :key="proj.id"><input type="checkbox" :value="proj.id" v-model="edit.project_ids">{{proj.title}}</label>
      </details>
    </template>
  </section>
</template>
<style scoped>
.records{display:grid;gap:6px;max-height:370px;overflow:auto}
.records details{background:white;border-top:1px solid var(--line);border-radius:0}
.records small,strong{display:block;overflow-wrap:anywhere}
strong{font-size:18px}
p,.entry{margin:10px 0}
.entry{padding-top:12px;border-top:1px solid var(--line)}
@media(max-width:550px){details .cols{grid-template-columns:1fr}}
</style>
