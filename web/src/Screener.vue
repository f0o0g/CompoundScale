<script setup lang="ts">
import {ref,reactive,computed,watch,nextTick} from 'vue'
import {metrics,names,display,dpsDisplay,num,type Stock,type View,type Basis,type Screen,type ScreenDraft,type ScreenFilters,type SavedScreen,type FilterKey,type SortKey} from './api'
import ScreenArchive from './ScreenArchive.vue'
import TradingDayPicker from './TradingDayPicker.vue'
const props=defineProps<{data:Screen;busy:boolean;newRelease:boolean;favorites:string[];saving:boolean;replay:(screen:SavedScreen)=>Promise<void>}>()
defineEmits<{open:[code:string];favorite:[code:string];refresh:[]}>()
const replayed=ref<SavedScreen>()
const onlyFavorites=ref(false)
const date=defineModel<string>('date',{required:true})
const basis=defineModel<Basis>('basis',{required:true})
const view=defineModel<View>('view',{required:true})
const universe=defineModel<string>('universe',{required:true})
const statuses=['范围内股票','符合条件','未达条件','无法判断']
const status=ref(0),query=ref(''),page=ref(1),size=ref(50)
const board=ref(''),industry=ref(''),table=ref<HTMLElement>()
const fullMarket=computed(()=>props.data.universe_kind==='sse_a')
const isStar=(r:Stock)=>r.code.startsWith('688')
const starCount=computed(()=>props.data.rows.filter(isStar).length)
const pool=computed(()=>board.value?props.data.rows.filter(r=>isStar(r)===(board.value==='star')):props.data.rows)
const sectors=computed(()=>{
  const grouped=new Map<string,number>()
  for(const r of pool.value){
    const key=r.industry||'未分类'
    grouped.set(key,(grouped.get(key)??0)+1)
  }
  return [...grouped].sort(([a],[b])=>a.localeCompare(b,'zh-CN'))
})
const absentIndustry=computed(()=>industry.value&&!sectors.value.some(([name])=>name===industry.value))
const financeView=ref(false)
const financeKeys=['roe','roic','fcf','debt_ratio','cash_conversion_5y','interest_coverage'] as const
type FinanceKey=typeof financeKeys[number]
const screenMetrics=[...metrics,'dps_yield'] as const
const allKeys=[...screenMetrics,...financeKeys]
const labels={
  ...names,dps_yield:'每股派息率',roe:'ROE',roic:'ROIC',fcf:'自由现金流',debt_ratio:'资产负债率',
  cash_conversion_5y:'5年累计净现比',interest_coverage:'利息保障倍数',year:'年报年度',close:'收盘价',code:'代码'
}
const unit=(k:FinanceKey)=>k==='fcf'?'亿元':k==='interest_coverage'?'倍':'%'
function defaultFilters():ScreenFilters['metrics']{
  return {
    pe:{op:'<',value:''},pb:{op:'<',value:''},yield:{op:'≥',value:''},dps_yield:{op:'≥',value:''},
    roe:{op:'≥',value:''},roic:{op:'≥',value:''},fcf:{op:'≥',value:''},
    debt_ratio:{op:'≤',value:''},cash_conversion_5y:{op:'≥',value:''},interest_coverage:{op:'≥',value:''}
  }
}
const filters=reactive(defaultFilters())
const active=computed(()=>allKeys.filter(k=>filters[k].value!==''))
const financeSummary=computed(()=>financeKeys.filter(k=>active.value.includes(k)).map(k=>
  labels[k]+' '+filters[k].op+' '+filters[k].value+unit(k)
).join(' · '))
const sort=ref<SortKey>('code'),direction=ref(1)
function amount(row:Stock,k:FilterKey){
  if(k==='pe'||k==='pb'||k==='yield'||k==='dps_yield')return row[k]
  const n=row.finance?.[k]
  return n==null?null:k==='fcf'?n/1e8:n
}
function financialDisplay(row:Stock,k:FinanceKey){
  const n=amount(row,k)
  return n==null?'—':num(n)+(k==='fcf'?'':unit(k))
}
function sortValue(row:Stock,k:SortKey){
  if(k==='year')return row.finance?.period?.slice(0,4)||null
  return k==='code'||k==='close'?row[k]:amount(row,k)
}
function classify(row:Stock) {
  let unknown=false
  for(const k of active.value){
    const v=amount(row,k),t=Number(filters[k].value),op=filters[k].op
    if(v==null){unknown=true;continue}
    if(!(op==='≥'?v>=t:op==='≤'?v<=t:op==='>'?v>t:v<t))return 2
  }
  return unknown?3:1
}
function reset(){
  board.value='';industry.value='';query.value='';status.value=0;onlyFavorites.value=false
  Object.assign(filters,defaultFilters())
}
const favorites=computed(()=>replayed.value?.filters.favorites??props.favorites)
const favoriteSet=computed(()=>new Set(favorites.value))
const rows=computed(()=>{
  const text=query.value.toLowerCase()
  return pool.value.filter(r=>(!industry.value||(r.industry||'未分类')===industry.value)
    &&(!onlyFavorites.value||favoriteSet.value.has(r.code))
    &&(!text||[r.code,r.name,r.industry||''].some(s=>s.toLowerCase().includes(text))))
})
const counts=computed(()=>{const c=[rows.value.length,0,0,0];for(const r of rows.value)c[classify(r)]++;return c})
const available=computed(()=>new Map(allKeys.map(k=>[k,rows.value.filter(r=>amount(r,k)!=null).length])))
const priced=computed(()=>rows.value.length===props.data.rows.length&&props.data.quote_count!=null
  ? props.data.quote_count : rows.value.filter(r=>r.close!=null).length)
