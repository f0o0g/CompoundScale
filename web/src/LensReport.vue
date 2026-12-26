<script setup lang="ts">
import {computed,ref} from 'vue'
import {api,errorText} from './api'
import {checks,sides,stances,type Study,type StudyRow,type Verdict} from './lens'
import {downloadNote} from './downloadNote'
const props=defineProps<{study:Study;linked:StudyRow[]}>()
const emit=defineEmits<{back:[];challenge:[];saved:[v:Verdict];parent:[id:string]}>()
const s=props.study
const copy=(v:Verdict):Verdict=>({...v,checks:[...v.checks]})
const draft=ref<Verdict>(s.verdict?copy(s.verdict):{
  revision:0,checks:s.arguments.map(()=>'pending'),conclusion:'',next:'',stance:'unknown'
})
const initial=ref(JSON.stringify(draft.value))
const dirty=computed(()=>initial.value!==JSON.stringify(draft.value))
const saving=ref(false),message=ref('')
const sources=computed(()=>new Map(s.evidence.map(e=>[e.id,e])))
function link(id:string){
  const origin=sources.value.get(id)?.source.split(' · ')[0]
  return origin&&/^https:\/\/\S+$/i.test(origin)?origin:''
}
const reviewed=computed(()=>draft.value.checks.filter(c=>c!=='pending').length)
function canLeave(){
  return !saving.value&&(!dirty.value||window.confirm('本次研究有未保存的核查标记或结论，确定放弃吗？'))
}
defineExpose({canLeave})
async function save(){
  if(saving.value||!dirty.value||!draft.value.conclusion.trim())return
  saving.value=true;message.value=''
  try{
    const v=await api<Verdict>('/research/'+s.id+'/verdict','POST',draft.value)
    draft.value=copy(v);initial.value=JSON.stringify(v);emit('saved',v)
  }catch(e){message.value=errorText(e)}
  finally{saving.value=false}
}
function download(){
  const v=draft.value
  const mode=s.mode==='mock'?'本地演练':'DeepSeek'
  const lines=['# '+s.name+' · '+s.skill_name+' · '+mode,'',
    [s.code,s.cutoff+' 收盘','批次 '+s.release_id,'Skill v'+s.skill_version,'记录 '+s.id].join(' · '),
    s.parent_id?'关联研究 '+s.parent_id:'','', '## 待检验观点','',s.thesis||'未填写','',
    '## '+mode,'',s.analysis,'']
  s.arguments.forEach((a,i)=>{
    const e=sources.value.get(a.evidence_id)
    lines.push('### '+(i+1)+' · '+sides[a.side]+' · '+checks[v.checks[i]],'',a.point,'')
    if(e)lines.push(e.id+' · '+e.title+' · '+e.source,'','> '+a.quote.split('\n').join('\n> '),'')
    lines.push('核查方法　'+a.verify,'')
  })
  lines.push('## 后续问题','',...s.questions.map(q=>'- '+q),'',
    '## 个人判断 · '+stances[v.stance]+' · '+(dirty.value||!v.revision?'未保存草稿':'v'+v.revision),'',
    v.conclusion||'尚未记录','',v.next,'','记录时间　'+s.analyzed_at)
  downloadNote(s.code+'-'+s.cutoff+'-'+s.skill_name.replace(/[^\w\u4e00-\u9fff.-]/g,'_')+'-'+mode+'.md',lines)
}
</script>

