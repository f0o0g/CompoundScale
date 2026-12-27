<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {api,errorText,num,params} from './api'
import {downloadNote} from './downloadNote'

const props=defineProps<{code:string;date:string;release:string}>()
const tables={filings:'财报',shares:'股本',dividends:'派息',dividend_reviews:'区间核验'} as const
const states={effective:'有效',superseded:'已替代',cancelled:'已撤销',pending:'待生效'} as const
type Group=keyof typeof tables
type Amount=number|null
interface Citation{
 pub:string;source?:string;pub_evidence?:string;base_source?:string;raw_sha256?:string;raw_path?:string
 locator?:string;precision?:string;verified?:boolean;version?:string;cancelled?:boolean
}
interface Row extends Citation{
 key:string;revision:number;versions:number;state:keyof typeof states;gaps:string[]
 period?:string;profit?:Amount;equity?:Amount
 date?:string;total?:Amount;a?:Amount;h?:Amount;other?:Amount;current?:boolean
 id?:string;year?:number;ex?:string;paid?:string;per_ten?:Amount;dps_a?:Amount;cash_a?:Amount;cash_h_cny?:Amount
 base_a?:Amount;record_a?:Amount;buyback_a?:Amount;amount_a?:Amount;amount_method?:string
 since?:string;until?:string;ids?:string[];zero?:boolean
}
interface WindowInfo{
 start:string;end:string;amount_a:Amount;reason:string;dps:Amount;dps_reason:string;review:(Citation&{zero?:boolean})|null
}
type Audit=Record<Group,Row[]>&{
 code:string;name:string;date:string;release_id:string;cutoff_at:string;gaps:string[];rolling:WindowInfo;annual:WindowInfo
 dividend_since?:string;dividend_until?:string;dps_since?:string;dps_until?:string
}
const groups=Object.keys(tables) as Group[]
const report=ref<Audit>(),group=ref<Group>('filings'),filter=ref('all'),error=ref(''),loading=ref(false)
const page=ref(1),size=10
let sequence=0
async function load(){
 const seq=++sequence
 loading.value=true;error.value='';report.value=undefined;page.value=1
 try{
   const response=await api<Audit>('/securities/'+encodeURIComponent(props.code)+'/disclosures?'+params({date:props.date,release_id:props.release}))
   if(seq!==sequence)return
   if(response.code!==props.code||response.date!==props.date||response.release_id!==props.release)throw new Error('所选行情批次或日期已变化，请重新加载。')
   report.value=response
 }catch(e){if(seq===sequence)error.value=errorText(e)}
 finally{if(seq===sequence)loading.value=false}
}
watch(()=>[props.code,props.date,props.release],load,{immediate:true})
watch(group,()=>{filter.value='all';page.value=1})
watch(filter,()=>page.value=1)
const rows=computed(()=>(report.value?.[group.value]||[]).filter(r=>{
 if(filter.value==='revision')return r.versions>1||r.cancelled
 if(filter.value==='gap')return r.gaps.length>0
 return filter.value==='all'||r.state===filter.value
}))
const visible=computed(()=>rows.value.slice((page.value-1)*size,page.value*size))
const windows=computed(()=>report.value?[{heading:'滚动一年',info:report.value.rolling},{heading:'年报财年',info:report.value.annual}]:[])
function status(row:Row){
 if(row.current)return '当日股本'
 if(row.cancelled&&row.state==='superseded')return '撤销记录已替代'
 return states[row.state]
}
function entry(group:Group,row:Row){
 switch(group){
   case 'filings':return row.period+' 报告期'
   case 'shares':return row.date+' 生效日'
   case 'dividends':return row.ex+' 除息日 · '+row.year+' 财年'
   case 'dividend_reviews':return row.since+' 至 '+row.until
 }
}
function amount(n:Amount|undefined,unit='元',digits=2){
 return n==null?'待核':num(n,digits)+' '+unit
}
function facts(group:Group,row:Row){
 const data:[string,string][]=[]
 const add=(title:string,n:Amount|undefined,unit='元',digits=2)=>{if(n!=null)data.push([title,amount(n,unit,digits)])}
 if(group==='filings'){
   add('累计归母净利润',row.profit);add('普通股净资产',row.equity)
 }else if(group==='shares'){
   add('总股本',row.total,'股',0);add('A 股',row.a,'股',0);add('H 股',row.h,'股',0);add('其他股类',row.other,'股',0)
 }else if(group==='dividends'){
   data.push(['事件编号',row.key])
   if(row.paid)data.push([row.paid>props.date?'计划发放日':'发放日',row.paid])
   add('每 10 股派息',row.per_ten,'元',6);add('每股派息',row.dps_a,'元',6)
   add('登记股数',row.record_a,'股',0);add('扣除回购',row.buyback_a,'股',0);add('参与分配',row.base_a,'股',0)
   add('税前总额'+(row.amount_method?' · '+row.amount_method:''),row.amount_a??row.cash_a)
   add('H 股派现折合',row.cash_h_cny)
 }else{
   if(row.zero)data.push(['核验结论','区间无派息'])
   if(row.ids?.length)data.push(['涵盖事件',row.ids.join('、')])
 }
 return data
}
function sources(row:Citation){
 return [['资料来源',row.source],['时点证据',row.pub_evidence],['分配基数来源',row.base_source]].filter((r):r is [string,string]=>!!r[1])
}
function references(row:Citation){
 return [row.verified?'附原件核验':null,row.version,row.precision,row.locator,row.raw_path,row.raw_sha256?'SHA-256 '+row.raw_sha256:null].filter(Boolean).join(' · ')
}
function link(url:string){return /^https?:\/\/[^\s<>]+$/i.test(url)}
function windowLabel(w:WindowInfo,annual:boolean){
 if(!w.start)return '年报财年待核'
 return annual?w.start.slice(0,4)+' 财年，已除息至 '+w.end:w.start+' 之后至 '+w.end
}
function windowProof(w:WindowInfo){
 if(w.review)return (w.review.zero?'已核对无派息':'已核对区间')+' · '+w.review.pub
 return '查阅逐笔来源及覆盖范围'
}
function coverage(first?:string,last?:string){return first&&last?first+' 至 '+last:'待核'}
function exportAudit(){
 const data=report.value
 if(!data)return
 const cell=(value:string)=>value.replace(/[\r\n|]/g,' ').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('[','\\[').replaceAll(']','\\]')
 const lines=['# '+cell(data.name)+' · '+data.code+' 披露核验','',
  '- 北京时间 '+data.cutoff_at,'- 行情版本 '+data.release_id,
  '- 仅列收盘前已公开的版本。仅有日期的披露从下一交易日采用。金额为人民币，股息为税前口径。',
  '- 总额资料覆盖 '+coverage(data.dividend_since,data.dividend_until)+'，每股资料覆盖 '+coverage(data.dps_since,data.dps_until),
  ...data.gaps.map(g=>'- '+cell(g))]
 for(const {heading,info} of windows.value){
   lines.push('', '## '+heading,'',windowLabel(info,info===data.annual),
     '- A 股税前总额 '+amount(info.amount_a)+'　'+cell(info.reason),
     '- 每股派息 '+amount(info.dps,'元/股',6)+'　'+cell(info.dps_reason),
     '- '+windowProof(info))
 }
 for(const key of groups){
   lines.push('','## '+tables[key],'')
   if(!data[key].length){lines.push('暂无可见记录。');continue}
   lines.push('| 期间或事件 | 公开时间 | 版本与状态 | 数据 | 待核项 | 出处 |','|---|---|---|---|---|---|')
   for(const r of data[key]){
     const refs=[...sources(r).map(([k,v])=>k+' '+v),references(r)].filter(Boolean).join(' · ')
     lines.push('| '+[entry(key,r),r.pub,r.revision+'/'+r.versions+' '+status(r),
       facts(key,r).map(pair=>pair.join(' ')).join(' · '),r.gaps.join(' · '),refs].map(cell).join(' | ')+' |')
   }
 }
 downloadNote('披露核验-'+data.code+'-'+data.date+'-'+data.release_id+'.md',lines)
}
</script>
<template>
 <div v-if="loading" class="panel empty" role="status">正在读取披露版本…</div>
 <div v-else-if="error" class="notice edge" role="alert">{{error}}<button @click="load">重试</button></div>
 <div v-else-if="report" class="audit stack">
  <section class="panel stack">
   <div class="edge">
    <div><h2>披露核验 · {{report.name}}</h2>
     <small>收盘截止 {{report.cutoff_at}}　行情版本 {{report.release_id}}</small></div>
    <button @click="exportAudit">导出全部披露记录</button>
   </div>
   <p v-if="report.gaps.length" class="notice">{{report.gaps.join(' · ')}}</p>
   <div class="cols">
    <div class="proof" v-for="({heading,info},index) in windows" :key="heading">
     <div class="edge"><b>{{heading}}</b><small>{{windowLabel(info,index===1)}}</small></div>
     <p>A 股税前总额　<strong>{{amount(info.amount_a)}}</strong> <span class="warn">{{info.reason}}</span></p>
     <p>每股派息　<strong>{{amount(info.dps,'元/股',6)}}</strong> <span class="warn">{{info.dps_reason}}</span></p>
     <small>{{windowProof(info)}}</small>
    </div>
   </div>
   <small>总额资料覆盖 {{coverage(report.dividend_since,report.dividend_until)}}　每股资料覆盖 {{coverage(report.dps_since,report.dps_until)}}。每股派息不能单独证明派现总额。</small>
  </section>
  <section class="panel stack">
   <div class="edge">
    <div role="group" aria-label="披露类别" class="toggle categories">
     <button v-for="key in groups" :key="key" @click="group=key" :aria-pressed="group===key">{{tables[key]}} {{report[key].length}}</button>
    </div>
    <select v-model="filter" aria-label="披露记录筛选">
     <option value="all">全部版本</option><option value="effective">有效版本</option>
     <option value="revision">有修订或撤销</option><option value="pending">待生效</option><option value="gap">有待核项</option>
    </select>
   </div>
   <small>仅列当时可见的记录，按公开时间倒序。只有日期的公告从下一交易日起采用。版本序号只涵盖已收录的资料。</small>
   <div v-if="!rows.length" class="empty">{{filter==='all'?'暂无可见记录，资料缺失不等于零。':'当前条件下没有匹配的版本。'}}</div>
   <article v-for="r in visible" :key="group+r.key+r.pub">
    <div class="edge">
     <b>{{entry(group,r)}}</b>
     <span class="stamp">{{r.pub}} 公开　{{r.revision}} / {{r.versions}} 版 <span class="tag" :class="{inactive:r.state!=='effective'}">{{status(r)}}</span></span>
    </div>
    <div class="figures">
     <div v-for="[k,v] in facts(group,r)" :key="k"><small>{{k}}</small><div>{{v}}</div></div>
    </div>
    <p class="warn" v-if="r.gaps.length">{{r.gaps.join(' · ')}}</p>
    <div class="references">
     <template v-for="[title,url] in sources(r)" :key="title">
      <a v-if="link(url)" :href="url" target="_blank" rel="noopener noreferrer">{{title}} ↗</a>
      <span v-else>{{title}} · {{url}}</span>
     </template>
     <small v-if="references(r)">{{references(r)}}</small>
    </div>
   </article>
   <div class="edge" v-if="rows.length">
    <small>共 {{rows.length}} 条记录</small>
    <div v-if="rows.length>size" class="inline">
     <button :disabled="page===1" @click="page--">上一页</button>
     <span>{{page}} / {{Math.ceil(rows.length/size)}}</span>
     <button :disabled="page*size>=rows.length" @click="page++">下一页</button>
    </div>
   </div>
  </section>
 </div>
</template>
<style scoped>
.audit{overflow-wrap:anywhere}
.proof .edge{margin-bottom:10px}
.proof p{margin-bottom:6px}
.categories{max-width:475px;margin:0}
.categories button:last-child{flex:1.45}
article{border-top:1px solid var(--line);padding-top:15px}
.stamp,.references{color:var(--muted);font-size:13px}
.tag{margin-left:7px}
.inactive{color:#785725;background:#fff2db}
.figures,.references{display:flex;align-items:center;flex-wrap:wrap;gap:5px 24px}
.figures{margin:8px 0;font-weight:600}
.references{margin-top:5px}
@media(max-width:700px){.cols{grid-template-columns:1fr}.stamp{line-height:2}.categories{display:grid;grid-template-columns:1fr 1fr}.categories button{padding:3px 1px}}
</style>
