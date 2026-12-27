<script setup lang="ts">
import {onMounted,ref,reactive} from 'vue'
import {api,errorText,num,timestamp,type Session,type Screen,type Budget,type Job} from './api'
import Integrations from './Integrations.vue'
defineProps<{session:Session;job:Job;data?:Screen;busy:boolean}>()
defineEmits<{refresh:[];manage:[];deepseek:[configured:boolean]}>()
const statuses:Record<string,string>={idle:'暂无任务',running:'采集中',failed:'更新失败',success:'已完成'}
const budget=ref<Budget>(),limit=ref<number|string>(''),message=ref(''),saving=ref(false)
const amounts=reactive<Record<string,number|string>>({})
async function update(action='read',id=''){
 if(saving.value)return
 saving.value=true;message.value=''
 try{
   if(action==='reconcile')await api('/budget/reconcile','POST',{request_id:id,actual:Number(amounts[id])})
   if(action==='save')await api('/budget','PUT',{limit:Number(limit.value)})
   budget.value=await api<Budget>('/budget')
   limit.value=budget.value.limit
   if(action!=='read')message.value='已保存'
 }catch(e){message.value=errorText(e)}finally{saving.value=false}
}
onMounted(()=>update())
</script>
<template>
  <div class="titlebar">
    <div><h1>设置与任务</h1><p class="muted">个人账号 · {{session.username}}</p></div>
    <button v-if="session.can_manage_notes" @click="$emit('manage')"><Ico name="notes"/>笔记管理<Ico name="next"/></button>
  </div>
  <Integrations v-if="session.username==='owner'" @deepseek="$emit('deepseek',$event)"/>
  <div class="split">
    <section class="panel stack">
      <div class="edge"><h2>行情采集</h2><span class="tag">{{statuses[job.status]||job.status}}</span></div>
      <dl>
        <dt>采集范围</dt><dd>{{job.scope==='pilot'?'试点样本':job.scope&&job.scope!=='sse_a'?job.scope:'沪市全部 A 股'}}</dd>
        <dt>任务时间</dt><dd>{{timestamp(job.updated_at)}}</dd>
        <dt>最后成功更新</dt><dd>{{timestamp(data?.updated_at)}}</dd>
        <dt>发布版本</dt><dd>{{data?.release_id||'—'}}</dd>
        <dt>最新行情日</dt><dd>{{data?.dates.at(-1)||'—'}}</dd>
        <dt>已发布名单</dt><dd>{{!data?'—':data.universe_kind==='sse_a'?data.roster_date+' · '+data.roster_count+' 家':'试点样本'}}</dd>
        <dt>筛选截止时间</dt><dd>{{timestamp(data?.cutoff_at)}}</dd>
      </dl>
      <p v-if="job.status==='running'&&job.progress" role="status" class="proof">{{job.progress}}</p>
      <p v-if="job.message" class="notice">{{job.message}}</p>
      <p v-if="job.watch_warning" class="notice">自选提醒更新未完成，打开「我的组合」时将重试。</p>
      <p>刷新默认采集沪市主板和科创板 A 股。历史行情与财务资料分批补充，缺失指标可在筛选页查看。行情刷新不会调用 DeepSeek。</p>
      <button @click="$emit('refresh')" :disabled="busy"><Ico name="refresh"/>{{busy?'正在更新…':'刷新行情'}}</button>
    </section>
    <section class="panel stack">
      <div class="edge"><h2>DeepSeek 月度预算</h2><span class="tag">{{session.deepseek_enabled?'已配置':'仅模拟'}}</span></div>
      <p role="status" v-if="message" class="notice">{{message}}</p>
      <template v-if="budget">
        <dl><dt>账期</dt><dd>{{budget.month}}</dd><dt>已使用</dt><dd>¥ {{num(budget.spent,4)}}</dd><dt>已预留</dt><dd>¥ {{num(budget.reserved,4)}}</dd><dt>可用余额</dt><dd>¥ {{num(budget.remaining,4)}}</dd></dl>
        <form class="inline" @submit.prevent="update('save')">
          <label>每月额度（元）<input type="number" v-model="limit" step=".01" min="0" required></label>
          <button class="primary" :disabled="saving">保存预算</button>
        </form>
        <small>仅控制本项目发出的请求，实际费用以平台账单为准。</small>
        <form class="stack" v-for="p in budget.pending" :key="p.request_id" @submit.prevent="update('reconcile',p.request_id)">
          <p>待核账 · {{p.request_id}}　预留 ¥ {{num(p.reserved,4)}}</p>
          <label>账单实际费用（元）<input v-model="amounts[p.request_id]" type="number" min="0" step="any" required></label>
          <button :disabled="saving">确认核账</button>
        </form>
      </template>
      <button v-else :disabled="saving" @click="update()">重新读取</button>
    </section>
  </div>
</template>
