<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,type Stock} from './api'
import {basis,describe,dimensions,exportLedger,kinds,pct,signed,trade,
  type Dimension,type Ledger,type Transaction,type Kind} from './positions'
import PositionEditor from './PositionEditor.vue'

const props=defineProps<{stocks:Stock[];active:boolean;release:string}>()
const emit=defineEmits<{open:[code:string];valuation:[code:string];changed:[]}>()
const endpoint='/portfolio/ledger'
const book=ref<Ledger>()
const busy=ref<'load'|'saving'|''>(''),message=ref(''),error=ref('')
const editor=ref<InstanceType<typeof PositionEditor>>()
type Editor='entry'|'limits'|'risk'
const mode=ref<Editor>(),symbol=ref(''),entry=ref<Transaction>()
const closed=ref(false),by=ref<Dimension>('stock')
const symbolFilter=ref(''),kindFilter=ref<Kind|''>(''),page=ref(1)
const summary=computed(()=>book.value?.summary)
const positions=computed(()=>book.value?.positions??[])
const holding=computed(()=>positions.value.filter(p=>p.shares>0))
const exited=computed(()=>positions.value.filter(p=>!p.shares))
const groups=computed(()=>book.value?.groups??[])
const breaches=computed(()=>groups.value.filter(g=>g.exceeded))
const byGroup=computed(()=>groups.value.filter(g=>g.kind===by.value).sort((a,b)=>(b.value??0)-(a.value??0)))
const filtered=computed(()=>(book.value?.transactions??[]).filter(t=>
  (!symbolFilter.value||symbolFilter.value===t.code)&&(!kindFilter.value||kindFilter.value===t.kind)))
