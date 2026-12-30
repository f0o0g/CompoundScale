<script setup lang="ts">
import {computed,defineAsyncComponent,ref,onMounted,onUnmounted,nextTick} from 'vue'
import {api,params,errorText,type Session,type Screen,type ScreenSummary,type Job,type View,type Basis,type Key} from './api'
import {jobAlert,jobLabel} from './daily'
import Screener from './Screener.vue'
import DetailView from './DetailView.vue'
import ValuationCenter from './ValuationCenter.vue'
import Research from './Research.vue'
import type {IndustryAnchor} from './industry'
import type {FiscalLink} from './fiscal'
import HistoryCoverage from './HistoryCoverage.vue'
import Notes from './Notes.vue'
import Portfolio from './Portfolio.vue'
import type {Plan} from './forecast'

const Settings=defineAsyncComponent(()=>import('./Settings.vue'))
const tabs = [{key:'screen',name:'股票筛选'},{key:'chart',name:'估值中心'},{key:'book',name:'研究工作台'},{key:'portfolio',name:'我的组合'},{key:'notes',name:'笔记'},{key:'gear',name:'设置与任务'}]
const valuation=ref<{code:string;date:string;anchor?:IndustryAnchor;release?:string;fiscal?:FiscalLink}>()
const portfolio=ref<InstanceType<typeof Portfolio>>()
const detailSource=ref<{date:string;release:string;basis:Basis;metric?:Key}>()
const toast=ref(''),addedCode=ref('')
let toastTimer:number|undefined
function notify(message:string,symbol=''){
  window.clearTimeout(toastTimer)
  toast.value=message;addedCode.value=symbol
  toastTimer=window.setTimeout(()=>toast.value='',5200)
}
const center=ref<InstanceType<typeof ValuationCenter>>()
const detailPanel=ref<InstanceType<typeof DetailView>>()
const managing=ref(false),unsaved=ref(false)
function leaveEditor(){return !unsaved.value||window.confirm('笔记有未保存的修改。确定放弃并离开吗？')}
const session=ref<Session>(),tab=ref('screen'),username=ref('owner'),password=ref(''),authError=ref(''),checking=ref(true),signing=ref(false)
const data=ref<Screen>(),date=ref(''),basis=ref<Basis>('rolling'),view=ref<View>('a'),universe=ref('all'),code=ref('')
const busy=ref(false),error=ref(''),job=ref<Job>({status:'idle'}),refreshing=ref(false)
const research=ref<{code:string;date:string;release:string;seq:number;stats:boolean;tracking?:boolean;valuation_id?:string}>({code:'',date:'',release:'',seq:0,stats:false})
const revision=ref(0)
const jobError=ref(''),updateNotice=computed(()=>jobAlert(job.value))
const newRelease=computed(()=>!!data.value&&!!job.value.current_release_id&&data.value.release_id!==job.value.current_release_id)
const openedResearch=ref(false)
const openedCoverage=ref(false)
const researchPanel=ref<InstanceType<typeof Research>>()
let request=0,scrollPosition=0,poll:number|undefined
let jobSerial=0,submitting=false,manualJob=false
type ScreenQuery=Pick<ScreenSummary,'date'|'basis'|'view'|'universe'|'release_id'>
let failedQuery:ScreenQuery|undefined
function clear(){
  toast.value='';detailSource.value=undefined;window.clearTimeout(toastTimer)
  managing.value=false;unsaved.value=false
  openedResearch.value=false
  openedCoverage.value=false
  valuation.value=undefined
  ++request;++jobSerial;submitting=false;manualJob=false;failedQuery=undefined;jobError.value=''
  window.clearTimeout(poll)
  session.value=undefined;code.value='';tab.value='screen';date.value='';basis.value='rolling';view.value='a';universe.value='all'
  error.value='';password.value='';data.value=undefined;job.value={status:'idle'};refreshing.value=false
  research.value={code:'',date:'',release:'',seq:0,stats:false}
}
function expired(){clear();authError.value='登录已过期，请重新登录。'}
async function auth(login=false){
  if(signing.value)return
  signing.value=true;authError.value=''
  try{
    session.value = await (login ? api<Session>('/session','POST',{username:username.value,password:password.value}):api<Session>('/session'))
    password.value='';void load();void checkJob()
  }catch(e){if(login)authError.value=errorText(e)}
  finally{checking.value=false;signing.value=false}
}
async function logout(){
  if(!leaveEditor()||center.value?.canLeave()===false||researchPanel.value?.canLeave()===false||portfolio.value?.canLeave()===false)return
  try{await api('/session','DELETE');clear()}catch(e){error.value=errorText(e)}
}
function applyScreen(query:ScreenQuery,result:Screen){
  if((query.release_id&&result.release_id!==query.release_id)||(query.date&&result.date!==query.date))
    throw new Error('行情版本或日期不匹配，已保留当前筛选。')
  date.value=query.date;basis.value=query.basis;view.value=query.view;universe.value=query.universe
  data.value=result;failedQuery=undefined;error.value=''
}
async function load(change:Partial<ScreenQuery>={}){
  if(!session.value)return
  const id=++request
  const day=change.date??date.value
  const query={date:day,basis:basis.value,view:view.value,universe:universe.value,
    release_id:day?data.value?.release_id||'':'',...change}
  error.value='';busy.value=true
  try{
    const result=await api<Screen>('/screens?'+params(query))
    if(id!==request)return
    applyScreen(query,result)
    if(!query.release_id&&newRelease.value)void checkJob()
  }catch(e){
    // Keep the confirmed controls and filters mounted. Retry the exact lookup,
    // even when another release has been published since the failure.
    if(id===request){failedQuery=query;error.value=errorText(e)}
  }
  finally{if(id===request)busy.value=false}
}
async function replayScreen(saved:ScreenSummary){
  if(!session.value||busy.value||code.value)throw new Error('当前筛选页已切换，请重新打开记录。')
  const id=++request
  busy.value=true
  try{
    const query=params({date:saved.date,basis:saved.basis,view:saved.view,universe:saved.universe,release_id:saved.release_id})
    const result=await api<Screen>('/screens?'+query)
    if(id!==request||code.value)throw new Error('当前筛选页已切换，请重新打开记录。')
    applyScreen(saved,result)
    await nextTick()
  }finally{if(id===request)busy.value=false}
}
function loadNewest(){void load({date:''})}
async function checkJob(action:'status'|'refresh'|'retry'='status',jobId=''){
  if(!session.value||submitting||(session.value.recovery&&action!=='status'))return
  const serial=++jobSerial
  window.clearTimeout(poll)
  submitting=action!=='status'
  if(submitting){refreshing.value=true;manualJob=true}
  try{
    if(submitting){
      await api<Job>(action==='retry'?'/jobs/'+encodeURIComponent(jobId)+'/retry':'/refreshes','POST',{})
      if(serial!==jobSerial)return
    }
    const next=await api<Job>('/jobs/latest')
    if(serial!==jobSerial)return
    jobError.value='';job.value=next
    refreshing.value=next.status==='running'
    if(!refreshing.value&&manualJob){
      manualJob=false
      if(next.status==='success'){
        if(!date.value&&!code.value&&!busy.value&&(newRelease.value||!next.current_release_id))void load()
        notify(jobLabel(next))
      }
    }
  }catch(e){
    if(serial===jobSerial){
      jobError.value=errorText(e);refreshing.value=false;manualJob=false
    }
  }finally{
    if(serial===jobSerial){
      submitting=false
      const interval=refreshing.value?1800:jobError.value||job.value.status==='waiting'?15000:60000
      poll=window.setTimeout(onVisible,interval)
    }
  }
}
function onVisible(){if(!document.hidden&&session.value)void checkJob()}
function historyPublished(){
  if(!date.value&&!code.value&&!busy.value)void load()
  void checkJob()
}
function openDetail(value:string){detailSource.value=undefined;scrollPosition=window.scrollY;code.value=value;window.scrollTo(0,0)}
function portfolioDetail(symbol:string,day:string,release:string,basis:Basis,metric?:Key){
  detailSource.value={date:day,release,basis,metric}
  code.value=symbol;revision.value++
  void go('screen')
}
function portfolioValue(symbol:string,day:string,release:string){
  if(center.value){
    if(!center.value.selectCompany(symbol,day,release))return
  }else valuation.value={code:symbol,date:day,release}
  void go('chart')
}
async function portfolioPage(page:'alerts'|'watch',symbol='',plan?:Plan){
  if(!portfolio.value?.select(page,symbol,plan))return
  toast.value=''
  await go('portfolio')
}
async function go(next:string,admin=false){
  if(!leaveEditor())return
  const fromDetail=tab.value==='screen'&&!!code.value
  if(next==='chart'&&(fromDetail||!valuation.value)){
    const target=fromDetail?detailPanel.value?.context:{
      code:data.value?.rows[0]?.code||'',date:data.value?.date||date.value,release:data.value?.release_id}
    if(!target)return
    if(center.value){
      if(!center.value.selectCompany(target.code,target.date,target.release))return
    }else valuation.value=target
  }
  unsaved.value=false
  managing.value=next==='gear'&&admin&&!!session.value?.can_manage_notes
  if(next==='book')openedResearch.value=true
  if(next==='gear'){openedCoverage.value=true;void checkJob()}
  if(code.value&&next==='screen'&&tab.value==='screen'){
    code.value=''
    if(detailSource.value){detailSource.value=undefined;tab.value='portfolio';window.scrollTo(0,0);return}
    await nextTick();window.scrollTo(0,scrollPosition)
  }
  else window.scrollTo(0,0)
  tab.value=next
}
function startResearch(stats=false){
  const context=detailPanel.value?.context
  if(!context)return
  research.value={...context,seq:research.value.seq+1,stats}
  void go('book')
}
function openTracking(symbol:string,day:string,release:string,valuation_id:string){
  research.value={code:symbol,date:day,release,seq:research.value.seq+1,stats:false,tracking:true,valuation_id}
  void go('book')
}
function valuePrediction(anchor:IndustryAnchor){
  if(center.value){
    if(!center.value.selectCompany(anchor.code,anchor.date,anchor.release,undefined,anchor))return
  }else valuation.value={code:anchor.code,date:anchor.date,anchor}
  void go('chart')
}
function valueFiscal(link:FiscalLink){
  if(center.value){
    if(!center.value.openFiscal(link))return
  }else valuation.value={code:link.code,date:link.date,release:link.release_id,fiscal:link}
  void go('chart')
}
onMounted(()=>{
  window.addEventListener('expired',expired)
  document.addEventListener('visibilitychange',onVisible)
  window.addEventListener('focus',onVisible)
  void auth()
})
onUnmounted(()=>{
  ++jobSerial
  window.removeEventListener('expired',expired)
  document.removeEventListener('visibilitychange',onVisible)
  window.removeEventListener('focus',onVisible)
  window.clearTimeout(poll);window.clearTimeout(toastTimer)
})
</script>
<template>
  <div v-if="checking" class="empty" role="status">正在验证登录状态…</div>
  <main v-else-if="!session" class="login">
    <section class="welcome">
      <div class="brand"><img src="/mark.svg" alt="">CompoundScale</div>
      <div><span class="eyebrow">INVESTMENT RESEARCH　 /　 V1.7</span>
        <h1>从每一笔数据，<br>看清企业价值。</h1><p>沪市 A 股 · 历史估值与基本面研究</p>
      </div>
      <svg viewBox="0 0 600 190" aria-hidden="true" class="terrain">
        <path v-for="n in 16" :key="n" :d="'M-10 '+(80+n*9)+'Q100 '+(-40+n*15)+' 230 '+(112+n*4)+'T460 '+(70+n*12)+'T650 '+(75+n*9)" fill="none" stroke="#bde0b4" stroke-width="1.3"/>
      </svg>
    </section>
    <section class="signin">
      <form @submit.prevent="auth(true)" class="stack">
        <div><span class="eyebrow">个人工作区</span><h2>登录投研工作台</h2></div>
        <label>账号<input required v-model.trim="username" autocomplete="username" placeholder="请输入账号"></label>
        <label>密码<input required type="password" v-model="password" autocomplete="current-password" placeholder="请输入密码"></label>
        <p v-if="authError" role="alert" class="notice">{{authError}}</p>
        <button class="primary" :disabled="signing">{{signing?'正在登录…':'登录'}} <Ico name="arrow"/></button>
        <small><Ico name="lock"/> 仅限本人访问 · 本地资料按需授权发送</small>
      </form>
    </section>
  </main>
  <template v-else>
    <header class="top"><div class="shell">
      <div class="brand"><img src="/mark.svg" alt="">CompoundScale</div>
      <nav aria-label="主导航"><button v-for="t in tabs" :key="t.key" @click="go(t.key)" :disabled="t.key==='chart'&&tab==='screen'&&!!code&&!detailPanel?.context" :aria-current="tab===t.key?'page':undefined"><Ico :name="t.key"/>{{t.name}}</button></nav>
      <div class="profile"><span v-if="session.demo||session.mode==='demo'" class="demo">合成数据</span><span class="user">{{session.username}}</span>
        <button class="bell" @click="portfolioPage('alerts')" title="查看网页提醒" :aria-label="'提醒中心，'+(portfolio?.unread||0)+' 条未读'"><Ico name="bell"/><b v-if="portfolio?.unread">{{Math.min(99,portfolio.unread)}}</b></button>
        <button @click="logout" title="退出登录" aria-label="退出登录"><Ico name="exit"/></button></div>
    </div></header>
    <main class="shell workspace">
      <div v-if="session.recovery" class="notice inline" role="status">
        <strong><Ico name="lock"/> 隔离恢复</strong><span>自动更新和外部请求已停用。当前查看的是恢复副本。</span>
      </div>
      <div class="toast" v-if="toast" role="status">{{toast}}
        <button v-if="addedCode" @click="portfolioPage('watch',addedCode)">设置提醒</button>
        <button aria-label="关闭提示" @click="toast=''"><Ico name="close"/></button>
      </div>
      <div class="notice" role="alert" v-if="error"><span>{{error}}{{data?' 仍显示上次成功的筛选结果。':''}}</span><button :disabled="busy" @click="load(failedQuery)">重试</button></div>
      <div class="notice edge" role="alert" v-if="jobError"><span>行情任务 · {{jobError}}</span><button @click="checkJob()">重新检查</button></div>
      <div v-show="tab==='screen' && !code">
        <div class="titlebar">
          <div><h1>股票筛选</h1><p class="muted">{{session.demo?'沪市 A 股 · 合成数据，仅用于验证':data?.universe_kind==='sse_a'?'沪市 A 股 · 主板与科创板':'沪市 A 股 · 已采集样本'}}　/　按交易日收盘时点筛选</p></div>
          <div class="inline">
            <small v-if="data">{{date?'固定日期':'行情日'}} {{data.date}}　发布于 {{data.updated_at.replace('T',' ').slice(0,16)}}</small>
            <button class="primary" @click="checkJob('refresh')" :disabled="session.recovery||refreshing||busy"><Ico name="refresh" :class="{spin:refreshing}"/>{{refreshing?'更新中…':'刷新行情'}}</button>
          </div>
        </div>
        <div v-if="busy&&!data" class="panel empty">正在读取收盘数据…</div>
        <div v-if="updateNotice" class="notice edge update-alert" role="status"><span>{{updateNotice}}</span>
          <button class="text" @click="go('gear')">查看任务<Ico name="next"/></button>
        </div>
        <div v-if="newRelease" class="proof edge update-alert" role="status">
          <span>有新的行情版本{{job.market_date?' · '+job.market_date:''}}。{{date?'已保留当前日期和版本。':'可保留筛选条件并加载新版。'}}</span>
          <button @click="loadNewest" :disabled="busy">{{date?'切换到最新行情':'加载新版行情'}}</button>
        </div>
        <p v-if="refreshing&&job.progress" class="proof update-alert" role="status">{{job.progress}}</p>
        <Screener v-if="data" :data="data" :busy="busy" :replay="replayScreen" :favorites="portfolio?.codes||[]" :saving="!portfolio?.ready" @favorite="portfolio?.toggle($event)"
          :date="date" :view="view" :basis="basis" :universe="universe" :new-release="newRelease" @refresh="loadNewest" @open="openDetail"
          @update:date="load({date:$event})" @update:view="load({view:$event})"
          @update:basis="load({basis:$event})" @update:universe="load({universe:$event})"/>
        <button v-if="error" @click="load({date:'',universe:'all',view:'a',basis:'rolling'})">返回最新行情</button>
      </div>
      <div v-if="code" v-show="tab==='screen'">
        <DetailView ref="detailPanel" :key="code+revision" :code="code" :release="detailSource?.release||data?.release_id" :initial-date="detailSource?.date||data?.date||date" :initial-view="detailSource?'a':view" :basis="detailSource?.basis||basis" :initial-metric="detailSource?.metric" :from-portfolio="!!detailSource" :watched="portfolio?.codes.includes(code)" :saving="!portfolio?.ready" @favorite="portfolio?.toggle(code)" @rules="portfolioPage('watch',code)" @back="go('screen')" @research="startResearch" @valuation="go('chart')"/>
      </div>
      <ValuationCenter v-if="valuation" v-show="tab==='chart'" ref="center" :initial="valuation" :stocks="data?.rows||[]" :session="session" :active="tab==='chart'" :latest-release="job.current_release_id||data?.release_id" :return-to="code" @back="go('screen')" @alert="p=>portfolioPage('watch',p.code,p)"/>
      <Portfolio ref="portfolio" v-show="tab==='portfolio'" :active="tab==='portfolio'" :release="job.current_release_id||data?.release_id||''" @notify="notify" @open="portfolioDetail" @valuation="portfolioValue" @tracking="openTracking"/>
      <div v-if="openedResearch" v-show="tab==='book'">
        <Research ref="researchPanel" :session="session" :context="research" :active="tab==='book'" :stocks="data?.rows||[]" :release="data?.release_id||''" :date="data?.date||date" @value="valuePrediction" @fiscal="valueFiscal"/>
      </div>
      <Notes v-if="tab==='notes'" :owner="session.can_manage_notes" @manage="go('gear',true)"/>
      <Notes v-if="managing" admin @back="go('gear')" @dirty="unsaved=$event" @read="go('notes')"/>
      <Settings v-else-if="tab==='gear'" :job="job" :session="session" :data="data" :busy="refreshing"
        @refresh="checkJob('refresh')" @retry="checkJob('retry',$event)" @manage="go('gear',true)" @deepseek="session.deepseek_enabled=$event"/>
      <HistoryCoverage v-if="openedCoverage" v-show="tab==='gear'&&!managing" :active="tab==='gear'&&!managing" :recovery="session.recovery"
        :full="data?.universe_kind==='sse_a'" :release="job.current_release_id||data?.release_id||''" @published="historyPublished"/>
    </main>
    <footer class="shell"><span>CompoundScale　/　V1.7</span><span>北京时间　·　{{session.demo?'合成样本，不代表实际行情':'请对照原始披露核验数据'}}</span></footer>
  </template>
</template>
<style scoped>
.update-alert{margin-bottom:14px;overflow-wrap:anywhere}
.update-alert span{flex:1 1 240px;min-width:0}
</style>
