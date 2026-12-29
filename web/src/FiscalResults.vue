<script setup lang="ts">
import {computed} from 'vue'
import {num} from './api'
import {cases,labels,metrics,units,windowName,type Results,type Context} from './fiscal'
const props=defineProps<{context:Context;result:Results;previous?:Results}>()
const active=computed(()=>cases.filter(s=>props.result.scenarios[s]))
const bridge={sustainable_profit:'上年可持续归母利润',recurring_change:'经常性归母变化',one_off_change:'一次性损益变化',
  volume_effect:'销量影响',price_effect:'售价影响',other_revenue_change:'其他营收变化',cost_change:'营业成本变化',
  revenue_change:'营业收入变化',net_profit_change:'合并净利变化',profit_change:'归母净利变化'}
const remaining={revenue:'营业收入',cost:'营业成本',gross:'毛利',pretax:'税前利润',tax:'所得税',net_profit:'合并净利润',profit:'归母净利润'}
</script>
<template>
  <section class="panel stack">
    <div class="edge"><h2>{{context.target_year}} 年度预测</h2><small>{{result.formula}} · — 表示缺失或不适用</small></div>
    <div class="table-wrap">
      <table aria-label="单财年预测结果">
        <thead><tr><th>指标</th><th>{{context.period.endsWith('12-31')?'上年':'累计'}}</th>
          <th>简单基线</th><th v-for="s in active" :key="s">{{labels[s]}}</th></tr></thead>
        <tbody>
          <tr v-for="(label,key) in metrics" :key="key">
            <th>{{label}}（{{units(key)}}）</th><td>{{num(context.actual[key],4)}}</td><td>{{num(context.baseline[key],4)}}</td>
            <td v-for="s in active" :key="s" :class="{emphasis:s==='base'}">
              {{num(result.scenarios[s]?.[key],4)}}
              <small v-if="previous?.scenarios[s]&&previous.scenarios[s]?.[key]!==result.scenarios[s]?.[key]">原 {{num(previous.scenarios[s]?.[key],4)}}</small>
            </td>
          </tr>
        </tbody>
      </table>
    </div>
    <small>全年净利率以全年利润除以全年营收。简单基线采用上年持平，季报起点采用本年累计加上年同期剩余部分。</small>
    <template v-for="s in active" :key="s">
      <details v-for="r in [result.scenarios[s]!]" :key="s">
        <summary>{{labels[s]}} · 查看计算过程及 {{r.warnings.length}} 条提示</summary>
        <p v-for="warn in r.warnings" :key="warn" class="warn">{{warn}}</p>
        <div class="split">
          <div>
            <b>{{windowName(context.period)}} · 亿元</b>
            <dl>
              <template v-for="(label,k) in remaining" :key="k"><dt>{{label}}</dt><dd>{{num(r.remaining?.[k],4)}}</dd></template>
              <template v-for="line in r.operations?.lines" :key="line.label"><dt>{{line.label}}（{{line.unit}}）</dt><dd>{{num(line.value,4)}}</dd></template>
            </dl>
          </div>
          <div>
            <b>每股收益及分红</b>
            <dl>
              <dt>加权平均普通股数（亿股）</dt><dd>{{num(r.weighted_shares,5)}}</dd>
              <dt>公式 EPS（元/股）</dt><dd>{{num(r.eps_formula,5)}}</dd>
              <dt>采用值与公式差额（元/股）</dt><dd>{{num(r.eps_delta,5)}}</dd>
              <dt>公司分红合计（亿元）</dt><dd>{{num(r.company_cash,4)}}</dd>
              <dt>分红前可用现金（亿元）</dt><dd>{{num(r.cash_review?.available)}}</dd>
              <dt>分红后余缺（亿元）</dt><dd>{{num(r.cash_review?.surplus)}}</dd>
              <dt>分红率（%）</dt><dd>{{num(r.cash_review?.payout_pct)}}</dd>
              <dt>较历史变化（百分点）</dt><dd>{{num(r.cash_review?.payout_delta)}}</dd>
            </dl>
            <p v-for="change in r.share_changes" :key="change.date">{{change.date}}　{{change.days}} 天，计入 {{num(change.weighted_delta,6)}} 亿股</p>
          </div>
          <dl v-if="r.bridge">
            <template v-for="(label,k) in bridge" :key="k"><dt>{{label}}（亿元）</dt><dd>{{num(r.bridge[k],4)}}</dd></template>
          </dl>
        </div>
        <p v-for="cash in r.dividends" :key="cash.id+cash.share_class">{{cash.share_class}} 股 · {{cash.id}}　{{num(Number(cash.amount??NaN),4)}} 亿元 ÷ {{num(Number(cash.shares_yi??NaN),4)}} 亿股 = {{num(cash.dps,5)}} 元/股</p>
        <small>公式 EPS =（全年归母净利润 − 优先分配等）÷ 加权平均普通股数</small>
      </details>
    </template>
  </section>
</template>
<style scoped>
td small{display:block}
.split{margin:12px 0}
dl{margin:10px 0;grid-template-columns:minmax(0,1fr) auto}
p{margin-block:6px}
@media(max-width:580px){table{font-size:12px}th:first-child{position:sticky;left:0;white-space:normal;min-width:82px}}
</style>
