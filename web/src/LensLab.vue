<script setup lang="ts">
import {computed,onMounted,reactive,ref,watch} from 'vue'
import {api,errorText,num,params,type Session,type Stock,type Budget} from './api'
import {stances,type Lens,type EvidenceSet,type StudyRow,type Study,type Verdict,type Preview,type DocumentInfo} from './lens'
import LensReport from './LensReport.vue'
import StockPicker from './StockPicker.vue'
import TradingDayPicker from './TradingDayPicker.vue'

const props=defineProps<{stocks:Stock[];release:string;code:string;date:string;active:boolean;session:Session;
  skills:Lens[];docs:DocumentInfo[];busy:boolean;budget?:Budget}>()
const emit=defineEmits<{loadDoc:[d:DocumentInfo];upload:[event:Event];refresh:[];added:[skill:Lens]}>()
const code=ref(props.code||props.stocks.find(s=>s.code==='600900')?.code||props.stocks[0]?.code||'600900')
const date=ref(props.date),lensId=ref('buffett'),thesis=ref(''),mode=ref('mock')
const selected=ref<string[]>([]),picked=reactive<Record<string,number[]>>({}),whole=reactive<Record<string,boolean>>({})
const snapshot=ref<EvidenceSet>(),error=ref(''),working=ref(false),loading=ref(false),showAll=ref(false)
const rows=ref<StudyRow[]>([]),history=ref(false),filter=ref(''),record=ref<Study>(),parentId=ref('')
const preview=ref<Preview>(),confirmed=ref(false),requestId=ref(''),report=ref<InstanceType<typeof LensReport>>()
const list=computed(()=>props.skills.filter(s=>!props.skills.some(t=>s.name===t.name&&s.version<t.version)))
const activeLens=computed(()=>list.value.find(s=>s.id===lensId.value))
const cards=computed(()=>snapshot.value?.cards||[])
const relevant=computed(()=>cards.value.filter(c=>c.tags.includes(lensId.value)))
const visible=computed(()=>!relevant.value.length||showAll.value?cards.value:
  cards.value.filter(c=>c.tags.includes(lensId.value)||selected.value.includes(c.id)))
const oldRows=computed(()=>rows.value.filter(r=>!filter.value||r.code===filter.value))
const archived=computed(()=>[...new Map(rows.value.map(r=>[r.code,r.name])).entries()])
const selections=computed(()=>props.docs.filter(d=>whole[d.id]||picked[d.id]?.length)
  .map(d=>whole[d.id]?{id:d.id,all:true}:{id:d.id,indices:[...picked[d.id]]}))
const total=computed(()=>selected.value.length+selections.value.length)
const live=computed(()=>props.session.deepseek_enabled&&props.budget?.live_available)
const ready=computed(()=>!!snapshot.value&&!!activeLens.value&&!loading.value&&
  (lensId.value!=='devil'||!!thesis.value.trim())&&(total.value>0||!!thesis.value.trim()))
