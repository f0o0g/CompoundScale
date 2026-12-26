<script setup lang="ts">
import {computed,ref,watch} from 'vue'
import {num,type Financials,type AnnualRow} from './api'

const props=defineProps<{data:Financials;date:string}>()
defineEmits<{forecast:[];liquidity:[]}>()
const groups={
  earnings:{label:'盈利与增长',columns:['revenue','revenue_yoy','profit','profit_yoy','adjusted_profit','adjusted_profit_yoy','eps','eps_yoy']},
  returns:{label:'资本回报',columns:['gross_margin','net_margin','roe','roic','capital','nopat','incremental_roic']},
  cashflow:{label:'现金流',columns:['net_profit','ocf','cash_conversion','capex','fcf','fcf_margin']},
  dividends:{label:'分红与覆盖',columns:['dividend_amount','payout_pct','cash_conversion_5y','fcf_5y','paid_5y','dividend_coverage_5y']},
  leverage:{label:'资产负债',columns:['assets','liabilities','debt_ratio','equity','goodwill','goodwill_pct','current_ratio']},
  debt:{label:'债务结构',columns:['debt','short_loan','short_bonds','due','short_debt','long_loan','bonds','lease']},
  repayment:{label:'偿债能力',columns:['cash','restricted_cash','available_cash','short_debt_pct','net_debt','net_debt_adjusted','interest_coverage']},
  working:{label:'营运效率',columns:['receivables','receivables_days','inventory','inventory_days','cost','interest_expense']},
} as const
const labels:Record<string,string>={
  revenue:'营业收入',revenue_yoy:'营收同比',profit:'归母净利润',profit_yoy:'归母同比',adjusted_profit:'扣非归母',eps:'基本 EPS',
  gross_margin:'毛利率',net_margin:'净利率',roe:'ROE',roic:'ROIC 估算',capital:'期末投入资本',nopat:'税后经营利润估算',
  net_profit:'合并净利润',ocf:'经营现金流',cash_conversion:'净现比',capex:'资本开支',fcf:'自由现金流',fcf_margin:'自由现金流率',
  assets:'总资产',liabilities:'总负债',debt_ratio:'资产负债率',equity:'归母净资产',cash:'货币资金',debt:'主要债务',net_debt:'净债务',
  receivables:'应收账款',inventory:'存货',short_loan:'短期借款',due:'一年内到期非流动负债',interest_expense:'利息费用',interest_coverage:'利息保障倍数',
  adjusted_profit_yoy:'扣非同比',eps_yoy:'EPS 同比',incremental_roic:'五年增量回报',
  dividend_amount:'财年已派现',payout_pct:'派现率',cash_conversion_5y:'五年累计净现比',fcf_5y:'五年累计 FCF',
  paid_5y:'五年实际派现',dividend_coverage_5y:'五年分红覆盖',goodwill:'商誉',goodwill_pct:'商誉占净资产',current_ratio:'流动比率',
  short_debt:'短期债务',short_bonds:'短期应付债券',long_loan:'长期借款',bonds:'应付债券',lease:'租赁负债',
  restricted_cash:'受限资金',available_cash:'可用现金估算',short_debt_pct:'短债 / 可用现金',net_debt_adjusted:'剔除受限后净债务',
  receivables_days:'应收周转天数',inventory_days:'存货周转天数',cost:'营业成本',
}
const ratios=new Set(['gross_margin','net_margin','roe','roic','cash_conversion','fcf_margin','debt_ratio','cash_conversion_5y','incremental_roic'])
const unit=(k:string)=>ratios.has(k)||k.endsWith('_pct')||k.endsWith('_yoy')?'%':k==='eps'?'元':
  k.endsWith('_days')?'天':['interest_coverage','current_ratio','dividend_coverage_5y'].includes(k)?'倍':'亿元'
