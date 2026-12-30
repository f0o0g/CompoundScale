<script setup lang="ts">
import {computed,onMounted,ref,watch} from 'vue'
import {downloadNote} from './downloadNote'
import {api,errorText} from './api'

const props=defineProps<{busy:boolean;recovery?:boolean}>()
const labels={release_id:'当前发布编号',releases:'发布版本',securities:'当前快照证券',documents:'研究原件',
  forecasts:'单财年预测',valuations:'单财年估值',valuation_plans:'多年度估值方案',review_notes:'复盘备注',screens:'已保存筛选',
  decisions:'私人决策',tracked_valuations:'当前跟踪的估值',pending_reviews:'其中待复核',
  notes:'笔记（含草稿）',watch:'自选股',unread:'未读提醒',transactions:'持仓流水'}
type Summary=Record<keyof typeof labels,number|string>
type Report={original:Summary;restored:Summary;checked_files:number;omitted:number;created_utc:string;backup_utc:string;version:string}
const report=ref<Report>(),reportIssue=ref('')
const fields=Object.keys(labels) as (keyof Summary)[]
const match=computed(()=>fields.every(k=>report.value?.original[k]!=null&&report.value.original[k]===report.value.restored[k]))
function localDate(utc:string){return new Date(utc).toLocaleString('zh-CN',{hour12:false})}
onMounted(async()=>{
  if(props.recovery)try{report.value=await api<Report>('/recovery')}
  catch(e){reportIssue.value=errorText(e)}
})
const opened=ref(false),shell=ref('PowerShell')
const stamp=new Date().toISOString().replace(/\D/g,'').slice(0,14)
const home=ref('.var/instance'),backup=ref('.var/backup-'+stamp),target=ref('.var/restore-'+stamp)
const copied=ref(''),failed=ref('')
const windows=computed(()=>shell.value==='PowerShell')
// Compare path components without reading the host filesystem. The CLI also resolves aliases.
function directoryKey(path:string){
  const name=windows.value?path.toLowerCase().replaceAll('\\','/'):path
  const root=(windows.value?name.match(/^(?:[a-z]:\/|\/\/|\/)/):name.match(/^\//))?.[0]||''
  const parts:string[]=[]
  for(const part of name.slice(root.length).split('/')){
    if(!part||part==='.')continue
    if(part==='..'){
      if(parts.length&&parts.at(-1)!=='..')parts.pop()
      else if(!root)parts.push(part)
    }else parts.push(part)
  }
  return root+parts.join('/')
}
const issue=computed(()=>{
  const paths=[home.value,backup.value,target.value]
  if(paths.some(p=>!p.trim()))return '请填好三个目录。已有备份时，请在“备份目录”填写该备份所在目录。'
  if(paths.some(p=>p!==p.trim()||/^[-'~]|'$|["\p{Cc}\p{Cf}\u2028\u2029]/u.test(p)||
    (windows.value&&/[\u2018-\u201f]/.test(p))))
    return '请直接填写路径，去掉首尾空格和外层引号。请勿使用控制字符、弯引号或以 - 和 ~ 开头的路径。'
  if(windows.value&&paths.some(p=>/^[a-z]:(?![\\/])/i.test(p)))
    return '盘符后请使用完整路径，例如 D:\\备份\\本次备份。'
  const names=paths.map(directoryKey)
  if(names.some(n=>!n||n==='..'||n.endsWith('/..')||n.endsWith('/')))
    return '请指定具体子目录，不要直接使用项目根目录、上级目录或磁盘根目录。'
  const labels=['实例目录','备份目录','试恢复目录']
  for(const [i,name] of names.entries()){
    const j=names.findIndex((other,k)=>k!==i&&(other===name||other.startsWith(name+'/')))
    if(j!==-1)return labels[i]+'与'+labels[j]+'不能相同或互相嵌套。请改用彼此独立的目录。'
  }
  return ''
})
// Quote each path as a literal argument for the selected shell, never as executable text.
function quote(path:string){
  return "'"+path.replaceAll("'",windows.value?"''":"'\\''")+"'"
}
const steps=computed(()=>{
  if(issue.value)return []
  const run=(windows.value?'python':'python3')+' -X utf8 -m collector.backup '
  const createArgs=' --home '+quote(home.value)+' --output '+quote(backup.value)
  const from=' --backup '+quote(backup.value)
  return [
    {name:'预检',hint:'可在服务运行时查看目录、预计大小与剩余空间。',cmd:run+'plan'+createArgs},
    {name:'创建备份',hint:'等采集和写入结束，停止服务后执行。关闭网页不会停止服务。',cmd:run+'create'+createArgs},
    {name:'校验备份',hint:'如有缺件或校验失败，请停止恢复并核对备份。',cmd:run+'verify'+from},
    {name:'隔离试恢复',hint:'恢复到独立的新目录，保留原实例。核对发布版本、研究依据、决策、估值跟踪、提醒和持仓。',cmd:run+'restore'+from+' --target '+quote(target.value)}
  ]
})
const guide=computed(()=>'在实例所在电脑上，用 '+shell.value+' 进入项目根目录，逐条执行。任一步失败请先排查。已有备份可从第 3 步开始。')
const privacy='仅适用文件模式，不支持 PostgreSQL。备份可能包含登录密钥和私人资料，请限制访问。实例外的原件需按授权另行保存。'
const launch='试恢复成功后，在独立终端将 CS_HOME 设为试恢复目录，CS_AUTO_REFRESH 设为 0，CS_PORT 设为未占用的端口。不要设置 CS_BATCH、CS_DATABASE_URL 或外部 API 凭据。启动对应版本的服务，登录后先确认“隔离恢复”标识。'
const review='打开试恢复目录中的 .restore-offline.json，对照 original 和 restored 的记录，检查 omitted 中未打包的原件。请保留此文件以维持隔离。'
watch([shell,home,backup,target],()=>{copied.value='';failed.value=''})
async function copy(cmd:string){
  copied.value='';failed.value=''
  try{await navigator.clipboard.writeText(cmd);copied.value=cmd}
  catch{failed.value=cmd}
}
function save(){
  downloadNote('CompoundScale-备份操作单-'+stamp+'.txt',[
    'CompoundScale V1.7 · 本地备份与恢复操作单',guide.value,privacy,
    ...steps.value.flatMap((step,i)=>['',(i+1)+'. '+step.name+'　'+step.hint,step.cmd]),
    '',launch,review
  ])
}
</script>

<template>
  <section class="panel stack backup" aria-label="本地备份与恢复">
    <div class="edge">
      <div class="inline"><h2>本地备份与恢复</h2><span class="tag">文件模式 · 操作指引</span></div>
      <button :aria-expanded="opened" aria-controls="backup-guide" @click="opened=!opened">
        {{opened?'收起指引':'展开指引'}}<Ico name="down"/>
      </button>
    </div>
    <div v-if="report" class="stack">
      <div class="edge">
        <strong>恢复时对账 · {{report.checked_files.toLocaleString('zh-CN')}} 个文件已校验</strong>
        <span :class="match?'tag':'notice'">{{match?'各项一致':'发现差异，请核对备份'}}</span>
      </div>
      <p class="muted">V{{report.version}}　备份于 {{localDate(report.backup_utc)}}　恢复于 {{localDate(report.created_utc)}}（本机时间）。以下数值不随之后的操作变化。</p>
      <div class="table-wrap">
        <table aria-label="恢复时记录对照">
          <thead><tr><th>核对项目</th><th>备份时</th><th>恢复时</th></tr></thead>
          <tbody><tr v-for="k in fields" :key="k" :class="{warn:report.original[k]!==report.restored[k]}">
            <td>{{labels[k]}}</td><td>{{report.original[k]}}</td><td>{{report.restored[k]}}</td>
          </tr></tbody>
        </table>
      </div>
      <p v-if="report.omitted" class="notice">有 {{report.omitted}} 项批次引用未完整打包。行情快照可回看，原件须另行核对。</p>
      <small class="muted">{{ review }}</small>
    </div>
    <p v-else-if="reportIssue" class="notice" role="alert">恢复对账读取失败。{{reportIssue}}　{{review}}</p>
    <div v-show="opened" id="backup-guide" class="stack">
      <p>本页只生成命令，不会读取目录或执行备份。{{guide}}</p>
      <div class="paths">
        <label>终端<select v-model="shell"><option value="PowerShell">Windows PowerShell</option><option value="Bash">Linux Bash</option></select></label>
        <label>实例目录（CS_HOME）<input v-model="home" autocomplete="off" spellcheck="false"></label>
        <label>备份目录<input v-model="backup" autocomplete="off" spellcheck="false"></label>
        <label>试恢复目录<input v-model="target" autocomplete="off" spellcheck="false"></label>
      </div>
      <p class="muted">默认路径仅为示例。请填写实际目录，不加引号。创建备份和试恢复各用一个新目录，三个目录不能互相嵌套。</p>
      <p v-if="issue" class="notice" role="alert">{{issue}}</p>
      <template v-else>
        <div class="edge proof">
          <div><strong>停服前保存操作单</strong><p class="muted">文本文件包含目录和命令，方便停服后查看。</p></div>
          <button @click="save">保存操作单 .txt</button>
        </div>
        <p v-if="busy" class="notice" role="status">行情任务正在运行，请等待任务结束后再停服备份。</p>
        <div v-for="(step,i) in steps" :key="step.name" class="step">
          <div>
            <div class="inline"><strong>{{i+1}}. {{step.name}}</strong><span class="muted">{{step.hint}}</span></div>
            <code>{{step.cmd}}</code>
            <small v-if="failed===step.cmd" role="alert" class="warn">无法访问剪贴板，请手动选择上面的命令复制。</small>
          </div>
          <button class="text" :aria-label="'复制'+step.name+'命令'" @click="copy(step.cmd)">
            <span role="status">{{copied===step.cmd?'已复制':'复制命令'}}</span>
          </button>
        </div>
      </template>
      <p class="muted">{{launch}}</p>
      <p class="notice">{{privacy}}</p>
    </div>
  </section>
</template>

<style scoped>
.backup{margin-bottom:17px}
.backup .stack{gap:13px}
.backup th:first-child,.backup td:first-child{text-align:left}
.backup td,.backup th{padding:6px 12px}
.backup td:not(:first-child){white-space:normal;overflow-wrap:anywhere}
.backup table{table-layout:fixed}
button[aria-expanded=true] .ico{transform:rotate(180deg)}
.paths{display:grid;grid-template-columns:auto repeat(3,minmax(0,1fr));gap:12px}
.step{display:flex;align-items:center;justify-content:space-between;gap:12px;border-bottom:1px solid var(--line);padding-bottom:12px}
.step code{display:block;font:13px/1.6 Consolas,monospace;white-space:pre-wrap;overflow-wrap:anywhere;user-select:all;margin-top:5px}
.step button{flex:none}
@media(max-width:920px){.paths{grid-template-columns:repeat(2,minmax(0,1fr))}}
@media(max-width:560px){
  .paths{grid-template-columns:100%}
  .step{flex-direction:column;align-items:stretch;gap:4px}
  .step .inline{gap:3px}
  .step button{align-self:flex-end}
}
</style>
