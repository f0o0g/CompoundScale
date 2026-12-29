<script setup lang="ts">
import {computed} from 'vue'
import {num} from './api'

interface Rate {count:number;total:number;pct:number|null}
interface Quality {
  plans:number;analyses:number;valid:number;confirmed:number;unknown_refs:number
  bad_refs:Rate;ai_missing:Rate;confirmed_missing:Rate;edited:Rate
  reviewed:number;timed:number;mean_seconds:number|null
  fees:{time:string;purpose:string;status:string;amount:number|null}[]
  settled:number;estimated:number;pending:number;mean_cost:number|null
}
const props=defineProps<{report:unknown}>()
const q=computed(()=>props.report as Quality|undefined)
const labels={
  bad_refs:'错误引用率',ai_missing:'AI 原稿缺失率',confirmed_missing:'确认稿缺失率',edited:'人工改写率'
}
</script>
<template>
  <details v-if="q">
    <summary>本证券的资料质量、审查和费用</summary>
    <div class="stack">
      <p>已留档检索建议 {{q.plans}} 份，分析原稿 {{q.analyses}} 份，其中 {{q.valid}} 份通过整稿校验。共保存预测 {{q.confirmed}} 版。</p>
      <div class="table-wrap">
        <table aria-label="本证券审查质量">
          <thead><tr><th>指标</th><th>计数 / 样本数</th><th>占比</th></tr></thead>
          <tbody><tr v-for="(label,k) in labels" :key="k">
            <th>{{label}}</th><td>{{q[k].count}} / {{q[k].total}}</td><td>{{q[k].pct==null?'—':num(q[k].pct)+'%'}}</td>
          </tr></tbody>
        </table>
      </div>
      <small>统计包含历史模拟，排除本地模拟请求。引用按建议和 PE 中逐条校验的引文统计，另有 {{q.unknown_refs}} 条缺校验标记。缺失率按每份基准情景的营收、两种净利润与净利率、EPS、A 股派现总额和 DPS 共八项计算。明确为零的值计为已填。</small>
      <p>平均审查间隔 {{q.mean_seconds==null?'—':num(q.mean_seconds/60)+' 分钟'}}，有完整时刻 {{q.timed}} / {{q.reviewed}} 份。</p>
      <small>每份 AI 原稿只取首次确认。改写率为改写项占已采纳或改写的有效数值建议的比例。审查间隔从原稿留档算到首次确认，包含离开页面的时间。</small>
      <p>真实请求 {{q.fees.length}} 次，已核账 {{q.settled}} 次，用量估算 {{q.estimated}} 次，待核账 {{q.pending}} 次。已核账请求平均费用 {{q.mean_cost==null?'—':num(q.mean_cost,6)+' 元'}}。</p>
      <div v-if="q.fees.length" class="table-wrap">
        <table aria-label="本证券单次请求费用">
          <thead><tr><th>发送时间</th><th>用途</th><th>核账状态</th><th>费用（元）</th></tr></thead>
          <tbody><tr v-for="(r,i) in q.fees" :key="i">
            <th>{{r.time}}</th><td>{{r.purpose==='plan'?'检索建议':'分析'}}</td>
            <td>{{r.status==='settled'?'已核账':r.status==='estimated'?'用量估算':'待核账'}}</td><td>{{num(r.amount,6)}}</td>
          </tr></tbody>
        </table>
      </div>
    </div>
  </details>
</template>
<style scoped>
summary+.stack{margin-top:14px}
</style>