const gaps=computed(()=>{
  const result={suspended:0,untraded:0,missing:0}
  for(const row of props.data.rows)if(row.close==null){
    const s=row.quote_status
    result[s==='suspended'||s==='untraded'?s:'missing']++
  }
  return result
})
const filtered=computed(()=>rows.value.filter(r=>!status.value||classify(r)===status.value).sort((a,b)=>{
  const x=sortValue(a,sort.value),y=sortValue(b,sort.value)
  if(x==null||y==null)return x==null?(y==null?0:1):-1
  return (typeof x==='string'? x.localeCompare(String(y)) : x-Number(y))*direction.value
}))
const draft=computed<ScreenDraft>(()=>({
  date:props.data.date,release_id:props.data.release_id,basis:basis.value,view:view.value,universe:universe.value,
  filters:{board:board.value,industry:industry.value,query:query.value,only_favorites:onlyFavorites.value,
    favorites:favorites.value,status:status.value,sort:sort.value,direction:direction.value,
    finance_view:financeView.value,page_size:size.value,metrics:filters},
  codes:filtered.value.map(r=>r.code)
}))
async function replay(saved:SavedScreen){
  const f=saved.filters
  if(!f?.metrics||allKeys.some(k=>!f.metrics[k])||!Array.isArray(f.favorites))
    throw new Error('记录中的筛选条件不完整，请导出原始记录核对。')
  await props.replay(saved)
  restore(saved)
}
function restore(saved:SavedScreen){
  const f=saved.filters
  replayed.value=saved
  query.value=f.query;board.value=f.board;industry.value=f.industry;onlyFavorites.value=f.only_favorites
  for(const k of allKeys)filters[k]={...f.metrics[k]}
  sort.value=f.sort;direction.value=f.direction;financeView.value=f.finance_view;size.value=f.page_size
  status.value=f.status;page.value=1
}
const comparison=computed(()=>{
  const saved=replayed.value
  if(!saved)return
  const f=saved.filters,now=draft.value.filters
  if(f.query!==now.query||f.board!==now.board||f.industry!==now.industry||f.only_favorites!==now.only_favorites||
    f.status!==now.status||f.sort!==now.sort||f.direction!==now.direction||
    allKeys.some(k=>f.metrics[k].op!==filters[k].op||f.metrics[k].value!==filters[k].value))
    return {message:'筛选条件或排序已修改，未覆盖原始记录。',edited:true}
  const original=new Set(saved.codes),current=new Set(draft.value.codes)
  const missing=saved.codes.filter(code=>!current.has(code))
  const added=draft.value.codes.filter(code=>!original.has(code))
  if(missing.length||added.length){
    const explain=(label:string,codes:string[])=>label+codes.length+' 家'+(codes.length?'（'+codes.slice(0,3).join('、')+(codes.length>3?' 等':'')+'）':'')
    return {message:'与保存时不同。'+explain('减少 ',missing)+'，'+explain('新增 ',added)+'。',drift:true}
  }
  if(saved.codes.some((code,i)=>draft.value.codes[i]!==code))return {message:'股票名单与保存时一致，排序有变化。',drift:true}
  if(!saved.count)return {message:'本次和保存时的筛选结果均为空。'}
  return {message:saved.count+' 家股票的代码与顺序均与保存时一致。'}
})
const shown=computed(()=>filtered.value.slice((page.value-1)*size.value,page.value*size.value))
const pages=computed(()=>Math.max(1,Math.ceil(filtered.value.length/size.value)))
async function turn(delta:number){
  page.value=Math.max(1,Math.min(pages.value,page.value+delta))
  await nextTick()
  table.value?.scrollIntoView({block:'start'})
}
function order(k:SortKey){
  direction.value=sort.value===k?-direction.value:(['code','close','pe','pb','debt_ratio'].includes(k)?1:-1)
  sort.value=k
}
function ranking(k:SortKey){return sort.value===k?(direction.value>0?'ascending':'descending'):'none'}
// 先应用指标变化时的默认状态，重放时再用保存的状态覆盖。
watch(filters,()=>{page.value=1;status.value=active.value.length?1:0},{flush:'sync'})
watch([date,basis,view,universe,()=>props.data.release_id],()=>replayed.value=undefined)
watch([status,size,sort,direction,query,board,industry,onlyFavorites,date,basis,view,universe,
  ()=>props.data.release_id,()=>onlyFavorites.value?favorites.value.join(','):''],()=>page.value=1)