const dirty=computed(()=>!record.value&&(!!total.value||!!thesis.value.trim()))
function canLeave(){
  if(working.value)return false
  if(report.value?.canLeave()===false)return false
  return !dirty.value||window.confirm('未预览的投资观点和勾选范围将被清空，继续吗？')
}
defineExpose({canLeave,selectCompany})
async function act(fn:()=>Promise<void>){
  if(working.value)return
  working.value=true;error.value=''
  try{await fn()}catch(e){error.value=errorText(e)}
  finally{working.value=false}
}
function clearSources(){
  selected.value=[];showAll.value=false
  for(const d of props.docs){whole[d.id]=false;picked[d.id]=[]}
}
function edit(){
  clearSources()
  preview.value=undefined;confirmed.value=false;requestId.value='';record.value=undefined
  parentId.value='';thesis.value='';mode.value='mock';error.value='';history.value=false
}
let fetchId=0,pinned=props.release
async function readCards(release=pinned){
  const n=++fetchId;loading.value=true;error.value='';snapshot.value=undefined
  pinned=release
  try{
    const data=await api<EvidenceSet>('/research/evidence?'+params({code:code.value,date:date.value,release_id:release}))
    if(n!==fetchId)return
    pinned=data.release_id;date.value=data.date;snapshot.value=data
  }catch(e){if(n===fetchId)error.value=errorText(e)}
  finally{if(n===fetchId)loading.value=false}
}
function selectCompany(symbol:string,day:string,release=pinned){
  if(!canLeave())return false
  edit();code.value=symbol;date.value=day;void readCards(release)
  return true
}
async function refresh(){
  rows.value=(await api<{runs:StudyRow[]}>('/research')).runs.filter(r=>r.kind==='lens').reverse()
}
onMounted(()=>{void readCards();void act(refresh)})
watch(()=>props.active,active=>{
  if(!active)confirmed.value=false
  else if(!working.value)void act(refresh)
})
watch(live,available=>{if(!available)mode.value='mock'})
watch(lensId,()=>{showAll.value=false})
function uploadSkill(event:Event){
  const input=event.target as HTMLInputElement,file=input.files?.[0]
  input.value=''
  if(!file)return
  void act(async()=>{
    if(file.size>65536)throw new Error('请将 Markdown 指令缩短至 64 KiB 以内。')
    const skill=await api<Lens>('/skills','POST',{kind:'lens',name:file.name.replace(/\.md$/i,''),content:await file.text()})
    emit('added',skill);lensId.value=skill.id
  })
}
function expand(doc:DocumentInfo,e:Event){
  if(!(e.target as HTMLDetailsElement).open)return
  picked[doc.id]??=[]
  emit('loadDoc',doc)
}
function markChoices(){
  selected.value=[...new Set([...selected.value,...relevant.value.map(c=>c.id)])]
}
function displayPreview(p:Preview){
  confirmed.value=false;preview.value=p
  requestId.value=Array.from(crypto.getRandomValues(new Uint32Array(4)),n=>n.toString(16)).join('-')
  window.scrollTo(0,0)
}
function prepare(){
  if(!ready.value||!snapshot.value)return
  void act(async()=>{
    const run=await api<Study>('/research','POST',{code:code.value,year:Number(date.value.slice(0,4)),cutoff:date.value,kind:'lens',
      release_id:snapshot.value!.release_id,card_ids:selected.value,skill_id:lensId.value,thesis:thesis.value,parent_id:parentId.value})
    const endpoint='/research/'+run.id
    try{
      const p=await api<Preview>(endpoint+'/preview','POST',{mode:mode.value,selections:selections.value})
      record.value=run;displayPreview(p)
    }catch(e){
      await api(endpoint,'DELETE').catch(()=>{})
      throw e
    }
    await refresh()
  })
}
function restoreSelection(s:Study){
  clearSources()
  selected.value=s.cards.map(c=>c.id)
  for(const item of s.preview?.selection.selections||[]){
    whole[item.id]=!!item.all;picked[item.id]=item.indices||[]
  }
}
function returnToEditor(){
  const r=record.value
  if(!r||r.status==='pending')return
  void act(async()=>{
    // Preserve the request ledger when revisiting an interrupted live call.
    if(!r.request_id)await api('/research/'+r.id,'DELETE')
    record.value=undefined;preview.value=undefined;confirmed.value=false;mode.value='mock'
    if(!activeLens.value)lensId.value=list.value.find(s=>s.name===r.skill_name)?.id||'buffett'
    await refresh()
  })
}
async function view(id:string){
  const s=await api<Study>('/research/'+id)
  edit();record.value=s;date.value=s.cutoff;code.value=s.code;lensId.value=s.skill_id
  thesis.value=s.thesis;parentId.value=s.parent_id
  if(s.status==='preview'&&s.preview){
    restoreSelection(s);mode.value=s.preview.mode;displayPreview(s.preview)
  }else if(!s.arguments)restoreSelection(s)
  await readCards(s.release_id)
  window.scrollTo(0,0)
}
function open(id:string){
  if(canLeave())void act(()=>view(id))
}
function send(){
  if(!preview.value||!confirmed.value||!record.value||(preview.value.mode==='live'&&!live.value))return
  const id=record.value.id,p=preview.value
  void act(async()=>{
    confirmed.value=false
    try{
      await api('/research/'+id+'/send','POST',{fingerprint:p.fingerprint,request_id:requestId.value,mode:p.mode,confirmed:true})
    }finally{
      emit('refresh')
      await view(id);await refresh()
    }
  })
}
function next(challenge:boolean){
  const s=record.value
  if(!s||!canLeave())return
  edit()
  if(challenge){
    // Only the thesis is proposed for reuse. No file, card or private verdict is selected.
    parentId.value=s.id;lensId.value='devil';thesis.value=s.thesis
  }else{
    if(!activeLens.value)lensId.value='buffett'
    void readCards()
  }
  window.scrollTo(0,0)
}
function saved(v:Verdict){
  const s=record.value!
  if(s.verdict)(s.verdict_history??=[]).push(s.verdict)
  s.verdict=v;s.status='complete'
  const row=rows.value.find(r=>r.id===s.id)
  if(row){row.stance=v.stance;row.status='complete'}
}
const status=(r:StudyRow)=>r.stance?stances[r.stance]:r.status==='preview'?'待确认':r.status==='pending'?'待核账':r.status==='draft'?'草稿':'待核对'
</script>

