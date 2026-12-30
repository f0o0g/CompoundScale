<script setup lang="ts">
import {computed,onMounted,onUnmounted,ref,watch} from 'vue'
import {api,errorText,num,params,type Basis,type Key,type Screen,type Stock} from './api'
import type {Plan} from './forecast'
import {labels,priceKeys,ratios,abbreviations,labelLimit,formatLimit,unit,type Rule,type WatchItem,type WatchList} from './portfolio'
import {downloadNote} from './downloadNote'
import WatchRules from './WatchRules.vue'
import Positions from './Positions.vue'
import StockPicker from './StockPicker.vue'

const props=defineProps<{active:boolean;release:string}>()
const emit=defineEmits<{notify:[message:string,code?:string];open:[code:string,day:string,release:string,basis:Basis,metric?:Key];valuation:[code:string,day:string,release:string];tracking:[code:string,day:string,release:string,id:string]}>()
const tabs={watch:'自选股',alerts:'提醒中心',ledger:'持仓与收益'}
type Tab=keyof typeof tabs
const page=ref<Tab>('watch'),book=ref<WatchList>(),pool=ref<Stock[]>([]),poolRelease=ref('')
const positions=ref<InstanceType<typeof Positions>>(),editor=ref<InstanceType<typeof WatchRules>>()
const opened=ref(false),saving=ref(false),loading=ref(false),failure=ref(''),error=ref(''),info=ref('')
const group=ref(''),query=ref(''),onlyUnread=ref(false),onlyActive=ref(false),symbol=ref(''),alertType=ref(''),limit=ref(20)
const editing=ref<{code:string;name:string;item?:WatchItem;plan?:Plan;revision:number;release:string}>()
const items=computed(()=>book.value?.items||[])
const codes=computed(()=>items.value.map(x=>x.code))
const unread=computed(()=>book.value?.unread||0)
const isMatched=(x:WatchItem)=>x.active.length||x.fiscal?.active.length
const matched=computed(()=>items.value.filter(isMatched))
const pending=computed(()=>items.value.filter(x=>x.fiscal?.pending))
const ready=computed(()=>!!book.value&&!saving.value)
const groups=computed(()=>[...new Set(items.value.map(x=>x.group).filter(Boolean))])
const available=computed(()=>{
  const watched=new Set(codes.value)
  return pool.value.filter(s=>!watched.has(s.code))
})
const shown=computed(()=>items.value.filter(x=>(!onlyActive.value||isMatched(x))&&
  (!group.value||x.group===group.value)&&[x.code,x.name,x.note,x.industry,x.group].join(' ').toLowerCase().includes(query.value.trim().toLowerCase())))