</script>
<template>
  <div class="stack" :class="{loading:busy}" :inert="busy">
    <div v-if="data.warning" class="market-warning"><Ico name="info"/><span>{{data.warning}}</span></div>
    <section v-if="replayed&&comparison" class="edge proof replay" role="status">
      <div>
        <strong>历史重放 · {{replayed.name}}</strong>
        <p :class="{warn:comparison.drift}">{{comparison.message}}</p>
        <small>{{replayed.date}} · 版本 {{replayed.release_id}} · 使用保存时的自选。切换日期、股票范围、口径或视角将退出重放，恢复当前自选。</small>
      </div>
      <div class="inline">
        <button v-if="comparison.edited" @click="restore(replayed)">还原条件</button>
        <button @click="replayed=undefined">退出重放</button>
      </div>
    </section>
    <section class="panel filter-panel">
      <div class="scope-head">
        <strong>{{universe==='index'?'上证综指 · 已核实 A 股':fullMarket&&data.coverage_complete?'沪市全部 A 股':'已收录沪市 A 股'}}</strong>
        <span>共 {{data.rows.length}} 家</span>
        <small>主板 {{data.rows.length-starCount}} 家　科创板 {{starCount}} 家</small>
        <small>停牌 {{gaps.suspended}}　无成交 {{gaps.untraded}}　<span :class="{warn:gaps.missing}">待核缺价 {{gaps.missing}}</span></small>
        <small v-if="fullMarket&&(data.date!==data.roster_date||universe==='index')" class="roster">{{data.roster_date}} 在市名单 · {{data.roster_count}} 家</small>
        <button class="text jump" @click="turn(0)">查看结果 {{filtered.length}} <Ico name="down"/></button>
      </div>
      <div class="cols four">
        <TradingDayPicker v-model="date" label="交易日" show-label follow-latest :outdated="newRelease" :dates="data.dates" :disabled="busy" @refresh="$emit('refresh')"/>
        <label>股票范围<select v-model="universe"><option value="all">{{fullMarket?'沪市 A 股':'沪市 A 股样本'}}</option><option value="index">上证综指成分 A 股</option></select></label>
        <label>板块<select aria-label="板块" v-model="board"><option value="">全部板块</option><option value="main">主板</option><option value="star">科创板</option></select></label>
        <label>行业<select aria-label="行业" v-model="industry"><option value="">全部行业</option>
          <option v-if="absentIndustry" :value="industry">{{industry}} · 0 家</option>
          <option v-for="[name,count] in sectors" :key="name" :value="name">{{name}} · {{count}}</option>
        </select></label>
      </div>
      <div class="cols four">
        <div><div class="label">财报口径</div><div class="toggle"><button :aria-pressed="basis==='rolling'" @click="basis='rolling'">滚动</button><button :aria-pressed="basis==='annual'" @click="basis='annual'">年报</button></div></div>
        <div><div class="label">估值视角</div><div class="toggle"><button :aria-pressed="view==='a'" @click="view='a'">A 股</button><button :aria-pressed="view==='whole'" @click="view='whole'">公司整体</button></div></div>
        <div class="search"><div class="label">搜索股票</div><div class="condition"><Ico name="search"/><input v-model.trim="query" type="search" maxlength="180" placeholder="输入股票代码、名称或行业" aria-label="搜索股票"/></div></div>
      </div>
      <div class="cols four">
        <label v-for="k in screenMetrics" :key="k"><span>{{labels[k]}} {{k==='pe'||k==='pb'?k.toUpperCase():'%'}}</span>
          <span class="condition"><select :aria-label="labels[k]+'比较方式'" v-model="filters[k].op"><option v-for="op in ['<','≤','>','≥']" :key="op" :value="op">{{op}}</option></select>
          <input :aria-label="labels[k]+'阈值'" v-model.number="filters[k].value" type="number" step="any" placeholder="不限"></span>
        </label>
      </div>
      <p class="method">总额股息率按核实的派现总额计算。每股派息率 = A 股已实施的税前每股派息合计 ÷ 收盘价 × 100%，未复权。</p>
      <details class="finance-filters">
        <summary>财务筛选 <small :class="{emphasis:financeSummary}">{{financeSummary||'按交易日收盘时可用的最新年报'}}</small></summary>
        <div class="cols four">
          <fieldset v-for="k in financeKeys" :key="k">
            <legend class="label">{{labels[k]}} {{unit(k)}}</legend>
            <span class="condition">
              <select :aria-label="labels[k]+'比较方式'" v-model="filters[k].op">
                <option v-for="op in ['<','≤','>','≥']" :key="op" :value="op">{{op}}</option>
              </select>
              <input :aria-label="labels[k]+'阈值'" v-model.number="filters[k].value" type="number" step="any" placeholder="不限">
            </span>
            <small>可比较 {{available.get(k)}} / {{rows.length}}</small>
          </fieldset>
        </div>
        <small>财务指标按所选日可见的最新年报计算，切换滚动或年报仅影响估值。ROIC 为估算值。</small>
      </details>
      <ScreenArchive :draft="draft" :waiting="saving&&!replayed" :replay="replay" @clear="reset" @deleted="id=>{if(replayed?.id===id)replayed=undefined}">
        <div class="coverage" aria-label="当前范围数据覆盖">
          <small>收盘价 <b>{{priced}} / {{rows.length}}</b></small>
          <small v-for="k in screenMetrics" :key="k">{{labels[k]}} <b>{{available.get(k)}} / {{rows.length}}</b></small>
        </div>
      </ScreenArchive>
    </section>
    <section class="panel results" ref="table">
      <div class="edge results-head">
        <div class="inline"><h2>筛选结果</h2><span class="tag">{{data.date}}</span>
          <label class="check"><input v-model="onlyFavorites" type="checkbox">{{replayed?'仅看保存时自选':'仅看当前自选'}}</label>
          <small>共 {{filtered.length}} 条{{active.length?' · 组合条件 '+active.length+' 项':''}}{{sort==='code'?'':' · '+labels[sort]+(direction>0?'升序':'降序')}}</small>
        </div>
        <div class="inline list-tools">
          <template v-if="filtered.length>10">
            <select v-model.number="size" aria-label="每页条数"><option v-for="n in [10,20,50,100]" :key="n" :value="n">每页 {{n}} 条</option></select>
            <select v-if="pages>1" v-model.number="page" aria-label="跳转页码"><option v-for="n in pages" :key="n" :value="n">第 {{n}} 页 / {{pages}}</option></select>
          </template>
          <div class="toggle" role="group" aria-label="表格视图">
            <button :aria-pressed="!financeView" @click="financeView=false">估值</button>
            <button :aria-pressed="financeView" @click="financeView=true">财务</button>
          </div>
        </div>
      </div>
      <div class="counts" v-if="active.length">
        <button v-for="(label,i) in statuses" :key="label" @click="status=i" :aria-pressed="status===i"><span>{{label}}</span><strong>{{counts[i]}}</strong></button>
      </div>
      <div class="table-wrap" v-if="shown.length" :key="financeView?'finance':'valuation'">
        <table class="stocks"><thead><tr>
          <th :aria-sort="ranking('code')"><button @click="order('code')">股票 / 代码<Ico name="sort"/></button></th>
          <th>行业</th>
          <template v-if="financeView">
            <th :aria-sort="ranking('year')"><button @click="order('year')">年报年度<Ico name="sort"/></button></th>
            <th v-for="k in financeKeys" :key="k" :aria-sort="ranking(k)">
              <button @click="order(k)">{{labels[k]}}{{k==='fcf'?'（亿元）':''}}<Ico name="sort"/></button>
            </th>
          </template>
          <template v-else>
            <th :aria-sort="ranking('close')"><button @click="order('close')">收盘价（元）<Ico name="sort"/></button></th>
            <th v-for="k in screenMetrics" :key="k" :aria-sort="ranking(k)"><button @click="order(k)">{{k==='yield'||k==='dps_yield'?labels[k]:k==='pb'&&basis==='rolling'?'最新 PB':(basis==='rolling'?'滚动 ':'年报 ')+k.toUpperCase()}}<Ico name="sort"/></button></th>
            <th>报告期</th>
          </template>
          <th aria-label="查看详情"></th>
        </tr></thead>
        <tbody><tr v-for="row in shown" :key="row.code" @click="$emit('open',row.code)">
          <td><div class="inline ticker"><button class="star text" :disabled="saving||!!replayed" :aria-label="row.name+(replayed?(favoriteSet.has(row.code)?'已在保存时自选中':'未在保存时自选中'):(favoriteSet.has(row.code)?'移出自选':'加入自选'))" :aria-pressed="favoriteSet.has(row.code)" @click.stop="$emit('favorite',row.code)"><Ico name="star"/></button><button class="stockname">{{row.name}}<small>{{row.code}}</small></button></div></td><td>{{row.industry||'—'}}</td>
          <template v-if="financeView">
            <td>{{sortValue(row,'year')||'—'}}</td>
            <td v-for="k in financeKeys" :key="k" class="finance-value" :class="{warn:row.finance?.[k]==null,emphasis:row.finance?.[k]!=null&&active.includes(k)}">{{financialDisplay(row,k)}}</td>
          </template>
          <template v-else>
            <td>{{num(row.close)}}</td>
            <td v-for="k in screenMetrics" :key="k" :class="{warn:row[k]==null,emphasis:row[k]!=null&&active.includes(k)}">{{k==='dps_yield'?dpsDisplay(row):display(row,k)}}</td>
            <td>{{row.period||'—'}}</td>
          </template>
          <td><Ico name="next"/></td>
        </tr></tbody></table>
      </div>
      <div v-else-if="!data.rows.length&&universe==='index'" class="empty"><Ico name="info"/><p>当日未找到可核实的成分股</p><button class="text" @click="universe='all'">返回沪市 A 股</button></div>
      <div v-else class="empty"><Ico name="search"/><p>当前范围内没有{{status?statuses[status]+'的':''}}股票</p><button class="text" @click="reset">清空筛选条件</button></div>
      <div class="edge table-foot">
        <small>共 {{filtered.length}} 条 · {{labels[sort]}}{{direction>0?'升序':'降序'}} · {{financeView?'最新可用年报，横线表示缺失或不适用':basis==='annual'?'最近已披露年报':'滚动利润与分红，最近一期净资产'}}</small>
        <div v-if="pages>1" class="inline">
          <button :disabled="page===1" @click="turn(-1)" aria-label="上一页"><Ico name="prev"/>上一页</button>{{page}} / {{pages}}<button :disabled="page>=pages" @click="turn(1)" aria-label="下一页">下一页<Ico name="next"/></button>
        </div>
      </div>
    </section>
  </div>
