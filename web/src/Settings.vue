<script setup lang="ts">
import {onMounted,ref,reactive} from 'vue'
import {api,errorText,num,type Session,type Screen,type Budget,type Job} from './api'
import Integrations from './Integrations.vue'
import UpdateConsole from './UpdateConsole.vue'
import LocalBackup from './LocalBackup.vue'
import SourceTrial from './SourceTrial.vue'
defineProps<{session:Session;job:Job;data?:Screen;busy:boolean}>()
defineEmits<{refresh:[];retry:[id:string];manage:[];deepseek:[configured:boolean]}>()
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
  <UpdateConsole :job="job" :busy="busy" :data="data" :recovery="session.recovery" @refresh="$emit('refresh')" @retry="$emit('retry',$event)"/>
  <LocalBackup v-if="session.username==='owner'" :busy="busy||job.status==='running'" :recovery="session.recovery"/>
  <SourceTrial v-if="session.username==='owner'" :job="job"/>
  <Integrations v-if="session.username==='owner'&&!session.recovery" @deepseek="$emit('deepseek',$event)"/>
  <div class="panel stack">
      <div class="edge"><h2>DeepSeek 月度预算</h2><span class="tag">{{session.recovery?'隔离恢复 · 只读':session.deepseek_enabled?'已配置':'仅模拟'}}</span></div>
      <p role="status" v-if="message" class="notice">{{message}}</p>
      <template v-if="budget">
        <dl class="budget"><dt>账期</dt><dd>{{budget.month}}</dd><dt>已使用</dt><dd>¥ {{num(budget.spent,4)}}</dd><dt>已预留</dt><dd>¥ {{num(budget.reserved,4)}}</dd><dt>可用余额</dt><dd>¥ {{num(budget.remaining,4)}}</dd></dl>
        <form v-if="!session.recovery" class="inline" @submit.prevent="update('save')">
          <label>每月额度（元）<input type="number" v-model="limit" step=".01" min="0" required></label>
          <button class="primary" :disabled="saving">保存预算</button>
        </form>
        <small>仅控制本项目发出的请求，实际费用以平台账单为准。</small>
        <form class="stack" v-for="p in budget.pending" :key="p.request_id" @submit.prevent="update('reconcile',p.request_id)">
          <p>待核账 · {{p.request_id}}　预留 ¥ {{num(p.reserved,4)}}</p>
          <label v-if="!session.recovery">账单实际费用（元）<input v-model="amounts[p.request_id]" type="number" min="0" step="any" required></label>
          <button v-if="!session.recovery" :disabled="saving">确认核账</button>
        </form>
      </template>
      <button v-else :disabled="saving" @click="update()">重新读取</button>
  </div>
</template>
<style scoped>
@media(min-width:900px){
 .budget{grid-template-columns:repeat(4,auto 1fr)}
 .budget dd{text-align:left}
}
</style>