<template>
<fieldset :disabled="saving" class="stack report">
  <section class="panel stack">
    <div class="edge">
      <div><h2>{{s.name}} · {{s.skill_name}}</h2><small>{{s.code}}　{{s.cutoff}} 收盘　Skill v{{s.skill_version}}　{{s.analyzed_at}}</small></div>
      <div class="inline">
        <button @click="emit('back')">新建研究</button>
        <button @click="download">导出 Markdown</button>
        <button v-if="s.skill_id!=='devil'" class="primary" @click="emit('challenge')">发起反方分析</button>
        <button v-if="s.parent_id" class="text" @click="emit('parent',s.parent_id)">查看原研究</button>
      </div>
    </div>
    <p v-if="s.thesis" class="proof">待检验观点　{{s.thesis}}</p>
    <div class="inline">
      <span v-if="s.mode==='mock'" class="demo">本地演练 · 未调用 DeepSeek</span><span v-else class="tag">DeepSeek · 待本人核对</span>
      <span class="muted">{{s.evidence.length}} 份依据　·　已核对 {{reviewed}} / {{s.arguments.length}} 项</span>
    </div>
    <p class="multiline">{{s.analysis}}</p>
    <small>系统只核对引文能否在所选原文中找到。资料是否真实、时点是否正确、论据能否支持判断仍需本人核查。</small>
  </section>
  <div class="reading">
    <div class="stack">
      <article v-for="(a,i) in s.arguments" :key="i" class="panel stack">
        <div class="edge">
          <span class="tag" :class="a.side">{{i+1}}　{{sides[a.side]}}</span>
          <select v-model="draft.checks[i]" :aria-label="'第 '+(i+1)+' 项核查'">
            <option v-for="(label,id) in checks" :value="id" :key="id">{{label}}</option>
          </select>
        </div>
        <h2>{{a.point}}</h2>
        <div v-if="sources.has(a.evidence_id)" class="citation">
          <small>{{a.evidence_id}}　{{sources.get(a.evidence_id)?.title}} ·
            <template v-if="link(a.evidence_id)">
              <a :href="link(a.evidence_id)" rel="noopener noreferrer" target="_blank">查看资料来源 ↗</a>
              {{sources.get(a.evidence_id)?.source.slice(link(a.evidence_id).length)}}
            </template>
            <template v-else>{{sources.get(a.evidence_id)?.source}}</template>
          </small>
          <blockquote class="multiline">{{a.quote}}</blockquote>
          <details v-if="a.quote!==sources.get(a.evidence_id)?.text"><summary>查看所选上下文</summary><pre>{{sources.get(a.evidence_id)?.text}}</pre></details>
        </div>
        <small v-else>未匹配可核对的原文，需补充材料。</small>
        <p><b>如何核查　</b>{{a.verify}}</p>
      </article>
    </div>
    <div class="stack">
      <section class="panel stack">
        <div class="edge"><h2>我的判断</h2><small>{{dirty?'未保存':draft.revision?'已保存 · v'+draft.revision:'仅在本地记录'}}</small></div>
        <label>核查结论<select v-model="draft.stance" aria-label="核查结论">
          <option v-for="(label,id) in stances" :key="id" :value="id">{{label}}</option>
        </select></label>
        <label>判断依据<textarea v-model="draft.conclusion" rows="5" maxlength="3000" placeholder="哪些证据改变了你的判断？还存在哪些分歧？"></textarea></label>
        <label>下次验证条件<textarea v-model="draft.next" rows="3" maxlength="1500" placeholder="要追踪的指标、临界值和下一次披露时间"></textarea></label>
        <p v-if="message" role="alert" class="notice">{{message}}</p>
        <button class="primary" @click="save" :disabled="!dirty||!draft.conclusion.trim()">保存个人结论</button>
        <details v-if="s.verdict_history?.length"><summary>历次判断 · {{s.verdict_history.length}}</summary>
          <p v-for="v in s.verdict_history" :key="v.revision" class="past">v{{v.revision}}　{{stances[v.stance]}} · {{v.saved_at}}<br>{{v.conclusion}}<br>{{v.next}}</p>
        </details>
      </section>
      <section v-if="linked.length" class="panel stack">
        <h2>关联研究</h2>
        <button class="related" v-for="r in linked" :key="r.id" @click="emit('parent',r.id)">
          <span>{{r.skill_name}} · {{r.stance?stances[r.stance]:r.status==='review'?'待核对':'待完成'}}</span>
          <small>{{r.created_at}} ↗</small>
        </button>
      </section>
      <section class="panel stack">
        <h2>下一步核查</h2>
        <p v-for="(q,i) in s.questions" :key="i">{{i+1}}. {{q}}</p>
        <details><summary>本次授权的原文 · {{s.evidence.length}}</summary>
          <div v-for="e in s.evidence" :key="e.id" class="past">
            <p>{{e.id}} · {{e.title}} · {{e.source}}</p><pre>{{e.text}}</pre>
          </div>
          <p>数据批次 {{s.release_id}}</p>
        </details>
      </section>
    </div>
  </div>
</fieldset>
</template>
<style scoped>
.reading{display:grid;grid-template-columns:minmax(0,1.65fr) minmax(0,1fr);gap:18px;align-items:start}
.report .panel{gap:12px;overflow-wrap:anywhere}
.report article{min-width:0}
.against{color:#954228;background:#fcede5}
.unknown{background:#eff2ed;color:#536458}
.citation{border-left:3px solid #78a998;background:#f4f8f6;padding:12px 16px}
.citation details{padding:0}
blockquote{margin:6px 0 0}
.multiline{white-space:pre-wrap}
.past{border-top:1px solid var(--line);padding:12px 0}
.report .related{align-self:stretch;justify-content:space-between;white-space:normal;flex-wrap:wrap}
@media(max-width:900px){.reading{grid-template-columns:minmax(0,1fr)}}
</style>
