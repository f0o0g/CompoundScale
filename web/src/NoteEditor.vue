<script setup lang="ts">
import {computed,ref,watch,onMounted,onUnmounted} from 'vue'
import {api,errorText} from './api'
import {categories,defaultArticle,limit,type Article,type Note,type NoteStatus} from './notes'
import ArticleBody from './ArticleBody.vue'

const props=defineProps<{original?:Note}>()
const emit=defineEmits<{close:[message:string];dirty:[value:boolean]}>()
const source=props.original
const initial:Article=source?{title:source.title,category:source.category,format:source.format,content:source.content}:defaultArticle()
const form=ref({...initial})
const dirty=computed(()=>JSON.stringify(form.value)!==JSON.stringify(initial))
const published=source?.status==='published'
const busy=ref(false),preview=ref(false),error=ref(''),filename=ref('')
const fileInput=ref<HTMLInputElement>()
const bytes=computed(()=>new TextEncoder().encode(form.value.content).length)
const ready=computed(()=>!!form.value.title.trim()&&!!form.value.content.trim()&&bytes.value<=limit)
watch(dirty,value=>emit('dirty',value))
function warn(event:BeforeUnloadEvent){
  if(dirty.value){event.preventDefault();event.returnValue=true}
}
onMounted(()=>window.addEventListener('beforeunload',warn))
onUnmounted(()=>window.removeEventListener('beforeunload',warn))
function close(message=''){
  if(!message&&dirty.value&&!confirm('还有未保存的修改。确定放弃并返回吗？'))return
  emit('dirty',false)
  emit('close',message)
}
async function importNote(event:Event){
  const input=event.target as HTMLInputElement
  const file=input.files?.[0]
  input.value=''
  if(!file||busy.value)return
  error.value=''
  if(!/\.(txt|md|markdown)$/i.test(file.name)){error.value='请使用 .md、.markdown 或 .txt 文件。';return}
  if(file.size>limit){error.value='文件大于 256 KiB，请拆分后导入。';return}
  busy.value=true
  try{
    const text=new TextDecoder('utf-8',{fatal:true}).decode(await file.arrayBuffer()).replace(/\r\n?/g,'\n')
    if(!text.trim()||text.includes('\0'))throw Error()
    if(form.value.content&& !confirm('导入会替换编辑器里的正文，确定继续吗？'))return
    const markdown=!/\.txt$/i.test(file.name)
    const heading=markdown?text.match(/^\s*#\s+([^\n]+)\n+/):null
    const useHeading=heading&&!form.value.title.trim()&&text.slice(heading[0].length).trim()
    if(!form.value.title.trim()){
      const title=useHeading&&heading?heading[1].trim():file.name.replace(/\.[^.]+$/,'')
      form.value.title=Array.from(title).slice(0,120).join('')
    }
    form.value.content=useHeading&&heading?text.slice(heading[0].length):text
    form.value.format=markdown?'markdown':'text'
    filename.value=file.name
  }catch{error.value='无法读取正文，请检查文件是否为非空 UTF-8 文本。'}
  finally{busy.value=false}
}
async function save(status:NoteStatus){
  if(busy.value||!ready.value)return
  if(published&&status==='draft'&&!confirm('将当前内容保存为草稿，并从笔记栏目撤下这篇文章？'))return
  error.value='';busy.value=true
  try{
    await api<Note>('/admin/notes'+(source?'/'+source.id:''),source?'PUT':'POST',
      {...form.value,version:source?.version,status})
    close(status==='draft'?(published?'文章已撤回并存为草稿':'草稿已保存'):(published?'已更新发布内容':'已发布到笔记栏目'))
  }catch(e){error.value=errorText(e)}
  finally{busy.value=false}
}
async function remove(){
  if(!source||busy.value||!confirm('确定永久删除《'+source.title+'》吗？此操作无法撤销。'))return
  error.value='';busy.value=true
  try{
    await api('/admin/notes/'+source.id,'DELETE',{version:source.version})
    close('笔记已删除')
  }catch(e){error.value=errorText(e)}
  finally{busy.value=false}
}
</script>
<template>
  <section class="editor stack">
    <button class="text" @click="close()" :disabled="busy"><Ico name="back"/>返回笔记管理</button>
    <div class="titlebar">
      <div class="inline"><h1>{{source?'编辑文章':'新建文章'}}</h1><span class="tag">{{published?'已发布':'草稿'}}</span><small v-if="dirty">有未保存的修改</small></div>
      <button @click="preview=!preview" :disabled="busy">{{preview?'返回编辑':'预览文章'}}</button>
    </div>
    <ArticleBody v-if="preview" :article="form" class="preview"/>
    <fieldset v-show="!preview" class="panel stack" :disabled="busy">
      <div class="inline import">
        <input type="file" ref="fileInput" hidden accept=".md,.markdown,.txt" @change="importNote">
        <button @click="fileInput?.click()"><Ico name="upload"/>导入文件</button>
        <div><p v-if="filename">已导入 {{filename}}</p>
          <small>UTF-8 格式的 Markdown 或 TXT，最大 256 KiB。点击保存或发布后才会上传正文。</small>
        </div>
      </div>
      <div class="fields">
        <label>文章标题<input v-model="form.title" maxlength="120" placeholder="输入标题，或从文件导入"></label>
        <label>分类<select v-model="form.category"><option v-for="(label,key) in categories" :key="key" :value="key">{{label}}</option></select></label>
        <label>正文格式<select v-model="form.format"><option value="markdown">Markdown</option><option value="text">纯文本</option></select></label>
      </div>
      <label>正文<textarea v-model="form.content" rows="13" placeholder="在这里写下你的想法…"></textarea></label>
      <div class="edge">
        <small>{{form.format==='markdown'?'支持标题、引用、列表和加粗，图片与 HTML 按文字显示。':'纯文本保留换行和缩进。'}}</small>
        <small :class="{warn:bytes>limit}">{{(bytes/1024).toFixed(1)}} / 256 KiB</small>
      </div>
    </fieldset>
    <p class="notice" role="alert" v-if="error">{{error}}</p>
    <div class="edge actions">
      <button class="text danger" v-if="source" @click="remove" :disabled="busy">删除文章</button>
      <small v-else><Ico name="lock"/> 草稿仅在后台可见</small>
      <div class="inline">
        <button :disabled="busy||!ready" @click="save('draft')">{{published?'撤回为草稿':'保存草稿'}}</button>
        <button class="primary" :disabled="busy||!ready" @click="save('published')">{{published?'更新文章':'发布文章'}}</button>
      </div>
    </div>
  </section>
</template>
<style scoped>
.editor{max-width:1020px;margin:auto}
.fields{display:grid;grid-template-columns:minmax(0,1fr) 150px 145px;gap:15px}
.import{border-bottom:1px solid var(--line);padding-bottom:18px}
.import p{font-size:13px}
.editor textarea{line-height:1.8;font-size:15px;padding:15px}
.danger{color:#a33a2c}
.preview{width:100%}
@media(max-width:650px){
 .fields{grid-template-columns:1fr 1fr;gap:10px}
 .fields label:first-child{grid-column:span 2}
 .actions .inline{margin-left:auto}
}
</style>
