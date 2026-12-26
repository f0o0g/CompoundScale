<script setup lang="ts">
import {computed,ref,onMounted} from 'vue'
import {api,errorText} from './api'
import {categories,type Category,type Note,type Summary} from './notes'
import ArticleBody from './ArticleBody.vue'
import NoteEditor from './NoteEditor.vue'

const props=defineProps<{admin?:boolean;owner?:boolean}>()
const emit=defineEmits<{manage:[];back:[];read:[];dirty:[value:boolean]}>()
const root=props.admin?'/admin/notes':'/notes'
const list=ref<Summary[]>([]),current=ref<Note>()
const editing=ref(false),loading=ref(false),error=ref(''),message=ref('')
const category=ref<Category|'all'>('all'),query=ref(''),state=ref('all')
const filters={all:'全部',...categories} as const
const visible=computed(()=>list.value.filter(n=>
  (category.value==='all'||n.category===category.value)&&
  (state.value==='all'||state.value===n.status)&&
  n.title.toLowerCase().includes(query.value.trim().toLowerCase())))
function reset(){
  category.value='all';query.value='';state.value='all'
}
async function reload(){
  loading.value=true;error.value=''
  try{list.value=(await api<{notes:Summary[]}>(root)).notes}
  catch(e){error.value=errorText(e);list.value=[]}
  finally{loading.value=false}
}
async function open(id?:string){
  if(loading.value)return
  loading.value=true;error.value='';message.value=''
  try{
    current.value=id?await api<Note>(root+'/'+id):undefined
    editing.value=!!props.admin
    window.scrollTo(0,0)
  }catch(e){error.value=errorText(e)}
  finally{loading.value=false}
}
function close(result=''){
  message.value=result
  current.value=undefined;editing.value=false
  if(result)reset()
  window.scrollTo(0,0)
  void reload()
}
onMounted(reload)
</script>
<template>
  <NoteEditor v-if="admin&&editing" :original="current" @dirty="emit('dirty',$event)" @close="close"/>
  <div v-else-if="current" class="stack reader">
    <button class="text" @click="close()"><Ico name="back"/>返回笔记列表</button>
    <ArticleBody :article="current" :date="current.published_at"/>
  </div>
  <section v-else class="journal stack">
    <button v-if="admin" class="text" @click="emit('back')"><Ico name="back"/>返回设置与任务</button>
    <div class="titlebar">
      <div>
        <h1>{{admin?'笔记管理':'笔记'}}</h1>
        <p class="muted">{{admin?'仅本人可编辑 · 发布后在笔记栏目显示':'价值投资学习笔记与个人杂谈'}}</p>
      </div>
      <div v-if="admin" class="inline">
        <button class="text" @click="emit('read')">查看笔记栏目<Ico name="arrow"/></button>
        <button class="primary" @click="open()" :disabled="loading"><Ico name="plus"/>新建文章</button>
      </div>
      <button v-else-if="owner" @click="emit('manage')"><Ico name="lock"/>笔记管理</button>
    </div>
    <div class="proof" v-if="message" role="status"><Ico name="check"/> {{message}}</div>
    <div class="notice edge" v-if="error" role="alert">{{error}}<button @click="reload">重新加载</button></div>
    <div class="panel entries">
      <div class="edge tools">
        <div class="toggle" role="group" aria-label="笔记分类">
          <button v-for="(label,key) in filters" :key="key" :aria-pressed="key===category" @click="category=key">{{label}}</button>
        </div>
        <div class="inline">
          <select v-if="admin" v-model="state" aria-label="文章状态">
            <option value="all">全部状态</option><option value="draft">草稿</option><option value="published">已发布</option>
          </select>
          <div class="condition"><Ico name="search"/><input type="search" v-model="query" aria-label="搜索标题" placeholder="搜索标题"></div>
        </div>
      </div>
      <div v-if="loading&&!list.length" class="empty" role="status">正在读取笔记…</div>
      <div v-else-if="!visible.length&&!error" class="empty blank">
        <Ico name="notes"/>
        <template v-if="list.length">
          <h2>没有匹配的笔记</h2>
          <button class="text" @click="reset">清除筛选</button>
        </template>
        <template v-else-if="admin">
          <h2>还没有文章</h2>
          <p>点击「新建文章」，可以直接写作或导入 Markdown、TXT 文件。</p>
        </template>
        <template v-else>
          <h2>还没有发布笔记</h2>
          <p v-if="owner">在「设置与任务」的「笔记管理」中发布后，文章会显示在这里。</p>
        </template>
      </div>
      <button class="entry" v-for="note in visible" :key="note.id" :disabled="loading" @click="open(note.id)">
        <span class="stamp">
          <span class="tag" :class="{essay:note.category==='essay'}">{{categories[note.category]}}</span>
          <small>{{admin?'更新于 '+note.updated_at.slice(0,16):note.published_at?.slice(0,10)}}</small>
        </span>
        <span class="caption">
          <strong>{{note.title}}</strong>
          <span class="muted">{{note.excerpt}}</span>
        </span>
        <span class="inline">
          <span class="tag" v-if="admin" :class="{draft:note.status==='draft'}">{{note.status==='draft'?'草稿':'已发布'}}</span>
          <Ico name="next"/>
        </span>
      </button>
      <div class="count" v-if="list.length">共 {{visible.length}} 篇</div>
    </div>
  </section>
</template>
<style scoped>
.journal{max-width:1080px;margin:auto}
.reader{max-width:860px;margin:auto}
.reader article{width:100%}
.entries{padding:0;overflow:hidden}
.tools{padding:18px 25px;border-bottom:1px solid var(--line)}
.tools .toggle{width:275px;margin:0}
.tools .inline{flex-wrap:nowrap}
.tools .condition{flex:1;width:215px}
.tools .condition input{width:100%}
.blank{padding:clamp(65px,12vh,130px) 20px;font-size:14px}
.blank>.ico{height:46px;width:46px;stroke-width:1.1;color:#7a9c88}
.blank h2{margin:16px auto 6px;color:var(--deep);font-weight:600}
.entry{width:100%;text-align:left;display:grid;grid-template-columns:160px minmax(0,1fr) auto;gap:24px;justify-content:stretch;white-space:normal;border:0;border-bottom:1px solid var(--line);border-radius:0;padding:24px 28px}
.entry:focus-visible{outline-offset:-3px}
.stamp,.caption{display:flex;flex-direction:column;align-items:flex-start;gap:8px;overflow-wrap:anywhere;min-width:0}
.essay,.draft{background:#f4eee1;color:#875929}
.caption strong{font:600 20px/1.5 "Songti SC",STSong,SimSun,serif;color:var(--deep)}
.caption .muted{max-width:100%;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.count{padding:15px 25px;color:var(--muted);font-size:13px;text-align:right}
@media(max-width:765px){
 .tools{padding:14px}
 .tools .toggle,.tools>.inline{width:100%}
 .entry{padding:18px;grid-template-columns:minmax(0,1fr) auto;gap:12px}
 .caption{grid-column:1/-1;grid-row:2}
 .stamp{flex-direction:row;align-items:center;flex-wrap:wrap}
 .caption strong{font-size:18px}
}
</style>
