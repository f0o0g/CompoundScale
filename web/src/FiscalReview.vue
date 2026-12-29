<script setup lang="ts">
import {computed} from 'vue'
import {num} from './api'
import FiscalQuality from './FiscalQuality.vue'
import {methods,metrics,reviewInput,stages,units,windowName,type Archive,type Forecast,type ReviewInput} from './fiscal'
const props=defineProps<{archive:Archive;version:Forecast;note:ReviewInput}>()
defineEmits<{save:[]}>()
const review=computed(()=>props.archive.reviews.find(r=>r.id===props.version.id))
const missingSource=computed(()=>Object.keys(reviewInput(props.note).observed).length>0&&!props.note.source.trim())
</script>
<template>
  <section class="panel stack">
    <div class="edge"><h2>{{version.target_year}} 财年 · 预测复盘</h2><span v-if="review" class="tag">{{stages[review.stage]}} · {{review.status}}</span></div>
    <small>实绩资料截至 {{archive.as_of}} · 批次 {{archive.release_id}}</small>
    <template v-if="review">
      <p>年报首发　{{review.first_pub||'待披露'}}　派息　{{review.dividend_status}}</p>
      <small v-if="review.score_date">本阶段评分日 {{review.score_date}} · 批次 {{review.score_release_id}} · 仅计入该日该批次最后一次事前确认</small>
      <div class="table-wrap">
        <table aria-label="预测误差">
          <thead><tr><th>指标</th><th>实绩</th><th v-for="(label,k) in methods" :key="k">{{label}}误差</th><th>AI 较基线</th><th>人工较 AI</th></tr></thead>
          <tbody><tr v-for="(label,k) in metrics" :key="k">
            <th>{{label}}（{{units(k)}}）</th><td>{{num(review.actual?.[k],4)}}</td>
            <td v-for="(_,method) in methods" :key="method">{{num(review.errors[method]?.[k],4)}}</td>
            <td>{{num(review.paired[k]?.ai_minus_baseline,4)}}</td><td>{{num(review.paired[k]?.manual_minus_ai,4)}}</td>
          </tr></tbody>
        </table>
      </div>
      <small>误差为预测减实绩，净利率偏差单位为百分点。末两列比较绝对误差，负值表示减小。未披露、未兑现和样本不足均留缺。</small>
      <details v-if="review.revisions.length"><summary>更正与撤销 · 保留首发实绩</summary>
        <p v-for="r in review.revisions" :key="r.pub">{{r.pub}} · {{r.cancelled?'撤销':'更正'}}　营收 {{num(r.revenue,4)}} 亿元，合并净利 {{num(r.net_profit,4)}} 亿元，归母 {{num(r.profit,4)}} 亿元，EPS {{num(r.eps,4)}} 元/股　{{r.sources.join('、')}}</p>
      </details>
      <details>
        <summary>分行业与预测起点汇总</summary>
        <div class="table-wrap" v-if="archive.stats.length">
          <table><thead><tr><th>行业与起点</th><th>方法</th><th>指标</th><th>有效 / 候选</th><th>高估 / 低估</th><th>平均绝对误差</th><th>平均偏差</th><th>情景覆盖率（样本）</th><th>平均区间宽度</th></tr></thead>
            <tbody><tr v-for="(r,i) in archive.stats" :key="i">
              <th>{{r.industry}} · {{stages[r.stage]}}</th><td>{{methods[r.method]}}</td><td>{{r.label}}</td><td>{{r.count}} / {{r.total}}</td>
              <td>{{r.higher}} / {{r.lower}}</td><td>{{num(r.mae,4)}}</td><td>{{num(r.bias,4)}}</td><td>{{r.coverage==null?'—':num(r.coverage)+'%（'+r.range_count+'）'}}</td><td>{{num(r.width,4)}}</td>
            </tr></tbody>
          </table>
        </div>
        <p v-else>还没有可计分的事前留档。历史模拟和事后分析单列，不用于判断预测是否改善。</p>
      </details>
      <div class="proof" v-for="(row,i) in review.notes" :key="i">
        <small>{{row.saved_at}}</small><p>{{row.cause}}</p><p>{{row.lesson}}</p>
        <p v-if="row.source">本人核对依据　{{row.source}}</p>
        <p v-for="line in row.drivers?.filter(d=>d.observed!=null)" :key="line.key">
          {{line.label}}（{{line.unit}}）　预测 {{num(line.forecast,5)}}　核对值 {{num(line.observed,5)}}　差额 {{num(line.difference,5)}}
          <span v-if="line.revenue_effect!=null">　营收偏差贡献 {{num(line.revenue_effect,5)}} 亿元</span>
        </p>
      </div>
      <details v-if="review.drivers?.length">
        <summary>核对基准情景的偏差来源</summary>
        <p>量价、成本、所得税与少数股东损益按{{windowName(version.period)}}填写，股数和派息按全年填写。差额为预测减核对值。手填数据仅用于解释，不参与实绩评分。</p>
        <div class="cols">
          <label v-for="line in review.drivers" :key="line.key">{{line.label}}（{{line.unit}}）
            <input type="number" step="any" v-model.number="note.observed[line.key]" :placeholder="'预测 '+num(line.forecast,5)">
          </label>
        </div>
        <label>核对依据<input v-model.trim="note.source" placeholder="报告、披露日期与页表位置"></label>
      </details>
      <div class="cols">
        <label>偏差原因<textarea v-model="note.cause" placeholder="核对量价、成本、税费、归属、股数和派息"></textarea></label>
        <label>下次调整<textarea v-model="note.lesson"></textarea></label>
      </div>
      <p class="warn" v-if="missingSource">填写核对值后，请补充核对依据。</p>
      <button :disabled="missingSource||(!note.cause.trim()&&!note.lesson.trim())" @click="$emit('save')">追加复盘记录</button>
    </template>
    <p v-else class="warn">当前批次没有匹配的上市身份，无法核对实绩。</p>
    <FiscalQuality :report="archive.quality"/>
  </section>
</template>