const alerts=computed(()=>(book.value?.alerts||[]).filter(a=>(!onlyUnread.value||!a.read)&&(!alertType.value||a.kind===alertType.value)))
const endpoint='/portfolio/watch'
let serial=0,poolSerial=0,timer=0
async function loadPool(release:string){
  if(poolRelease.value===release||!release)return
  const id=++poolSerial
  try{
    const s=await api<Screen>('/screens?'+params({release_id:release}))
    if(id===poolSerial){pool.value=s.rows;poolRelease.value=s.release_id}
  }catch(e){if(id===poolSerial)failure.value=errorText(e)}
}
function apply(data:WatchList){
  book.value=data
  if(group.value&&!groups.value.includes(group.value))group.value=''
  if(!available.value.some(s=>s.code===symbol.value))symbol.value=''
  if(props.active)void loadPool(data.release_id)
}
async function refresh(){
  if(saving.value)return
  const id=++serial
  loading.value=true
  try{
    const data=await api<WatchList>(endpoint)
    if(id!==serial)return
    failure.value='';apply(data)
  }catch(e){
    if(id===serial){
      failure.value=errorText(e)
      if(!props.active&&!book.value)emit('notify','自选数据未读取，请到我的组合重试')
    }
  }finally{if(id===serial)loading.value=false}
}
watch([()=>props.active,()=>props.release],([active,release])=>{
  if(active||(release&&book.value&&release!==book.value.release_id))void refresh()
})
function onVisible(){if(!document.hidden)void refresh()}
onMounted(()=>{
  void refresh();timer=window.setInterval(onVisible,60000)
  document.addEventListener('visibilitychange',onVisible)
  window.addEventListener('cs-watch-changed',refresh)
})
onUnmounted(()=>{
  ++serial;++poolSerial;window.clearInterval(timer)
  document.removeEventListener('visibilitychange',onVisible)
  window.removeEventListener('cs-watch-changed',refresh)
})
watch([onlyUnread,alertType],()=>limit.value=20)
function canLeave(){return !saving.value&&editor.value?.canLeave()!==false&&positions.value?.canLeave()!==false}
function cancel(){
  if(editor.value?.canLeave()===false)return false
  editing.value=undefined;error.value='';info.value=''
  return true
}
function select(next:Tab,code='',plan?:Plan){
  if(next===page.value&&next!=='alerts'&&!code&&!editing.value)return true
  if(!cancel())return false
  page.value=next
  if(next==='ledger')opened.value=true
  if(next==='alerts'){limit.value=20;onlyUnread.value=false;alertType.value=''}
  if(code&&book.value){
    const item=items.value.find(x=>x.code===code)
    editing.value={code,name:item?.name||pool.value.find(s=>s.code===code)?.name||'',item,plan,
      revision:book.value.revision,release:book.value.release_id}
  }
  window.scrollTo(0,0);return true
}
async function change(body:Record<string,unknown>,form=false){
  if(saving.value||!book.value)return false
  const version=form?editing.value:undefined
  ++serial;loading.value=false;saving.value=true;error.value='';info.value=''
  try{
    const data=await api<WatchList>(endpoint,'POST',{...body,revision:version?.revision??book.value.revision,release_id:version?.release??book.value.release_id})
    failure.value='';apply(data)
    if(form){editing.value=undefined;query.value='';group.value='';onlyActive.value=false;window.scrollTo(0,0)}
    return true
  }catch(e){
    error.value=errorText(e)
    if(!props.active)emit('notify',error.value)
    return false
  }finally{
    saving.value=false
    if(error.value)void refresh()
  }
}
async function save(body:Record<string,unknown>){
  const before=unread.value
  if(await change(body,true)){
    info.value='已保存提醒。'+(unread.value>before?'新增 '+(unread.value-before)+' 条未读提醒。':'')
  }
}
async function toggle(code:string){
  const row=items.value.find(x=>x.code===code)
  if(row&&!window.confirm('将'+row.name+'移出自选并停止后续提醒？历史消息和持仓会保留。'))return
  if(editing.value?.code===code&&!cancel())return
  if(await change({action:row?'remove':'add',code})){
    const name=row?.name||items.value.find(x=>x.code===code)?.name||code
    if(props.active){info.value=name+(row?'已移出自选。':'已加入自选。');if(!row){query.value='';group.value='';onlyActive.value=false}}
    else emit('notify',name+(row?'已移出自选':'已加入自选，已开启新财报提醒'),row?'':code)
  }
}
defineExpose({select,canLeave,toggle,codes,ready,unread})
function open(code:string,day=book.value!.date,release=book.value!.release_id,basis?:Basis,kind?:string){
  const metric=kind==='yield_min'?'yield':kind==='pb_max'?'pb':kind==='pe_max'?'pe':undefined
  emit('open',code,day,release,basis??items.value.find(s=>s.code===code)?.basis??'rolling',metric)
}
function value(code:string){emit('valuation',code,book.value!.date,book.value!.release_id)}
function track(code:string,id:string){
  if(book.value)emit('tracking',code,book.value.date,book.value.release_id,id)
}
function fiscalStatus(s:WatchItem){
  return s.fiscal?.invalid?'待复核 · 原价已失效':s.fiscal?.pending?'待复核 · 已暂停估值价格提醒':s.enabled?'跟踪中':'提醒已暂停'
}
const stale=computed(()=>editing.value&&(editing.value.revision!==book.value?.revision||editing.value.release!==book.value?.release_id))
function ruleText(s:WatchItem,k:Rule){
  return abbreviations[k]+' '+labelLimit(k)+' '+formatLimit(s[k])+unit(k)
}
function exportWatch(){
  if(!book.value)return
  const w=book.value
  const lines=['# 自选股与收盘提醒','',w.date+' 收盘 · '+w.release_id+' · A 股口径','']
  for(const s of items.value){
    lines.push('## '+s.code+' '+s.name+' · '+(s.group||'未分组'),'',
      '收盘 '+num(s.close)+' 元 · '+(s.basis==='rolling'?'滚动':'年报')+' · PE '+num(s.pe)+' · PB '+num(s.pb)+' · 总额股息率 '+(s.yield==null?'—':num(s.yield)+'%'),
      s.plan_id?'估值日期 '+s.plan_date+' · '+s.plan_id+' · 预期年化 '+num(s.irr_pct)+'%':'',
      s.fiscal?'单财年估值 '+s.fiscal.date+' · '+s.fiscal.valuation_id+' · '+fiscalStatus(s):'',
      s.enabled?'已启用':'暂停提醒',s.reports?'跟踪财报':'',
      ...[...priceKeys,...ratios].filter(k=>s[k]!=null).map(k=>'- '+ruleText(s,k)+(s.active.includes(k)?'（已满足）':'')),
      '',s.note,'')
  }
  lines.push('## 网页提醒','',...w.alerts.map(a=>'- '+a.date+' · '+a.name+' · '+a.title+' · '+a.message))
  downloadNote('自选与提醒-'+w.date+'.md',lines)
}
</script>
<template>
<div class="stack portfolio">
  <div class="titlebar">
    <div><h1>我的组合</h1><p class="muted">A 股 · {{book?.date||'—'}} 收盘　/　独立于历史筛选日期</p></div>
    <div class="toggle pages" role="group" aria-label="组合页面">
      <button v-for="(title,key) in tabs" :key="key" :aria-pressed="page===key" @click="select(key)">
        {{title}}<b v-if="key==='alerts'&&unread">{{unread}}</b>
      </button>
    </div>
  </div>
  <div v-if="failure" class="notice" role="alert">{{failure}} <button @click="refresh">重试</button></div>
  <p v-if="!book&&!failure" class="panel muted">读取自选股与收盘提醒…</p>
  <template v-if="book">
    <div v-if="!editing&&error" class="notice" role="alert">{{error}} <button @click="error='';refresh()">刷新数据</button></div>
    <p v-if="info&&!editing" class="proof" role="status">{{info}}</p>
    <template v-if="page==='watch'">
      <template v-if="editing">
        <p v-if="stale" class="notice">行情或提醒已更新。请先核对新记录，避免覆盖其他窗口的修改。 <button @click="select('watch',editing.code)">重新读取</button></p>
        <WatchRules ref="editor" :key="[editing.code,editing.revision,editing.release,editing.plan?.id].join('-')" :code="editing.code" :name="editing.name||pool.find(s=>s.code===editing?.code)?.name||''"
          :date="book.date" :item="editing.item" :groups="groups" :plan="editing.plan" :error="error"
          :busy="saving" @cancel="cancel" @save="save"/>
      </template>
      <template v-else>
        <section class="panel summary">
          <div class="stats">
            <div><small>自选公司</small><strong>{{items.length}}</strong></div>
            <div><small>满足条件</small><strong>{{matched.length}}</strong></div>
            <button @click="select('alerts')"><small>未读提醒 ↗</small><strong>{{unread}}</strong></button>
          </div>
          <div class="inline add">
            <StockPicker label="添加自选证券" v-model="symbol" :stocks="available" :disabled="saving||!available.length"
              :empty="available.length?'选择要关注的公司':'暂无可添加公司'"/>
            <button class="primary" @click="toggle(symbol)" :disabled="!symbol||saving"><Ico name="plus"/>加入自选</button>
          </div>
        </section>
        <section class="panel stack watchlist">
          <div class="edge">
            <div class="inline">
              <h2>自选股</h2>
              <button class="text" aria-label="刷新自选" @click="refresh" :disabled="loading||saving"><Ico name="refresh"/></button>
            </div>
            <div v-if="items.length" class="inline">
              <input type="search" v-model="query" placeholder="名称、代码或观察理由" aria-label="搜索自选">
              <select v-model="group" aria-label="筛选分组"><option value="">全部分组</option><option v-for="g in groups" :key="g">{{g}}</option></select>
              <label class="check"><input type="checkbox" v-model="onlyActive">仅看已满足</label>
              <button class="text" @click="exportWatch">导出 Markdown</button>
            </div>
          </div>
          <div v-if="!items.length" class="welcome-watch">
            <Ico name="star"/><h2>关注第一家公司</h2>
            <p>在上方选择证券，或在股票筛选中点亮星标。</p>
            <p>加入后可接收财报更新，并配置价格、市盈率、市净率和总额股息率提醒。</p>
          </div>
          <p v-else-if="!shown.length" class="empty">没有符合筛选条件的自选股。<button class="text" @click="query='';group='';onlyActive=false">清除筛选</button></p>
          <article v-for="s in shown" :key="s.code" class="watch-row">
            <div class="line">
              <button class="identity" @click="open(s.code)"><strong>{{s.name}}</strong><small>{{s.code}} · {{s.group||s.industry||'未分组'}}</small></button>
              <div class="metrics">
                <div><small>收盘价</small><b>{{num(s.close)}}</b></div>
                <div :title="s.reason?.pe"><small>{{s.basis==='rolling'?'滚动':'年报'}} PE</small><b>{{num(s.pe)}}</b></div>
                <div :title="s.reason?.pb"><small>{{s.basis==='rolling'?'最新':'年报'}} PB</small><b>{{num(s.pb)}}</b></div>
                <div :title="s.reason?.yield"><small>总额股息率</small><b>{{s.yield==null?'—':num(s.yield)+'%'}}</b></div>
                <div><small>预期年化</small><b>{{s.irr_pct==null?'—':num(s.irr_pct)+'%'}}</b></div>
              </div>
              <div class="inline tools">
                <button class="text" @click="value(s.code)">估值</button>
                <button :disabled="saving" @click="select('watch',s.code)">设置提醒</button>
                <button class="text" :aria-label="s.name+'移出自选'" @click="toggle(s.code)" :disabled="saving"><Ico name="close"/></button>
              </div>
            </div>
            <div class="inline rules">
              <button :disabled="saving" class="switch" :aria-label="s.name+(s.enabled?'暂停提醒':'恢复提醒')" @click="change({action:'update',code:s.code,enabled:!s.enabled})">{{s.enabled?'暂停提醒':'恢复提醒'}}</button>
              <span v-if="!s.enabled" class="demo">已暂停</span>
              <span v-if="s.reports" class="chip">跟踪财报 · {{s.period||'暂无'}}</span>
              <template v-for="k in [...priceKeys,...ratios]" :key="k">
                <span v-if="s[k]!=null" :class="['chip',{hit:s.active.includes(k)}]">{{ruleText(s,k)}}{{s.active.includes(k)?' ✓':''}}</span>
              </template>
              <small v-if="s.plan_id">估值快照 {{s.plan_date}}</small>
            </div>
            <div v-if="s.fiscal" class="inline annual-track" :class="{pending:s.fiscal.pending}">
              <strong>{{s.fiscal.target_year}} 财年 · {{fiscalStatus(s)}}</strong>
              <span>估值日 {{s.fiscal.date}}</span>
              <template v-if="!s.fiscal.pending">
                <span v-for="k in priceKeys" :key="k" :class="['chip',{hit:s.fiscal.active.includes(k)}]">
                  {{abbreviations[k]}} {{s.fiscal[k]==null?'—':labelLimit(k)+' '+formatLimit(s.fiscal[k])+'元'}}{{s.fiscal.active.includes(k)?' ✓':''}}
                </span>
              </template>
              <button class="text" @click="track(s.code,s.fiscal.valuation_id)">{{s.fiscal.pending?'核对变化':'基本面跟踪'}} ↗</button>
            </div>
            <p v-if="s.note" class="note">{{s.note}}</p>
            <p v-if="s.close==null||s.pe==null||s.pb==null||s.yield==null" class="muted">{{[s.close==null?'无当日收盘价':'',s.reason?.pe,s.reason?.pb,s.reason?.yield].filter(Boolean).join(' · ')}}</p>
          </article>
          <small v-if="items.length">✓ 表示本次收盘满足条件。绑定估值记录后，预期年化用原假设和最新收盘价重算。提醒仅供复核。</small>
        </section>
      </template>
    </template>
    <section v-else-if="page==='alerts'" class="panel stack messages">
      <div class="edge">
        <div class="inline"><h2>网页提醒</h2><span class="tag">{{unread}} 条未读</span></div>
        <div class="inline">
          <select v-model="alertType" aria-label="提醒类型">
            <option value="">全部类型</option><option value="fiscal_pending">单财年估值待复核</option>
            <option v-for="k in priceKeys" :key="k" :value="'fiscal_'+k">单财年 · {{labels[k]}}</option>
            <option v-for="(name,k) in labels" :key="k" :value="k">{{name}}</option><option value="report">财报更新</option>
          </select>
          <label class="check"><input type="checkbox" v-model="onlyUnread">只看未读</label>
          <button :disabled="!unread||saving" @click="change({action:'read_all'})">全部标为已读</button>
        </div>
      </div>
      <div v-if="pending.length" class="inline annual-track pending">
        <strong>待复核 {{pending.length}} 家</strong>
        <button v-for="s in pending" :key="s.code" class="text" @click="track(s.code,s.fiscal!.valuation_id)">{{s.name}} ↗</button>
        <small>标为已读后仍暂停该版本的价格提醒。</small>
      </div>
      <p class="muted">交易日收盘后，行情发布时检查提醒。相同条件连续满足只提醒一次。移出自选后保留原有消息。</p>
      <div class="empty" v-if="!alerts.length">{{book.alerts.length?'当前筛选下没有提醒':'暂无提醒。请在自选股中设置要观察的条件。'}}</div>
      <article class="event" :class="{unread:!a.read}" v-for="a in alerts.slice(0,limit)" :key="a.id">
        <div>
          <div class="inline"><b>{{a.name}} · {{a.title}}</b><span class="tag" v-if="!a.read">未读</span></div>
          <p>{{a.message}}</p>
          <small>{{a.code}} · {{a.date}} 收盘　记录于 {{a.created_at}}</small>
        </div>
        <div class="inline">
          <button v-if="a.valuation_id" class="text" @click="track(a.code,a.valuation_id)">查看估值依据</button>
          <button class="text" @click="open(a.code,a.date,a.release_id,a.basis,a.kind)">查看当日数据</button>
          <button v-if="!a.read" @click="change({action:'read',id:a.id})" :disabled="saving">标为已读</button>
        </div>
      </article>
      <button v-if="limit<alerts.length" @click="limit+=20">加载更多</button>
    </section>
    <Positions ref="positions" v-if="opened" v-show="page==='ledger'" :active="active&&page==='ledger'"
      :stocks="pool" :release="book.release_id" @open="open($event)" @valuation="value" @changed="refresh"/>
  </template>
