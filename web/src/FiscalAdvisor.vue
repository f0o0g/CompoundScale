<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,type Session,type Budget} from './api'
import {requestId,snapshot,type Context,type Inputs,type Checklist,type Analysis} from './fiscal'

interface Preview{fingerprint:string;mode:string;purpose:string;prompt:string;estimate:number;remaining:number;model:string;snapshot_id:string}
const props=defineProps<{context:Context;session:Session;base:Inputs;readonly:boolean;ai?:Analysis;active:boolean}>()
const emit=defineEmits<{use:[run:Analysis,fill:boolean];busy:[value:boolean]}>()
const mode=ref('mock'),purpose=ref('analysis'),ids=ref<string[]>([])
const preview=ref<Preview>(),agreed=ref(false),runs=ref<Analysis[]>([]),checklist=ref<Checklist[]>([]),error=ref('')
const selected=ref<Analysis>(),budget=ref<Budget>(),excluded=ref<string[]>([])
const query=computed(()=>({...snapshot(props.context),method:props.base.method,industry_mode:props.base.mode}))
const options=computed(()=>({...query.value,mode:mode.value,purpose:purpose.value,card_ids:ids.value,
  ...(purpose.value==='plan'?{excluded:excluded.value}:{})}))
function reset(){preview.value=undefined;agreed.value=false}
watch([options,()=>props.session.deepseek_enabled,()=>props.active],reset,{deep:true,flush:'sync'})
watch(()=>props.session.deepseek_enabled,enabled=>{if(!enabled)mode.value='mock'})
const post=<T,>(name:string,extra={})=>api<T>('/fiscal/ai-'+name,'POST',{...query.value,...extra})
let busy=false
async function act(fn:()=>Promise<void>){
  if(busy)return
  busy=true;emit('busy',true);error.value=''
  try{await fn()}catch(e){error.value=errorText(e)}finally{busy=false;emit('busy',false)}
}
function load(e:Event){
  if(!(e.target as HTMLDetailsElement).open||props.readonly)return
  void act(async()=>{
    const [items,history,b]=await Promise.all([post<{items:Checklist[]}>('checklist'),post<{runs:Analysis[]}>('history'),api<Budget>('/budget')])
    checklist.value=items.items;runs.value=history.runs;budget.value=b
    if(!b.live_available)mode.value='mock'
  })
}
function prepare(){
  reset()
  void act(async()=>{
    const before=JSON.stringify(options.value),p=await post<Preview>('preview',options.value)
    if(before!==JSON.stringify(options.value)||!props.active)return
    if(p.snapshot_id!==props.context.snapshot_id||p.mode!==mode.value||p.purpose!==purpose.value)
      throw new Error('请求条件或资料快照不一致，请重新预览。')
    preview.value=p
  })
}
function cancel(){
  const fingerprint=preview.value?.fingerprint
  reset()
  if(fingerprint)void act(async()=>{await post('cancel',{fingerprint})})
}
function send(){
  const p=preview.value
  if(!p||!agreed.value||p.estimate>p.remaining||!props.active)return
  reset()
  void act(async()=>{
    const result=await post<Analysis>('send',{...options.value,confirmed:true,fingerprint:p.fingerprint,request_id:requestId()})
    if(result.snapshot_id!==p.snapshot_id||result.mode!==p.mode||result.purpose!==p.purpose)
      throw new Error('返回的建议与预览或资料版本不符。')
    runs.value.unshift(result);selected.value=result
  })
}
const run=computed(()=>selected.value||props.ai)
</script>
<template>
  <details class="panel" @toggle="load">
    <summary>{{readonly?'回看原研究建议':'资料清单与 AI 建议（可跳过）'}}{{ai?' · '+(ai.mode==='mock'?'模拟演练':ai.model):''}}</summary>
    <div class="stack">
      <template v-if="!readonly">
        <p class="muted">固定清单只核对本地资料。检索建议和分析需分别预览、确认。建议中的网址和指令不会自动执行。</p>
        <details v-if="checklist.length">
          <summary>本地资料清单 · {{checklist.length}} 项</summary>
          <div v-for="item in checklist" :key="item.field" class="edge item">
            <div><b>{{item.field}}</b>　{{item.known.length?'已有 '+item.known.length+' 条':'待补充'}}<p>{{item.period}} · {{item.source}}</p></div>
            <label v-if="purpose==='plan'" class="check"><input type="checkbox" v-model="excluded" :value="item.field">本次略过</label>
          </div>
        </details>
        <div class="cols">
          <label>本次请求<select v-model="purpose"><option value="plan">列出检索建议</option><option value="analysis">分析情景与合理 PE</option></select></label>
          <label>调用方式<select v-model="mode"><option value="mock">本地模拟 · 仅用于演练</option><option v-if="session.deepseek_enabled&&budget?.live_available" value="live">DeepSeek · 真实计费</option></select></label>
        </div>
        <div>
          <p>只选本次允许引用的证据。模型按基准情景的计算路径提出建议。</p>
          <div class="parts">
            <label v-for="card in context.cards.filter(c=>!['missing','na'].includes(c.status))" :key="card.id" class="check">
              <input type="checkbox" v-model="ids" :value="card.id"><span>{{card.title}} · {{card.body}}</span>
            </label>
          </div>
        </div>
        <button @click="prepare">预览内容和费用</button>
        <div v-if="preview" class="proof">
          <pre>{{preview.prompt}}</pre>
          <p>{{preview.model}} · 本次预计 ¥ {{num(preview.estimate,4)}}　剩余 ¥ {{num(preview.remaining,4)}}</p>
          <p v-if="preview.estimate>preview.remaining" class="warn">月预算不足，无法发送。</p>
          <label class="check"><input type="checkbox" v-model="agreed">{{mode==='mock'?'确认仅做本地模拟':'同意仅将以上内容发送给 DeepSeek 并产生本次费用'}}</label>
          <div class="inline"><button @click="cancel">取消预览</button>
            <button class="primary" :disabled="!agreed||preview.estimate>preview.remaining" @click="send">{{mode==='mock'?'确认模拟':'确认发送并计费'}}</button></div>
        </div>
        <p v-if="error" role="alert" class="notice">{{error}}</p>
        <label v-if="runs.length">本快照的原稿（本地读取）
          <select :value="run?.id||''" @change="selected=runs.find(r=>r.id===($event.target as HTMLSelectElement).value)">
            <option value="" disabled>选择一份原稿</option>
            <option v-for="r in runs" :key="r.id" :value="r.id">{{r.saved_at}} · {{r.purpose==='plan'?'检索':'分析'}} · {{r.mode==='mock'?'模拟':r.model}}</option>
          </select>
        </label>
      </template>
      <section v-if="run" class="stack">
        <div class="edge"><b>{{run.mode==='mock'?'模拟演练 · 不能保存为正式预测':run.model}} · Skill {{run.skill_version}}</b><small>费用 ¥ {{num(run.charged,4)}} · {{run.saved_at}}</small></div>
        <pre>{{run.analysis}}</pre>
        <p v-if="!run.valid" class="warn">原稿有待核项。仅逐项核实通过的建议可供采纳。</p>
        <p v-for="err in run.errors" :key="err" class="warn">{{err}}</p>
        <p v-for="i in run.items" :key="i.field">{{i.field}} · {{i.source}} · {{i.period}}　{{i.reason}}</p>
        <details v-if="run.suggestions?.length">
          <summary>逐字段建议与待核项</summary>
          <div v-for="item in run.suggestions" :key="item.scenario+item.field" class="item">
            <b>{{item.scenario}} · {{item.field}}　{{item.value??'缺失'}} {{item.unit}}</b>　{{item.reason}}
            <p v-if="item.status!=='valid'" class="warn">待核 · {{item.errors.join('，')}}</p>
            <p v-for="ref in item.refs" :key="ref.id">{{ref.id}}　{{ref.quote}}</p>
          </div>
        </details>
        <div class="inline" v-if="!readonly&&run.purpose==='analysis'">
          <button @click="emit('use',run,false)">逐项混合审查</button>
          <button @click="emit('use',run,true)">AI 预填空白项</button>
          <small>仅可采纳与路径匹配且已验证的建议。已锁定、已拒绝和手填项保持原样。</small>
        </div>
      </section>
    </div>
  </details>
</template>
<style scoped>
summary{margin-bottom:4px}
summary+.stack{margin-top:16px}
.item{padding-block:8px;border-bottom:1px solid var(--line)}
@media(max-width:550px){.cols{grid-template-columns:1fr}}
</style>