const perPage=15
const pages=computed(()=>Math.max(1,Math.ceil(filtered.value.length/perPage)))
const rows=computed(()=>filtered.value.slice(perPage*(page.value-1),perPage*page.value))
watch([symbolFilter,kindFilter],()=>page.value=1)
function tone(n:number|null){return n==null?'muted':n<0?'loss':n>0?'gain':''}
function canLeave(){return busy.value!=='saving'&&editor.value?.canLeave()!==false}
defineExpose({canLeave})
function route(code:string,valuation=false){
  if(!canLeave())return
  mode.value=undefined
  if(valuation)emit('valuation',code)
  else emit('open',code)
}
function apply(data:Ledger){
  book.value=data
  if(!positions.value.some(p=>p.code===symbolFilter.value))symbolFilter.value=''
  if(!exited.value.length)closed.value=false
  else if(!holding.value.length)closed.value=true
  page.value=Math.min(page.value,pages.value)
}
async function load(manual=false){
  if(busy.value||(!manual&&mode.value))return
  busy.value='load';message.value='';error.value=''
  try{
    const data=await api<Ledger>(endpoint)
    if(mode.value&&data.revision!==book.value?.revision){
      if(!canLeave()){
        error.value='账本已在其他页面修改，请核对现有输入。重新加载前无法保存。'
        return
      }
      mode.value=undefined
    }
    apply(data)
  }catch(e){error.value=errorText(e)}
  finally{busy.value=''}
}
watch([()=>props.active,()=>props.release],([active])=>{
  if(active&&!mode.value)void load()
},{immediate:true})
function edit(next:Editor,code='',item?:Transaction){
  if(busy.value||!canLeave())return
  error.value='';message.value=''
  symbol.value=code;entry.value=item;mode.value=next
}
function cancel(){
  if(!canLeave())return
  mode.value=undefined;error.value=''
  if(book.value?.release_id!==props.release)void load()
}
async function save(body:Record<string,unknown>){
  if(!book.value||busy.value)return
  busy.value='saving';error.value='';message.value=''
  try{
    const data=await api<Ledger>(endpoint,'POST',{...body,revision:book.value.revision,release_id:book.value.release_id})
    mode.value=undefined;apply(data)
    if(body.action==='add'||body.action==='update'){
      symbolFilter.value='';kindFilter.value='';page.value=1
      closed.value=exited.value.some(p=>p.code===body.code)
    }
    message.value=body.action==='delete'?'已删除流水并重算持仓':body.action==='risk'?'已更新风险来源':
      body.action==='limits'?'已保存仓位上限':'已保存流水并重算持仓'
    emit('changed')
  }catch(e){error.value=errorText(e)}
  finally{busy.value=''}
}
function remove(t:Transaction){
  if(mode.value||busy.value)return
  if(window.confirm('确定删除这笔流水吗？\n'+describe(t)+'\n删除后将重算后续持仓，无法撤销。'))
    void save({action:'delete',id:t.id})
}
</script>
<template>
<fieldset class="stack positions" :disabled="!!busy">
  <div class="edge top-actions">
    <div class="inline">
      <b v-if="book">{{book.date}} 收盘</b><small>手工记账 · 人民币元</small>
    </div>
    <div class="inline">
      <button class="text" @click="load(true)"><Ico name="refresh" :class="{spin:busy==='load'}"/>刷新账本</button>
      <button v-if="book?.transactions.length" @click="exportLedger(book)">导出 Markdown</button>
      <button v-if="book&&!mode" class="primary" @click="edit('entry')"><Ico name="plus"/>记一笔</button>
    </div>
  </div>
  <div v-if="error" class="notice" role="alert">{{error}}</div>
  <div v-if="mode&&book&&release&&book.release_id!==release" class="notice">收盘行情已更新，请先刷新账本，再核对流水日期。账本版本不变时将保留当前输入。</div>
  <p v-if="message||busy" role="status" class="muted">{{busy==='load'?'正在核对持仓…':busy==='saving'?'正在保存…':message}}</p>
  <template v-if="book&&summary">
    <PositionEditor v-if="mode" ref="editor" :mode="mode" :book="book" :stocks="stocks" :entry="entry"
      :code="symbol" @cancel="cancel" @save="save"/>
    <div v-if="!book.transactions.length" class="panel intro">
      <div>
        <h2>从第一笔买入开始</h2>
        <p>录入成交数量、单价和费用，账本会按收盘价计算市值与盈亏。后续可以补记卖出、现金分红和股数调整。</p>
        <p class="muted">只记录个人流水，不会向券商下单。补录历史交易时，请从最早的成交开始。</p>
      </div>
      <button v-if="!mode" @click="edit('limits')">设置仓位上限</button>
    </div>
    <template v-else>
      <p v-if="book.missing.length" class="notice">收盘价缺失　{{book.missing.join('、')}}。组合市值、累计盈亏及集中度暂停计算，已记账的成本与分红仍可核对。</p>
      <section class="panel summary">
        <div class="totals">
          <div><span>持仓市值</span><strong>{{num(summary.value)}}</strong><small>剩余成本 {{num(summary.cost)}}</small></div>
          <div><span>累计盈亏</span><strong>{{signed(summary.profit)}}</strong><small>累计回报率 {{pct(summary.return_pct)}}</small></div>
          <div><span>浮动盈亏</span><strong>{{signed(summary.unrealized)}}</strong><small>已实现盈亏 {{signed(summary.realized)}}</small></div>
          <div><span>到账分红</span><strong>{{num(summary.dividends)}}</strong><small>累计税费 {{num(summary.fees)}}</small></div>
        </div>
        <div class="edge summary-foot">
          <small>累计买入支出 {{num(summary.invested)}} 元 · {{holding.length}} 只在持 · {{book.transactions.length}} 笔流水</small>
          <small>累计回报率按历次买入总支出计算，未年化</small>
        </div>
      </section>
      <section class="panel stack">
        <div class="edge">
          <h2>持仓明细</h2>
          <div class="toggle holding-view" aria-label="持仓范围" role="group">
            <button :aria-pressed="!closed" @click="closed=false">在持 {{holding.length}}</button>
            <button :aria-pressed="closed" @click="closed=true">已清仓 {{exited.length}}</button>
          </div>
        </div>
        <div v-if="(closed?exited:holding).length" class="table-wrap">
          <table class="compact" aria-label="持仓明细">
            <thead><tr>
              <th>公司 / 行业</th><th>股数 / 均价</th><th>收盘 / 成本</th><th>市值 / 仓位</th>
              <th>已实现 / 浮动</th><th>分红 / 税费</th><th>累计盈亏 / 回报</th><th>风险来源</th><th>操作</th>
            </tr></thead>
            <tbody>
              <tr v-for="p in (closed?exited:holding)" :key="p.code">
                <td class="name">
                  <button class="text symbol" @click="route(p.code)" :disabled="!!mode">{{p.name}}<small>{{p.code}} · {{p.industry||'未分类'}}</small></button>
                </td>
                <td data-label="持股数 / 平均成本">{{num(p.shares,0)}}<small>{{num(p.avg_cost,4)}}</small></td>
                <td data-label="收盘价 / 剩余成本">{{num(p.close)}}<small>{{num(p.cost)}}</small></td>
                <td data-label="市值 / 仓位"><b>{{num(p.value)}}</b><small :class="{warn:p.exceeded}">{{pct(p.weight_pct)}} {{p.exceeded?'超限':''}}</small></td>
                <td data-label="已实现 / 浮动盈亏">{{signed(p.realized)}}<small>{{signed(p.unrealized)}}</small></td>
                <td data-label="到账分红 / 税费">{{num(p.dividends)}}<small>{{num(p.fees)}}</small></td>
                <td data-label="累计盈亏 / 回报率"><b :class="tone(p.profit)">{{signed(p.profit)}}</b><small>{{pct(p.return_pct)}}</small></td>
                <td data-label="风险来源">
                  <button :aria-label="p.name+'风险来源'" class="text risk" :disabled="!!mode" @click="edit('risk',p.code)">{{p.risk||'添加标签'}}</button>
                </td>
                <td class="row-actions">
                  <button class="text" :disabled="!!mode" @click="edit('entry',p.code)">记账</button>
                  <button class="text" :disabled="!!mode" @click="route(p.code,true)">估值</button>
                </td>
              </tr>
            </tbody>
          </table>
        </div>
        <p v-else class="muted">{{closed?'暂无已清仓证券。':'当前没有持仓。可切换到已清仓查看历史收益。'}}</p>
        <details><summary>持仓和收益口径</summary>
          <p v-for="item in basis" :key="item">{{item}}</p>
          <small>数据批次 {{book.release_id}} · 账本版本 {{book.revision}}</small>
        </details>
      </section>
      <section v-if="holding.length" class="panel stack">
        <div class="edge">
          <div class="inline"><h2>仓位集中度</h2><span v-if="breaches.length" class="demo">{{breaches.length}} 项超限</span></div>
          <button :disabled="!!mode" @click="edit('limits')">设置仓位上限</button>
        </div>
        <div v-if="breaches.length" class="notice">超过个人上限的分组　{{breaches.map(g=>dimensions[g.kind]+' · '+g.label+' '+pct(g.weight_pct)).join('，')}}</div>
        <div class="edge">
          <div class="toggle dimensions" role="group" aria-label="按类别查看集中度">
            <button v-for="(label,k) in dimensions" :key="k" :aria-pressed="by===k" @click="by=k">{{label}}</button>
          </div>
          <small>个人上限 {{pct(book.limits[by])}} · 按持股总市值计算</small>
        </div>
        <p v-if="by==='risk'" class="muted">在持仓明细里为证券添加风险标签。未分类部分不参与超限判断。</p>
        <div class="exposures">
          <div v-for="g in byGroup" :key="g.code+'-'+g.label" :class="{over:g.exceeded}">
            <b>{{g.label}}<small v-if="by!=='stock'"> · {{g.count}} 只</small></b>
            <span class="amount">{{num(g.value)}} 元</span>
            <div v-if="g.weight_pct!=null" class="meter" aria-hidden="true">
              <span :style="{width:Math.min(g.weight_pct,100)+'%'}"></span>
              <i v-if="g.limit_pct!=null" :style="{left:g.limit_pct+'%'}"></i>
            </div>
            <small v-else>暂缺占比</small>
            <strong>{{pct(g.weight_pct)}}{{g.exceeded?' 超限':''}}</strong>
          </div>
        </div>
        <small>竖线代表个人设置的上限。超限只提示复核风险，不会触发交易。</small>
      </section>

      <section class="panel stack">
        <div class="edge">
          <h2>交易流水</h2>
          <div class="inline">
            <select aria-label="筛选流水证券" v-model="symbolFilter">
              <option value="">全部证券</option>
              <option v-for="p in positions" :key="p.code" :value="p.code">{{p.name}} · {{p.code}}</option>
            </select>
            <select aria-label="筛选流水类型" v-model="kindFilter">
              <option value="">全部类型</option>
              <option v-for="(label,k) in kinds" :key="k" :value="k">{{label}}</option>
            </select>
          </div>
        </div>
        <div v-if="rows.length" class="table-wrap">
          <table class="compact" aria-label="交易流水">
            <thead><tr>
              <th>日期 / 序号</th><th>公司 / 类型</th><th>股数</th><th>成交价</th>
              <th>成交额或分红</th><th>税费</th><th>现金净额</th><th>卖出盈亏</th><th>备注</th><th>操作</th>
            </tr></thead>
            <tbody>
              <tr v-for="r in rows" :key="r.id">
                <td class="name">{{r.date}}<small>#{{r.seq}}</small></td>
                <td data-label="公司 / 类型">{{r.name}}<small>{{kinds[r.kind]}}</small></td>
                <td data-label="股数">{{r.kind==='dividend'?'—':num(r.shares,0)}}</td>
                <td data-label="成交价">{{trade(r.kind)?num(r.price):'—'}}</td>
                <td data-label="成交额或分红">{{r.kind==='adjust'?'—':num(r.amount)}}</td>
                <td data-label="税费">{{trade(r.kind)?num(r.fee):'—'}}</td>
                <td data-label="现金净额" :class="tone(r.cash_flow)">{{signed(r.cash_flow)}}</td>
                <td data-label="卖出盈亏">{{r.kind==='sell'?signed(r.realized):'—'}}</td>
                <td data-label="备注" class="memo">{{r.memo||'—'}}</td>
                <td class="row-actions">
                  <button class="text" :disabled="!!mode" @click="edit('entry',r.code,r)">编辑</button>
                  <button class="text warn" :disabled="!!mode" @click="remove(r)">删除</button>
                </td>
              </tr>
            </tbody>
          </table>
        </div>
        <p v-else class="muted">暂无符合筛选条件的流水。</p>
        <div class="edge">
          <small>共 {{filtered.length}} 笔 · 日期倒序，同日按序号倒序</small>
          <div v-if="pages>1" class="inline">
            <button @click="page--" :disabled="page===1">上一页</button>
            {{page}} / {{pages}}
            <button @click="page++" :disabled="page===pages">下一页</button>
          </div>
        </div>
      </section>
    </template>
  </template>