</template>
<style scoped>
.market-warning{display:flex;align-items:flex-start;gap:7px;color:var(--warn);font-size:12px;overflow-wrap:anywhere}
.replay{overflow-wrap:anywhere}
.replay strong{color:var(--ink);font-size:15px}
.replay p{margin:4px 0}
.scope-head{display:flex;align-items:center;gap:6px 16px;flex-wrap:wrap;margin-bottom:10px}
.scope-head strong{font-size:16px}
.scope-head span{color:var(--sea);font-weight:600}
.roster{margin-left:auto}
.jump{font-size:13px;margin-left:auto}
.method{font-size:12px;color:var(--muted);margin:-3px 0 10px}
.search{grid-column:span 2}
.coverage{display:flex;align-items:center;gap:6px 22px;flex-wrap:wrap}
.coverage b{color:var(--ink);margin-left:4px}
.list-tools select{min-height:36px;font-size:13px;padding:3px 8px}
.results{scroll-margin:12px}
.stocks td:nth-child(2){white-space:normal;max-width:178px}
.stocks td.warn{font-size:12px;white-space:normal;min-width:105px;max-width:140px}
.stockname{max-width:9em;white-space:normal}
.ticker{flex-wrap:nowrap;gap:5px}
.finance-filters{margin-bottom:12px}
.finance-filters summary small{margin-left:6px}
.finance-filters .cols{grid-template-columns:repeat(3,minmax(0,1fr));margin:12px 0;row-gap:12px}
.finance-filters legend{padding:0}
.finance-filters fieldset small{display:block;margin-top:4px}
.results-head .toggle{width:160px;margin:0}
.stocks td.finance-value{color:var(--ink);font-size:14px}
.stocks td.finance-value.warn{color:var(--warn)}
.stocks td.finance-value.emphasis{color:var(--sea)}
@media(min-width:976px){
  .filter-panel{padding-block:14px 9px}
  .filter-panel>.cols+.cols{margin:10px 0}
  .filter-panel>.edge{padding-top:6px}
  .finance-filters{padding-block:9px;margin-bottom:8px}
  .results-head{padding-block:13px}
}
@media(max-width:765px){
  .list-tools{width:100%;gap:6px}
  .list-tools select{padding-inline:4px;min-height:33px;font-size:12px}
  .stockname{max-width:6em}
  .jump{order:0;font-size:12px;padding:0}
  .jump .ico{display:none}
  .roster{margin-left:0}
  .coverage{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));flex:1;column-gap:12px}
  .coverage b{display:block;margin-left:0}
  .scope-head{gap:4px 12px}
  .scope-head small{order:1;flex-basis:100%}
  .finance-filters{padding:10px}
  .finance-filters .cols{grid-template-columns:repeat(2,minmax(0,1fr))}
  .results-head .toggle{flex:1;min-width:90px}
}
</style>
