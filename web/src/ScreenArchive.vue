<script setup lang="ts">
import {computed,ref} from 'vue'
import {api,basisNames,errorText,timestamp,type SavedScreen,type ScreenDraft,type ScreenSummary} from './api'

const props=defineProps<{draft:ScreenDraft;waiting:boolean;replay:(saved:SavedScreen)=>Promise<void>}>()
const emit=defineEmits<{clear:[];deleted:[id:string]}>()
const panel=ref<'new'|'list'|''>(''),name=ref('')
const records=ref<ScreenSummary[]>([]),pending=ref(false),error=ref(''),notice=ref('')
const endpoint='/saved-screens'
const description=(s:ScreenDraft|ScreenSummary)=>[s.date,s.universe==='index'?'上证综指成分 A 股':'沪市 A 股',
  basisNames[s.basis],s.view==='whole'?'公司整体':'A 股'].join(' · ')
const invalidName=computed(()=>!name.value.trim()||Array.from(name.value.trim()).length>60)

async function act(task:()=>Promise<void>){
  if(pending.value)return
  pending.value=true;notice.value='';error.value=''
  try{await task()}catch(e){error.value=errorText(e)}
  finally{pending.value=false}
}
async function list(){
  records.value=(await api<{screens:ScreenSummary[]}>(endpoint)).screens
}
function toggle(value:'new'|'list'){
  error.value='';notice.value=''
  panel.value=panel.value===value?'':value
  if(panel.value==='list')void act(list)
}
function save(){
  if(invalidName.value||props.waiting)return
  void act(async()=>{
    const result=await api<ScreenSummary>(endpoint,'POST',{...props.draft,name:name.value.trim()})
    notice.value='已保存《'+result.name+'》，共 '+result.count+' 条结果。'
    name.value='';panel.value='list'
    await list()
  })
}
function open(record:ScreenSummary,action:'replay'|'download'|'delete'){
  const path=endpoint+'/'+encodeURIComponent(record.id)
  if(action==='delete'&&!window.confirm('永久删除筛选《'+record.name+'》及其原始结果？此操作无法撤销。'))return
  void act(async()=>{
    if(action==='delete'){
      await api(path,'DELETE')
      records.value=records.value.filter(item=>item.id!==record.id)
      emit('deleted',record.id)
      notice.value='已删除《'+record.name+'》。'
      return
    }
    const saved=await api<SavedScreen>(path)
    if(action==='replay'){
      await props.replay(saved)
      panel.value=''
      window.scrollTo(0,0)
      return
    }
    const link=document.createElement('a')
    link.href=URL.createObjectURL(new Blob([JSON.stringify(saved,null,2)],{type:'application/json;charset=utf-8'}))
    link.download='CompoundScale-选股-'+saved.date+'-'+saved.id+'.json'
    link.click()
    window.setTimeout(()=>URL.revokeObjectURL(link.href),1000)
  })
}
</script>
<template>
  <div class="edge">
    <slot/>
    <div class="inline archive-actions">
      <button class="text" @click="emit('clear')" :disabled="pending">清空条件</button>
      <button @click="toggle('new')" :disabled="pending" :aria-expanded="panel==='new'">保存筛选</button>
      <button @click="toggle('list')" :disabled="pending" :aria-expanded="panel==='list'">已保存筛选</button>
    </div>
  </div>
  <section v-if="panel" class="stack archive" aria-label="历史选股记录" :aria-busy="pending">
    <p v-if="error" class="notice" role="alert">{{error}}</p>
    <p v-if="notice" class="emphasis" role="status">{{notice}}</p>
    <p v-if="pending" role="status">正在处理…</p>
    <template v-if="panel==='new'">
      <div class="edge">
        <strong>{{description(draft)}} · {{draft.codes.length}} 家</strong>
        <small>版本 {{draft.release_id}}</small>
      </div>
      <form class="inline" @submit.prevent="save">
        <label>筛选名称<input v-model="name" placeholder="例如 高股息与现金流" :disabled="pending" required></label>
        <button class="primary" :disabled="pending||invalidName||waiting">确认保存</button>
        <button type="button" :disabled="pending" @click="toggle('new')">取消</button>
      </form>
      <small v-if="waiting" class="warn">尚未取得自选名单，请稍后重试或前往「我的组合」检查。</small>
      <small v-else-if="name.trim()&&invalidName" class="warn">名称不能超过 60 个字符。</small>
      <small v-else>保存当前条件、排序、自选名单和全部页的结果。重放使用原日期和原数据版本。</small>
    </template>
    <template v-else>
      <div class="edge">
        <strong>历史选股记录 · {{records.length}}</strong>
        <button class="text" :disabled="pending" @click="act(list)"><Ico name="refresh"/>重新读取</button>
      </div>
      <small v-if="!records.length&&!pending&&!error">暂无记录。调整条件后，点击「保存筛选」保留当日结果。</small>
      <div v-if="records.length" class="records">
        <div v-for="r in records" :key="r.id" class="edge record">
          <div>
            <strong>{{r.name}}</strong> <span class="tag">{{r.count}} 家</span>
            <p>{{description(r)}}</p>
            <small>{{timestamp(r.created_at)}} 保存 · 版本 {{r.release_id}}</small>
          </div>
          <div class="inline">
            <button :disabled="pending" @click="open(r,'replay')">按原版重放</button>
            <button :disabled="pending" @click="open(r,'download')">导出原始 JSON</button>
            <button class="text warn" :disabled="pending" @click="open(r,'delete')">删除</button>
          </div>
        </div>
      </div>
    </template>
  </section>
</template>
<style scoped>
.archive{background:#f6f9f6;border-radius:9px;margin-top:10px;padding:14px;gap:9px;overflow-wrap:anywhere}
.archive p{font-size:13px;margin:3px 0}
.archive label{flex:1 1 240px}
.archive-actions button,.record button{font-size:13px;min-height:34px;padding:4px 9px}
.archive-actions [aria-expanded=true]{color:var(--sea);border-color:var(--sea)}
.records{max-height:420px;overflow:auto}
.record{border-top:1px solid var(--line);padding:12px 2px}
.record>div:first-child{flex:1 1 250px;min-width:0}
.record .tag{margin-left:5px;white-space:nowrap}
@media(max-width:765px){
  .archive{padding:10px}
  .archive-actions{min-width:100%;justify-content:space-between}
  .archive-actions button,.record button{font-size:12px;padding-inline:6px}
  .record .inline{gap:4px}
}
</style>
