<script setup lang="ts">
import {computed} from 'vue'
import {num} from './api'
import {labels,cases,suggestedPrices,type Prices,type Draft,type Context,type Valuation,type Analysis} from './fiscal'
const props=defineProps<{context:Context;draft:Draft;input:Prices;result?:Valuation;previous?:Valuation;ai?:Analysis;readonly:boolean}>()
const active=computed(()=>cases.filter(s=>props.draft.scenarios[s]))
const rates={return_pct:'目标年化回报',safety_pct:'安全边际',reduce_pct:'减仓年化门槛',exit_pct:'退出年化门槛'}
const outputs={target_price:'目标日卖价',buy_limit:'今日买入上限',reduce_price:'减仓复核价',exit_price:'退出复核价'}
const pe=computed(()=>props.ai?.pe)
const impact=computed(()=>props.result?.scenarios.base?.sensitivity)
const suggestions=computed(()=>props.ai?suggestedPrices(props.context,props.draft,props.ai,props.input):{})
</script>
<template>
  <section class="panel stack">
    <div class="edge"><h2>{{context.target_year}} 年预测 PE 与按日折现</h2><span class="tag">{{readonly?'只读回放':'试算 · 尚未确认 PE'}}</span></div>
    <p>估值日 {{context.date}} · A 股收盘 {{num(context.close)}} 元。只使用本财年的 EPS 和逐笔派息，其他年份的假设保持独立。</p>
    <p v-if="context.whole" class="muted">A+H 整体视角 · PE {{num(context.whole.pe)}} · PB {{num(context.whole.pb)}}　{{context.whole.reason}}</p>
    <p v-if="context.pe_history" class="muted">历史滚动 PE · 中位数 {{num(context.pe_history.median)}} 倍，四分位区间 {{num(context.pe_history.q25)}} 至 {{num(context.pe_history.q75)}} 倍。预测 PE 需另行判断。</p>
    <details v-if="pe">
      <summary>AI 建议 · {{num(pe.low)}} 至 {{num(pe.high)}} 倍，基准 {{num(pe.base)}} 倍{{pe.status==='valid'?'':' · 待核'}}</summary>
      <p>{{pe.reason}}</p><p>历史分布　{{pe.history}}</p><p>可比公司　{{pe.peers}}</p><p>盈利质量　{{pe.quality}}</p>
      <p>周期　{{pe.cycle}}</p><p>偏离原因　{{pe.deviation}}</p><p>口径差异　{{pe.differences}}</p>
      <p v-for="r in pe.refs" :key="r.id">{{r.id}}　{{r.quote}}</p>
      <p v-for="err in pe.errors" :key="err" class="warn">{{err}}</p>
      <button v-if="!readonly&&pe.status==='valid'" :disabled="!Object.keys(suggestions).length"
        @click="Object.assign(input.pe,suggestions)">用建议倍数试填空白项</button>
    </details>
    <fieldset class="stack" :disabled="readonly">
      <div class="cols four">
        <label v-for="s in active" :key="s">{{labels[s]}} PE（倍）<input type="number" min="0" step="any" v-model.number="input.pe[s]"></label>
        <label>目标日<input type="date" v-model="input.target_date"></label>
      </div>
      <div class="cols four">
        <label v-for="(label,k) in rates" :key="k">{{label}}（%）<input type="number" min="0" max="100" step="any" v-model.number="input[k]"></label>
      </div>
      <label>采用 PE 的理由<textarea rows="2" v-model="input.pe_reason" placeholder="结合盈利质量、周期、可比公司和证据口径说明"></textarea></label>
      <label class="check"><input type="checkbox" v-model="input.ex_dividend">目标价采用除息口径，持有期间取得权利的股息另按实际付款日计入</label>
    </fieldset>
    <template v-if="result">
      <div class="cols four prices">
        <div v-for="(label,k) in outputs" :key="k">
          <span>{{label}}（元）</span><strong>{{num(result[k])}}</strong>
          <small v-if="previous&&previous[k]!==result[k]">原 {{num(previous[k])}}</small>
        </div>
      </div>
      <p>持有 {{result.days??'—'}} 天 · 基准折后价 {{num(result.base_price)}} 元 · 悲观可接受价 {{num(result.bear_price)}} 元 · 当前折价 {{num(result.discount_pct)}}% · 当前年化回报 {{num(result.irr_pct)}}%</p>
      <div v-if="result.warnings.length" class="notice"><p v-for="warn in result.warnings" :key="warn">{{warn}}</p></div>
      <details>
        <summary>逐笔现金流与价格依据</summary>
        <p>目标日卖价 = 预测 EPS × 采用 PE。每笔现值 = 金额 ÷ (1 + 年化回报率) ^ (实际天数 ÷ 365)。今日买入上限取基准折后价、悲观现值二者较低者。</p>
        <p v-if="impact">单独调整一项时，基准折后价的变化为　EPS 增加 0.01 元，增加 {{num(impact.eps_cent,5)}} 元　PE 增加 1 倍，增加 {{num(impact.pe_turn,5)}} 元<span v-if="impact.dividend_pct!=null">　享有的每笔股息增加 1%，增加 {{num(impact.dividend_pct,5)}} 元</span>。</p>
        <div v-for="s in active" :key="s" class="flow">
          <b>{{labels[s]}} · 卖价 {{num(result.scenarios[s]?.target_price,4)}} 元</b>
          <p>卖价现值 {{num(result.scenarios[s]?.terminal_pv,4)}} 元　股息现值 {{num(result.scenarios[s]?.dividend_pv,4)}} 元</p>
          <p v-for="f in result.scenarios[s]?.flows" :key="f.id">
            {{f.id}} · {{f.pay_date||'日期待核'}}　{{num(f.dps,5)}} 元/股　{{f.reason}}　{{f.receivable?'售后应收':''}}
            <span v-if="f.included">现值 {{num(f.pv,5)}} 元</span>
          </p>
        </div>
      </details>
    </template>
  </section>
</template>
<style scoped>
.prices{background:var(--deep);border-radius:10px;padding:18px;color:#d8f2e6}
.prices small{color:#bcd4c9}
.prices strong{display:block;color:white;font-size:24px}
.flow{border-top:1px solid var(--line);padding-top:10px;margin-top:10px}
details p{margin-top:7px}
@media(max-width:530px){.prices{font-size:12px;padding:12px}.prices strong{font-size:20px}}
</style>