</fieldset>
</template>
<style scoped>
.positions .panel{gap:14px}
.intro{display:flex;align-items:center;justify-content:space-between;flex-wrap:wrap;background:linear-gradient(110deg,#e4f2e8,#fff);padding:30px}
.intro p,details p{margin:8px 0}
.summary{color:#f6fffa;background:linear-gradient(110deg,#103c34,#155949);border-color:var(--deep)}
.summary small{color:#c5ddd1}
.totals{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:17px}
.totals strong,.totals small,.compact small{display:block}
.totals strong{font-size:clamp(18px,1.8vw,25px);margin:2px 0;overflow-wrap:anywhere}
.totals>div:nth-child(2) strong{color:#d4ecad}
.summary-foot{padding-top:13px;margin-top:15px;border-top:1px solid #ffffff32}
.holding-view,.dimensions{width:min(100%,224px);margin:0}
.dimensions{width:min(100%,300px)}
.gain{color:var(--sea)}
.loss,.positions button.warn{color:#984f18}
.compact th,.compact td{padding:10px 8px}
.compact td{line-height:1.7}
.symbol{display:block;text-align:left;padding:0}
.compact .risk,.compact .memo{white-space:pre-wrap;overflow-wrap:anywhere;font-size:13px;max-width:150px}
.compact .risk{max-width:108px}
.exposures{display:grid;gap:12px}
.exposures>div{display:grid;grid-template-columns:minmax(130px,1fr) minmax(120px,.7fr) 2fr 110px;gap:14px;align-items:center;overflow-wrap:anywhere}
.exposures .amount,.exposures strong{text-align:right}
.exposures .amount{color:var(--muted)}
.meter{position:relative;height:9px;border-radius:6px;background:#edf2ed;margin-inline:4px}
.meter span{display:block;background:#53a28b;height:100%;border-radius:6px}
.meter i{position:absolute;top:-3px;height:15px;width:2px;background:var(--deep);transform:translateX(-50%)}
.over .meter span{background:#ce883b}
.over strong{color:var(--warn)}
@media(max-width:900px){
  .totals{grid-template-columns:repeat(2,minmax(0,1fr))}
  .exposures>div{grid-template-columns:minmax(0,1fr) minmax(90px,auto);gap:5px}
}
@media(max-width:760px){
  .positions .compact,.compact tbody{display:block;white-space:normal}
  .compact thead{position:absolute;width:1px;height:1px;overflow:hidden;clip-path:inset(50%)}
  .compact tr{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:8px 10px;border-top:1px solid var(--line);padding:9px 0}
  .compact td{display:block;text-align:left;min-width:0;overflow-wrap:anywhere;padding:0;border:0}
  .compact td:before{content:attr(data-label);font-size:12px;display:block;color:var(--muted)}
  .compact td.name,.compact td.row-actions,.compact td.memo{grid-column:1/-1;max-width:none}
  .compact .name small{display:inline;margin-left:8px}
  .compact td.row-actions{display:flex;gap:15px;justify-content:flex-end}
  .compact .risk{justify-content:flex-start;text-align:left;margin:0;padding:0;max-width:100%}
  .top-actions button{font-size:13px;padding:6px 10px}
  .intro{padding:18px}
}
</style>