function amount(row:AnnualRow,k:string){
  const n=row[k]
  return typeof n==='number'?n/(unit(k)==='亿元'?1e8:1):null
}
function format(row:AnnualRow,k:string){
  const n=amount(row,k)
  return n===null?'—':num(n,k==='eps'?4:2)+(unit(k)==='亿元'?'':unit(k))
}
const group=ref<keyof typeof groups>('earnings'),metric=ref('profit')
const defaults={earnings:'profit',returns:'roe',cashflow:'fcf',dividends:'cash_conversion_5y',leverage:'debt_ratio',working:'receivables_days',debt:'debt',repayment:'interest_coverage'}
const columns=computed(()=>groups[group.value].columns)
const focus=ref(0)
watch([metric,()=>props.date],()=>{focus.value=0})
const selected=computed(()=>props.data.rows[focus.value]||props.data.rows[0])
const series=computed(()=>{
  const key=metric.value
  const values=props.data.rows.map(r=>amount(r,key))
  const valid=values.filter((v):v is number=>v!==null)
  const max=Math.max(0,...valid),min=Math.min(0,...valid),span=max-min||1
  const zero=-min/span*100
  const bars=values.map((n,i)=>({
    year:props.data.rows[i].period.slice(0,4),index:i,n,display:format(props.data.rows[i],key),
    height:Math.abs(n??0)/span*100,base:zero+Math.min(n??0,0)/span*100,
  })).reverse()
  return {bars,zero,valid:valid.length}
})
const growth=computed(()=>{
  const years=props.data.rows
  const key=metric.value
  if(years.length<2||!['revenue','profit','adjusted_profit','eps','net_profit','ocf','fcf','capital','nopat','assets','equity'].includes(key))return ''
  const a=amount(years.at(-1)!,key),b=amount(years[0],key)
  if(a==null||b==null||a<=0||b<=0||series.value.valid!==years.length)return ''
  return num((Math.pow(b/a,1/(years.length-1))-1)*100)+'%'
})
function choose(key:keyof typeof groups){
  group.value=key;metric.value=defaults[key]
}
function link(row:AnnualRow){return row.source&&/^https?:\/\//.test(row.source)?row.source:''}
const sourceNote=computed(()=>{
  const url=selected.value?.restricted_source
  return typeof url==='string'&&url.startsWith('https://')?url:''
})
const quality=computed(()=>{
  const rows=props.data.rows.filter(r=>r.pub)
  const count=(key:string,positive:boolean)=>{
    const vals=rows.map(row=>amount(row,key)).filter((v):v is number=>v!==null)
    return vals.length?vals.filter(v=>positive?v>0:v<0).length+' / '+vals.length:'—'
  }
  return [
    ['归母亏损年份',count('profit',false)],['自由现金流为正年份',count('fcf',true)],
    ['最近五年累计净现比',format(rows[0],'cash_conversion_5y')],['最近五年增量资本回报',format(rows[0],'incremental_roic')],
  ]
})
</script>
<template>
  <div class="stack financial">
    <section class="panel stack">
      <div class="edge">
        <div><h2>十年财务</h2>
          <p class="muted">{{date}} 收盘前可用 · 上市以来最近 {{data.count}} 份年报</p></div>
        <div class="inline"><button @click="$emit('liquidity')">偿债压力测试</button><button class="primary" @click="$emit('forecast')">测算买入价<Ico name="arrow"/></button></div>
      </div>
      <p v-if="!data.count" class="empty">截至所选日没有可用的上市后年报。可更换交易日或手动录入估值假设。</p>
      <template v-else>
        <div class="cols four highlights">
          <div v-for="[label,value] in quality" :key="label"><small>{{label}}</small><strong>{{value}}</strong></div>
        </div>
        <div role="group" aria-label="财务分组" class="inline categories">
          <button v-for="(g,key) in groups" :key="key" :aria-pressed="key===group" @click="choose(key)">{{g.label}}</button>
        </div>
        <div class="edge">
          <div>
            <div class="inline"><b>{{selected.period.slice(0,4)}} 年 · {{labels[metric]}}</b>
              <span class="big">{{format(selected,metric)}}<template v-if="unit(metric)==='亿元'&&amount(selected,metric)!==null"> 亿元</template></span>
            </div>
            <small v-if="growth">{{data.rows.at(-1)?.period.slice(0,4)}} 至 {{data.rows[0].period.slice(0,4)}} 年复合增速 {{growth}}</small>
          </div>
          <select aria-label="年报趋势指标" v-model="metric">
            <option v-for="k in columns" :key="k" :value="k">{{labels[k]}}</option>
          </select>
        </div>
        <div v-if="series.valid" class="plot" aria-label="按年度查看数值" role="group">
          <button class="bar" v-for="item in series.bars" :key="item.year" @click="focus=item.index"
            :aria-label="item.year+'年 '+labels[metric]+' '+item.display" :aria-pressed="focus===item.index"
            :title="item.year+' · '+item.display" @pointerenter="focus=item.index" @focus="focus=item.index">
            <span class="track">
              <span class="baseline" :style="{bottom:series.zero+'%'}"></span>
              <span v-if="item.n!==null" class="mark" :class="{negative:item.n<0}"
                :style="{bottom:item.base+'%',height:item.height+'%'}"></span>
              <span class="absent" v-else>—</span>
            </span>
            <small>{{item.year}}</small>
          </button>
        </div>
        <p v-else class="muted">所选区间缺少计算该指标所需的数据。</p>
        <div class="edge">
          <small>金额单位为亿元，基本 EPS 为元/股。选择列名切换趋势，横线表示缺少数据或不适用。年份统计只计有值年度。</small>
          <small v-if="selected.pub">{{selected.period.slice(0,4)}} 年数据采用时间 {{selected.pub}}
            <a v-if="link(selected)" :href="link(selected)" target="_blank" rel="noopener noreferrer">资料来源 ↗</a>
          </small>
        </div>
        <div v-if="selected.pub" class="proof">
          <template v-if="group==='returns'">
            <p>与五年前相比，税后经营利润变动 {{format(selected,'nopat_change_5y')}} 亿元，投入资本变动 {{format(selected,'capital_change_5y')}} 亿元。增量资本回报 {{format(selected,'incremental_roic')}}。</p>
          </template>
          <template v-else-if="group==='dividends'">
            <p>截至 {{selected.period.slice(0,4)}} 财年的五年累计经营净流入 {{format(selected,'ocf_5y')}} 亿元，合并净利润 {{format(selected,'net_profit_5y')}} 亿元。派现率按利润所属财年，五年覆盖按实际发放日。</p>
            <p v-if="selected.dividend_note" class="warn">{{selected.dividend_note}}</p>
          </template>
          <template v-else-if="group==='debt'||group==='repayment'">
            <p>按已列示科目合计，短债 {{format(selected,'short_debt')}} 亿元。{{selected.restricted_note||'本财年未核实受限金额，不把全部账面资金视为可用。'}}
              <a v-if="sourceNote" :href="sourceNote" target="_blank" rel="noopener noreferrer">核对年报附注 ↗</a></p>
          </template>
          <p v-else-if="group==='working'">应收周转按营业收入估算，存货周转按营业成本估算。均使用相邻两年期末余额的平均值和 365 天。</p>
          <p v-else-if="group==='cashflow'">自由现金流采用经营净流入减购建长期资产付现，包含扩产开支。净现比采用合并净利润，亏损或为零时不计算。</p>
          <p v-else-if="group==='leverage'">流动资产 {{format(selected,'current_assets')}} 亿元，流动负债 {{format(selected,'current_liabilities')}} 亿元。商誉占比的分母为合并净资产 {{format(selected,'total_equity')}} 亿元。</p>
          <p v-else>同比使用上年同一指标作分母，基期非正时留空。跨年度比较每股收益时，需核对股本变动和追溯调整。</p>
        </div>
        <div class="table-wrap">
          <table>
            <thead><tr><th>财年</th><th v-for="k in columns" :key="k">
              <button :aria-pressed="metric===k" @click="metric=k">{{labels[k]}}</button>
            </th></tr></thead>
            <tbody>
              <tr v-for="(row,i) in data.rows" :key="row.period" :class="{current:focus===i}">
                <td><button class="text" :aria-label="row.period.slice(0,4)+'年资料'" @click="focus=i">{{row.period.slice(0,4)}}</button></td>
                <td v-for="k in columns" :key="k" :class="{emphasis:metric===k,warn:(amount(row,k)??0)<0}">{{format(row,k)}}</td>
              </tr>
            </tbody>
          </table>
        </div>
        <p v-if="!data.rows.some(r=>r.revenue!=null)" class="notice">当前版本只包含财报摘要，可刷新行情补采年报明细。历史视图不会提前使用后续公布的数据。</p>
        <details>
          <summary>指标算法与数据范围</summary>
          <div class="definitions">
            <p>按所选日取最近十个已披露财年，最早从上市当年开始。无公告时刻时下一交易日才可采用。数据源快照采用公告和修订日期中的较晚值，历史视图可能因此缺少某些年份。</p>
            <p>营收及归母同比以相邻财年计算，基期非正时不显示。复合增速以首尾值和间隔年数计算，只在各年有值且两端为正时显示。</p>
            <p>毛利率为营业收入减营业成本后占营收的比例，净利率用合并净利润除以营业收入。ROE 为归母净利润除以期初期末平均归母权益，与公告加权平均口径可能有差异。</p>
            <p>ROIC 估算采用税后经营利润除以平均投入资本。投入资本为总权益加主要债务减货币资金。税后经营利润用利润总额加利息费用，再乘以一减实际所得税率。税前亏损、税率异常或缺少必要输入时留空。</p>
            <p>净现比为经营现金流净额除以正的合并净利润。自由现金流近似为经营现金流净额减购建长期资产支付的现金，未区分维持与扩张支出。自由现金流率为自由现金流除以营收。</p>
            <p>五年累计净现比按连续五年经营现金流合计除以合并净利润合计。利润合计非正或小于同期利润绝对值之和的 1% 时留空。五年分红覆盖为同期累计自由现金流除以按发放日归集的现金股利。多股类派息未核实或股利合计为零时不算覆盖倍数。</p>
            <p>五年增量资本回报为税后经营利润变动额除以投入资本变动额，比较本年与五年前。期初投入资本非正，或增量小于期初的 1% 时留空。两项 1% 均是避免分母接近零的试用规则。</p>
            <p>短期债务合计已列示的短期借款、短期应付债券与一年内到期非流动负债。可用现金估算为货币资金扣除已核实的受限额。派现率按所选日已实施的财年现金股利除以正的归母净利润。</p>
            <p>主要债务合计已列示的长短期借款、应付债券、短期应付债券、租赁负债和一年内到期的非流动负债，全部缺失时留空。部分科目缺漏可能低估债务。净债务再减货币资金。利息保障倍数按利润总额加利息费用后除以利息费用估算。</p>
          </div>
        </details>
      </template>
    </section>
  </div>
</template>
<style scoped>
.categories{gap:6px;border-bottom:1px solid var(--line);padding-bottom:14px}
.highlights>div{padding:11px 15px;background:#f3f7f3;border-radius:8px}
.highlights strong{display:block;font-size:20px;color:var(--sea);margin-top:3px}
.categories button{border:none;font-weight:500;color:var(--muted)}
.categories button[aria-pressed=true]{color:var(--sea);background:var(--light);font-weight:650}
.big{font-size:21px;color:var(--sea);font-weight:650}
.plot{display:flex;gap:0;padding:7px 0}
.bar{display:flex;flex:1;flex-direction:column;gap:9px;background:none;border:0;padding:5px 0}
.bar[aria-pressed=true]{background:#eef5ef}
.track{height:130px;width:100%;display:block;position:relative}
.mark,.baseline{display:block;position:absolute}
.baseline{left:0;width:100%;height:1px;background:var(--line)}
.mark{left:27%;width:46%;border-radius:3px;background:#82b7a0;min-height:2px}
.bar[aria-pressed=true] .mark{background:var(--sea)}
.mark.negative{background:#c28a46}
.bar[aria-pressed=true] .mark.negative{background:var(--warn)}
.absent{color:var(--muted);line-height:130px}
.current td{background:#f1f7f2}
td:first-child,th:first-child{position:sticky;left:0;background-color:white}
th:first-child{background:#f6f8f6}
.current td:first-child{background:#f1f7f2}
td,th{padding:8px 11px}
th button[aria-pressed=true]{color:var(--sea);font-weight:650;text-decoration:underline;text-underline-offset:4px}
.definitions{margin:12px 0 0;display:grid;gap:9px}
@media(max-width:600px){
 .categories button{padding-inline:7px;font-size:13px}
 .bar small{font-size:11px}
 .track{height:104px}
 td,th{padding:7px;font-size:12px}
 .plot{margin-inline:-5px}
}
@media(max-width:360px){.bar small{font-size:10px}}
</style>