<template>
<fieldset :disabled="working||busy" class="stack lab">
  <div class="edge actions">
    <div class="inline" v-if="!record">
      <StockPicker :model-value="code" label="流派研究公司" :stocks="stocks" :fallback-name="snapshot?.name"
        :disabled="working||busy" @update:model-value="selectCompany($event,date)"/>
      <TradingDayPicker label="研究收盘日" :model-value="date" :dates="snapshot?.dates||[]" :disabled="working||busy||loading"
        @update:model-value="selectCompany(code,$event)"/>
      <small v-if="loading">读取当时可见的资料…</small>
      <small v-else-if="snapshot">本地财务依据 {{cards.length}} 项</small>
    </div>
    <button v-else class="text" @click="next(false)">← 返回流派选择</button>
    <div class="inline">
      <small>本月可用 ¥ {{num(budget?.remaining,4)}}</small>
      <button :aria-expanded="history" @click="history=!history;history&&act(refresh)">研究档案 · {{rows.length}}</button>
    </div>
  </div>
  <section class="panel stack" v-if="history">
    <div class="edge">
      <h2>研究档案</h2>
      <select v-model="filter" aria-label="档案公司">
        <option value="">全部公司</option>
        <option v-for="[symbol,name] in archived" :value="symbol" :key="symbol">{{name}} · {{symbol}}</option>
      </select>
    </div>
    <p class="muted" v-if="!oldRows.length">没有符合条件的研究记录。预览后可在这里找回草稿和结论。</p>
    <div v-else class="history">
      <button v-for="r in oldRows" :key="r.id" @click="open(r.id)">
        <b>{{r.name}} · {{r.skill_name}}</b>
        <span>{{r.cutoff}} 收盘</span>
        <small>{{r.created_at}} {{r.mode==='mock'?' · 本地演练':r.mode==='live'?' · DeepSeek':''}}</small>
        <span class="tag">{{status(r)}}</span>
      </button>
    </div>
  </section>
  <div v-if="error" class="notice" role="alert">{{error}}
    <template v-if="!snapshot&&!record">
      <button @click="readCards()">重新读取</button>
      <button v-if="date" @click="selectCompany(code,'')">读取本版最新交易日</button>
    </template>
  </div>
  <LensReport v-if="record?.arguments" ref="report" :key="record.id" :study="record" :linked="rows.filter(r=>r.parent_id===record?.id)" @saved="saved" @back="next(false)" @challenge="next(true)" @parent="open"/>
  <section v-else-if="record&&preview" class="panel stack preview">
    <div class="edge">
      <div>
        <h2>核对本次{{preview.mode==='mock'?'演练':'发送'}}内容</h2>
        <p class="muted">{{record.name}} · {{record.cutoff}} 收盘 · {{record.skill_name}} v{{record.skill_version}}</p>
      </div>
      <button @click="returnToEditor">返回修改</button>
    </div>
    <p v-if="preview.mode==='mock'" class="proof">仅在本地按关键词匹配已选原文，生成核查问题。本次不联网调用模型，费用为零。</p>
    <p v-else class="notice">确认后将向 DeepSeek 发送下方内容。预计预留 ¥ {{num(preview.estimate,4)}}，本月剩余 ¥ {{num(budget?.remaining,4)}}。</p>
    <pre>{{preview.prompt}}</pre>
    <p v-if="preview.estimate>(budget?.remaining??0)" class="warn">可用额度不足，请减少选区或核对月度预算。</p>
    <p v-if="preview.mode==='live'&&!live" class="warn">DeepSeek 暂不可用，请检查「设置与任务」中的 API 接入和预算。</p>
    <label class="check"><input v-model="confirmed" type="checkbox" :disabled="preview.mode==='live'&&!live">{{preview.mode==='mock'?'已核对选区，确认本地演练':'已核对选区，同意发送给 DeepSeek 并计费'}}</label>
    <button class="primary" :disabled="!confirmed||preview.estimate>(budget?.remaining??0)||(preview.mode==='live'&&!live)" @click="send">{{preview.mode==='mock'?'生成核查清单':'确认发送给 DeepSeek'}}</button>
  </section>
  <section v-else-if="record" class="panel stack">
    <h2>{{record.name}} · {{record.skill_name}}</h2>
    <p v-if="record.status==='pending'" class="notice">调用状态未确认，请在设置与任务中核对费用，避免重复发送。</p>
    <p v-else>此草稿尚未完成。请重新核对原始观点和选区，预览后再发起。</p>
    <button v-if="record.status!=='pending'" @click="returnToEditor">重新选择研究依据</button>
    <button v-else @click="open(record.id)">刷新核账状态</button>
  </section>
  <div v-else class="layout">
    <section class="panel lenses">
      <h2>研究视角</h2>
      <div class="choices">
        <button v-for="s in list" :key="s.id" :aria-label="s.name" :aria-pressed="lensId===s.id" @click="lensId=s.id">
          <b>{{s.name}}</b><span v-if="lensId===s.id">›</span>
        </button>
      </div>
      <details><summary>上传研究 Skill</summary>
        <label>Markdown 指令<input type="file" accept=".md" @change="uploadSkill"></label>
        <small>同名上传会新增版本。自定义指令在真实调用时执行，本地模式只提供通用核查清单。</small>
      </details>
    </section>
    <div class="stack main">
      <section v-if="activeLens" class="panel stack focus">
        <div class="edge">
          <div class="inline"><h2>{{activeLens.name}}</h2><span>{{activeLens.focus}}</span></div>
          <small>Skill v{{activeLens.version}}</small>
        </div>
        <details>
          <summary>查看研究问题与指令</summary>
          <pre>{{activeLens.content}}</pre>
        </details>
        <p v-if="parentId" class="notice">已关联原研究。请核对待检验观点，重新勾选本次可用资料。不会附带原结论或原选区。</p>
        <label>{{lensId==='devil'?'要反驳的投资理由（必填）':'待检验的投资观点（选填）'}}
          <textarea v-model="thesis" aria-label="投资观点" rows="2" maxlength="3000"
            :placeholder="lensId==='devil'?'写下你认为值得持有的理由，再选取可能推翻它的证据。':'例如，企业的高回报能否在扩大再投资后延续？'"></textarea>
        </label>
      </section>
      <section class="panel stack library">
        <div class="edge">
          <div class="inline"><h2>选择财务依据</h2><span class="tag">已选 {{selected.length}} 项</span></div>
          <div class="inline">
            <button v-if="relevant.length" class="text" @click="markChoices">勾选相关 {{relevant.length}} 项</button>
            <button v-if="selected.length" class="text" @click="selected=[]">清空勾选</button>
          </div>
        </div>
        <div class="facts">
          <div v-for="c in visible" :key="c.id" :class="['fact',{chosen:selected.includes(c.id)}]">
            <label class="check"><input type="checkbox" :aria-label="c.title" v-model="selected" :value="c.id">
              <span><b>{{c.title}}</b><span class="info">{{c.body}}</span></span>
            </label>
            <details><summary>{{c.period}} · 查看来源</summary>
              <p v-if="c.pub">采用时间 {{c.pub}}</p>
              <a v-if="/^https:\/\/\S+$/i.test(c.source)" :href="c.source" target="_blank" rel="noopener noreferrer">核对原始来源 ↗</a>
              <p v-else>{{c.source}}</p>
            </details>
          </div>
        </div>
        <button v-if="relevant.length&&cards.length>relevant.length" class="text" @click="showAll=!showAll">{{showAll?'收起其他依据':'查看全部 '+cards.length+' 项依据'}}</button>
        <small>按所选交易日收盘时点取数。切换视角会保留已勾选项，只有打勾的资料才会进入预览。</small>
      </section>
      <section class="panel stack docs">
        <div class="edge"><h2>补充资料</h2><span class="muted">已选 {{selections.length}} 份</span></div>
        <label>上传到个人服务器<input type="file" accept=".pdf,.txt,.csv,.xlsx,.md" @change="emit('upload',$event)"></label>
        <details v-for="d in docs" :key="d.id" @toggle="expand(d,$event)">
          <summary>{{d.filename}} · v{{d.version}} · {{whole[d.id]?'全部':(picked[d.id]?.length||0)+' / '+d.count}}</summary>
          <p v-if="d.warning" class="warn">{{d.warning}}</p>
          <template v-if="d.parts">
            <label class="check"><input type="checkbox" v-model="whole[d.id]">选中全文</label>
            <div class="parts">
              <label class="check" v-for="p in d.parts" :key="p.index"><input type="checkbox" :disabled="whole[d.id]" v-model="picked[d.id]" :value="p.index"><span>{{p.label}} · {{p.text}}</span></label>
            </div>
          </template>
        </details>
        <small>请自行检查文件披露时间和选区内容。可直接使用上方财务数据，无需上传文件。</small>
      </section>
      <section class="panel stack send">
        <div class="edge">
          <label>分析方式<select v-model="mode" aria-label="流派分析方式">
            <option value="mock">本地演练 · 免费</option>
            <option v-if="live" value="live">DeepSeek · 手动付费</option>
          </select></label>
          <div class="inline"><small>{{selected.length}} 项财务依据 · {{selections.length}} 份资料</small>
            <button class="primary" :disabled="!ready" @click="prepare">预览研究内容</button>
          </div>
        </div>
        <small>{{!ready?(lensId==='devil'&&!thesis.trim()?'请先填写要反驳的投资理由。':'请选择依据或填写观点。'):mode==='mock'?'根据所选内容匹配关键词和核查问题。未启用外部调用。':'发送前请核对完整内容和预算。'}}<template v-if="!live">可在「设置与任务」接入 DeepSeek。</template></small>
      </section>
    </div>
  </div>