</div>
</template>

<style scoped>
.pages{width:min(100%,375px);margin:0}
.pages b{background:#f9dc9a;color:#754611;font-size:12px;padding:1px 6px;border-radius:12px}
.summary,.event,.line{display:flex;align-items:center;justify-content:space-between;gap:18px;flex-wrap:wrap}
.summary{background:linear-gradient(105deg,#e3f1e7,#fdfffc)}
.add>:first-child{flex:1}
.stats{display:grid;grid-template-columns:repeat(3,minmax(90px,135px));flex:1}
.stats>*{padding:4px 16px 4px 18px;text-align:left;display:block;background:none;min-height:0;border:0}
.stats>:first-child{padding-left:0}
.stats>*+*{border-left:1px solid #cddfd2;border-radius:0}
.stats strong{display:block;font-weight:650;font-size:26px;color:var(--deep);line-height:1.25}
.stats button small{color:var(--sea)}
.welcome-watch{text-align:center;background:#f6f9f6;padding:44px 15px;color:var(--muted);border-radius:10px}
.welcome-watch .ico{width:32px;height:32px;color:#98804a;fill:#f9e7bc}
.welcome-watch h2{margin:12px 0 7px;color:var(--ink)}
.watchlist{gap:0}
.watchlist>.edge{padding-bottom:16px}
.watch-row{border-top:1px solid var(--line);padding:19px 0;display:grid;gap:12px}
.identity{display:block;text-align:left;border:none;padding:2px;width:142px;white-space:normal;overflow-wrap:anywhere}
.identity strong{display:block;font-size:16px}
.metrics{display:grid;grid-template-columns:repeat(5,minmax(0,1fr));flex:1;gap:7px}
.metrics b{font-size:16px;display:block;overflow-wrap:anywhere}
.metrics small{display:block}
.rules{gap:8px;font-size:12px}
.switch{font-size:12px;min-height:28px;padding:3px 8px}
.chip{padding:4px 8px;border-radius:5px;background:#f1f4f2;color:#566960}
.chip.hit{color:#81551f;background:#fff0ca;font-weight:600}
.annual-track{font-size:13px;padding:9px 12px;border-radius:8px;background:#f2f8f5;gap:10px}
.annual-track.pending{color:#855113;background:#fff5e3}
.watch-row .annual-track button{margin-left:auto}
.note{color:var(--muted);white-space:pre-wrap;font-size:13px}
.event{border:1px solid var(--line);padding:16px;border-radius:10px}
.event p{margin:4px 0}
.event.unread{border-left:4px solid var(--sea);background:#f4faf5}
@media(max-width:865px){.metrics{order:3;flex-basis:100%}.line{gap:11px}.summary{display:grid}.add{flex-wrap:wrap}.stats{grid-template-columns:repeat(3,minmax(0,1fr))}}
@media(max-width:540px){.stats>*{padding:2px 8px}.stats strong{font-size:22px}.summary{padding:14px}.add select{flex:1}.add button{padding:6px 10px}.line .identity{width:auto;flex:1}.tools{gap:4px}.tools button{padding:5px;min-height:34px}.metrics{gap:3px}.metrics b{font-size:14px}.metrics small{font-size:11px}.rules{gap:6px}.watchlist input[type=search]{width:100%}.portfolio input{font-size:13px}}
</style>
