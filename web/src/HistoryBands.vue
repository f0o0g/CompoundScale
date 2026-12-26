<script setup lang="ts">
import {computed,ref} from 'vue'
import {metrics,names,type Percentiles,type Basis,type Key} from './api'
import {show} from './forecast'
const props=defineProps<{data:Percentiles;date:string}>()
defineEmits<{use:[pe:number]}>()
const lens=ref<Basis>('rolling')
const windows={'1':'近 1 年','3':'近 3 年','5':'近 5 年',all:'全部可用'}
const period=ref<keyof typeof windows>('5')
const slice=computed(()=>props.data[lens.value][period.value])
const unit=(k:Key)=>k==='yield'?'%':' 倍'
</script>
<template>
  <section class="stack panel bands">
    <div class="edge">
      <div><h2>个股历史分位</h2>
        <small>{{slice.start||'无可用起点'}} 至 {{date}} · {{slice.days}} 个交易日 · A 股视角</small></div>
      <div class="inline">
        <div class="toggle" role="group" aria-label="历史估值口径">
          <button :aria-pressed="lens==='rolling'" @click="lens='rolling'">滚动</button>
          <button :aria-pressed="lens==='annual'" @click="lens='annual'">年报</button>
        </div>
        <select v-model="period" aria-label="历史分位区间"><option v-for="(name,key) in windows" :key="key" :value="key">{{name}}</option></select>
      </div>
    </div>
    <div class="bands-grid">
      <div v-for="k in metrics" :key="k" class="band stack">
        <div class="edge"><b>{{names[k]}}</b><small>有效 {{slice[k].count}} / {{slice.days}} 日</small></div>
        <div class="edge"><strong>{{show(slice[k].current,unit(k))}}</strong><span>分位 {{show(slice[k].rank_pct,'%')}}</span></div>
        <div class="range"><i v-if="slice[k].rank_pct!=null" :style="{left:slice[k].rank_pct+'%'}"></i></div>
        <div class="quartiles">
          <div v-for="(label,id) in {q25:'25% 分位',median:'中位数',q75:'75% 分位'}" :key="id">
            <small>{{label}}</small><b>{{show(slice[k][id],unit(k))}}</b>
          </div>
        </div>
      </div>
    </div>
    <div class="edge">
      <small>横轴为 0% 至 100% 的样本分位。历史分位仅描述过去，不能直接代表合理估值。</small>
      <button :disabled="slice.pe.median==null" @click="slice.pe.median!=null&&$emit('use',slice.pe.median)">将 PE 中位数填入末年假设</button>
    </div>
    <details><summary>分位计算和样本范围</summary>
      <p>只看选定交易日及以前的数据。PE、PB 仅计正数，股息率包含零。当前分位按低于当日值的天数加上相同天数的一半，再除以有效天数。四分位数用排序后的相邻值线性插值。所选日缺数时保留历史分布，当前值及分位留空。</p>
      <p>起点受上市日和已采集行情范围限制。日线短、缺值多或盈利波动大时，分位代表性较弱。</p>
    </details>
  </section>
</template>
<style scoped>
.toggle{width:146px;margin:0}
.bands-grid{display:grid;grid-template-columns:repeat(3,minmax(0,1fr));gap:16px}
.band{background:#f4f7f4;border-radius:10px;padding:18px;gap:14px}
.band strong{font-size:24px;color:var(--sea)}
.range{height:8px;border-radius:7px;background:linear-gradient(to right,#cfded3 25%,#94bba7 25% 75%,#cfded3 75%);position:relative}
.range i{position:absolute;top:50%;width:16px;height:16px;border:2px solid white;box-shadow:0 0 0 1px var(--sea);background:var(--sea);transform:translate(-50%,-50%);border-radius:50%}
.quartiles{display:flex;justify-content:space-around;text-align:center}
.quartiles b{display:block}
.bands p{margin-top:9px}
@media(max-width:925px){.bands-grid{grid-template-columns:100%}.band{padding:14px}.toggle{width:125px}}
</style>