</fieldset>
</template>
<style scoped>
.layout{display:grid;grid-template-columns:225px minmax(0,1fr);gap:18px;align-items:start}
.lenses,.main .panel{padding:20px}
.lenses{position:sticky;top:14px;max-height:calc(100vh - 28px);overflow:auto}
.lenses h2{margin-bottom:12px}
.choices{display:flex;flex-direction:column;gap:4px;margin-bottom:16px}
.choices button{border-color:transparent;justify-content:space-between;text-align:left;white-space:normal;overflow-wrap:anywhere;font-weight:500;padding:9px 12px}
.choices button b{font-weight:500}
.choices button[aria-pressed=true]{background:var(--deep);color:#fff}
.choices button[aria-pressed=true] b{font-weight:650}
.lenses details{padding:10px}
.focus{background:linear-gradient(115deg,#e3f1e7,#fcfffa)}
.focus h2{font-size:22px}
.focus details{padding:0;background:transparent}
.focus pre{margin-top:10px;background:#ffffffb5}
.main .panel{gap:12px}
.facts{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:10px}
.fact{border:1px solid var(--line);border-radius:10px;padding:12px 15px}
.fact.chosen{border-color:#61a28c;background:#f2f9f3}
.fact label{padding:0;cursor:pointer}
.fact label b{color:var(--ink);font-size:14px}
.info{display:block;font-size:13px;margin-top:6px;line-height:1.65}
.fact details{padding:0;background:none;margin:7px 0 0 26px;font-size:12px}
.fact summary{font-weight:400;color:var(--muted)}
.docs input[type=file]{max-width:440px}
.history{max-height:390px;overflow:auto}
.history button{display:grid;grid-template-columns:minmax(0,1.2fr) 1fr 1.25fr auto;gap:10px;width:100%;border:0;border-bottom:1px solid var(--line);white-space:normal;text-align:left;overflow-wrap:anywhere;padding:12px}
.preview pre{max-height:50vh;font-size:13px}
@media(max-width:940px){.layout{grid-template-columns:minmax(0,1fr)}.lenses{position:static;max-height:none}.choices{display:grid;grid-template-columns:repeat(3,minmax(0,1fr))}.choices button{justify-content:center;background:#f3f6f3}}
@media(max-width:680px){.facts{grid-template-columns:minmax(0,1fr)}.lenses,.main .panel{padding:14px}.choices button{font-size:13px;padding:4px}.history button{grid-template-columns:minmax(0,1fr) auto}.actions .inline{gap:7px}.actions select{font-size:13px;padding:7px}}
</style>
