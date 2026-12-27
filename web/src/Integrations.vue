<script setup lang="ts">
import {onMounted,reactive,ref} from 'vue'
import {api,errorText} from './api'

const providers=[
  {id:'tushare',name:'Tushare Pro',label:'Tushare Pro Token',env:'CS_TUSHARE_TOKEN'},
  {id:'deepseek',name:'DeepSeek',label:'DeepSeek API Key',env:'CS_DEEPSEEK_KEY'}
] as const
type Provider=typeof providers[number]['id']
type Action='save'|'clear'|'test'
type Result={ok:boolean;message:string}
type Credential={configured:boolean;source:'environment'|'file'|'none'}
interface Integrations {
  deepseek:Credential&{model:string}
  tushare:Credential&{enabled:boolean}
  test?:Result
}
const emit=defineEmits<{deepseek:[configured:boolean]}>()
const config=ref<Integrations>(),loadError=ref('')
const keys=reactive({tushare:'',deepseek:''}),enabled=ref(false)
const results=reactive<Partial<Record<Provider,Result>>>({})
const busy=ref<{id:Provider;action:Action}>()
function accept(response:Integrations,syncToggle:boolean){
  config.value=response
  if(syncToggle)enabled.value=response.tushare.enabled
  emit('deepseek',response.deepseek.configured)
}
async function load(){
  loadError.value=''
  try{accept(await api<Integrations>('/integrations'),true)}
  catch(e){loadError.value=errorText(e)}
}
onMounted(load)
function changed(id:Provider){
  return !!keys[id].trim()||(id==='tushare'&&config.value?.tushare.configured&&enabled.value!==config.value.tushare.enabled)
}
async function apply(id:Provider,action:Action){
  if(!config.value||busy.value)return
  const account=config.value[id]
  if(action==='save'?!changed(id):!account.configured)return
  if(action==='clear'&&(account.source!=='file'||!window.confirm(id==='deepseek'
    ?'清除后仅可在本地演练，已保存的研究不受影响。确认清除 DeepSeek 密钥？'
    :'清除后将关闭个股手动查询，免费行情采集不受影响。确认清除 Tushare Pro 密钥？')))return
  const key=action==='save'&&account.source!=='environment'?keys[id].trim():''
  keys[id]=''
  delete results[id]
  busy.value={id,action}
  try{
    const response=await api<Integrations>('/integrations','POST',{
      provider:id,action,...(key?{key}:{}),...(action==='save'&&id==='tushare'?{enabled:enabled.value}:{})
    })
    accept(response,id==='tushare'&&action!=='test')
    if(action==='test')results[id]=response.test??{ok:false,message:'未收到连接测试结果。'}
    else results[id]={ok:true,message:action==='clear'?'已清除服务器保存的密钥。'
      :id==='deepseek'?'已保存。可在研究工作台预览资料与预计费用，确认后再调用。'
      :response.tushare.enabled?'已保存。可在研究工作台的「个股统计」中手动查询。':'已保存，手动查询已关闭。'}
  }catch(e){results[id]={ok:false,message:errorText(e)}}
  finally{busy.value=undefined}
}
</script>

<template>
  <section class="panel stack integrations" aria-label="API 接入">
    <div class="edge">
      <h2>API 接入</h2>
      <small><Ico name="lock"/> 密钥仅保存在服务器，保存后不会回显。测试连接不发送个人资料。</small>
    </div>
    <div v-if="loadError" class="notice edge" role="alert">{{loadError}}<button @click="load">重新读取接入状态</button></div>
    <p v-else-if="!config" class="muted" role="status">正在读取接入状态…</p>
    <div v-else class="providers">
      <fieldset v-for="p in providers" :key="p.id" :aria-label="p.name" class="stack" :disabled="!!busy">
        <div class="edge">
          <strong>{{p.name}} <small v-if="p.id==='deepseek'">{{config.deepseek.model}}</small></strong>
          <span class="tag" :class="{off:!config[p.id].configured}">{{!config[p.id].configured?'未配置'
            :p.id==='tushare'&&!config.tushare.enabled?'已配置 · 查询关闭':'已配置'}}</span>
        </div>
        <p v-if="p.id==='deepseek'" class="muted">用于流派研究和 Skill 分析。测试只获取模型列表。正式分析需要逐次确认，并受月度预算限制。</p>
        <p v-else class="muted">按需查询行情和财报，测试也需对应的数据权限。每日自动采集继续使用免费来源。</p>
        <p v-if="config[p.id].source==='environment'" class="proof">密钥由服务器环境变量 {{p.env}} 提供，请在服务器上更改。</p>
        <label v-else>{{p.label}}
          <input type="password" v-model="keys[p.id]" autocomplete="off" spellcheck="false"
            :placeholder="config[p.id].configured?'留空保留当前密钥，输入新值可替换':'输入 '+p.label"
            @input="delete results[p.id]" @keydown.enter.prevent="apply(p.id,'save')">
        </label>
        <label v-if="p.id==='tushare'" class="check">
          <input type="checkbox" v-model="enabled" @change="delete results[p.id]">
          允许在「个股统计」中手动查询 Tushare Pro
        </label>
        <div v-else class="hint"><small>默认使用本地演练。下方可设置 DeepSeek 月度预算。</small></div>
        <div class="inline">
          <button v-if="config[p.id].source!=='environment'||p.id==='tushare'" class="primary" :disabled="!changed(p.id)"
            :aria-label="'保存 '+p.name+' 设置'" @click="apply(p.id,'save')">{{busy?.id===p.id&&busy.action==='save'?'保存中…':'保存设置'}}</button>
          <button :disabled="!config[p.id].configured||!!keys[p.id]" :aria-label="'测试 '+p.name+' 连接'" @click="apply(p.id,'test')">
            {{busy?.id===p.id&&busy.action==='test'?'测试中…':'测试连接'}}
          </button>
          <button v-if="config[p.id].source==='file'" class="text warn" :aria-label="'清除 '+p.name+' 密钥'" @click="apply(p.id,'clear')">清除密钥</button>
        </div>
        <p v-if="results[p.id]" :class="results[p.id]?.ok?'proof':'notice'" role="status">{{results[p.id]?.message}}</p>
      </fieldset>
    </div>
  </section>
</template>
<style scoped>
.integrations{margin-bottom:17px}
.providers{display:grid;grid-template-columns:1fr 1fr;gap:22px;border-top:1px solid var(--line);padding-top:17px}
fieldset.stack{gap:12px}
fieldset+fieldset{border-left:1px solid var(--line);padding-left:22px}
.off{background:#f0f3f0;color:var(--muted)}
.check,.hint{padding:0;min-height:21px}
.warn{color:var(--warn)}
strong{font-size:16px;overflow-wrap:anywhere}
strong small{margin-left:6px}
@media(max-width:765px){
 .providers{grid-template-columns:100%;gap:17px}
 fieldset+fieldset{border:0;border-top:1px solid var(--line);padding:17px 0 0}
}
</style>
