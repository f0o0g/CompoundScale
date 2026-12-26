export const methodNames={
  yield:'目标股息率', pe:'正常化 PE', ddm:'股息折现 DDM',
  fcfe:'股权现金流 FCFE', pb:'PB–ROE', justified:'稳态合理 PE',
} as const
export type MethodKey=keyof typeof methodNames
export const methodKeys=Object.keys(methodNames) as MethodKey[]
export type Entry=number|''
interface Flows {flows:Entry[];growth_pct:Entry}
export interface MethodsState {
  enabled:Record<MethodKey,boolean>
  yield:{dps:Entry;yield_pct:Entry}
  pe:{eps:Entry;pe:Entry}
  ddm:Flows
  fcfe:Flows
  pb:{bvps:Entry;roe_pct:Entry;growth_pct:Entry}
  justified:{eps:Entry;payout_pct:Entry;growth_pct:Entry}
}

// Empty overrides for dividends, EPS and PE follow the main assumptions.
// Preserve all twenty slots when the user temporarily shortens the horizon.
export function initialMethods(example:boolean):MethodsState{
  return {
    enabled:{yield:true,pe:true,ddm:true,fcfe:example,pb:example,justified:example},
    yield:{dps:'',yield_pct:5},
    pe:{eps:'',pe:''},
    ddm:{flows:Array(20).fill(''),growth_pct:example?3:0},
    fcfe:{flows:Array(20).fill(example?1.2:''),growth_pct:example?3:0},
    pb:{bvps:example?10:'',roe_pct:example?14:'',growth_pct:example?3:0},
    justified:{eps:'',payout_pct:example?80:'',growth_pct:example?3:0},
  }
}

// Saved drafts may be incomplete or contain an out-of-range assumption.
// Check their structure here and report financial constraints in the editor.
export function validateMethods(v:unknown):v is MethodsState{
  const record=(x:unknown):x is Record<string,unknown>=>!!x&&typeof x==='object'&&!Array.isArray(x)
  const entry=(x:unknown)=>x===''||typeof x==='number'&&Number.isFinite(x)
  if(!record(v)||Object.keys(v).length!==methodKeys.length+1)return false
  const flags=v.enabled
  if(!record(flags)||Object.keys(flags).length!==methodKeys.length||!methodKeys.every(k=>typeof flags[k]==='boolean'))return false
  const shape=initialMethods(false)
  return methodKeys.every(k=>{
    const item=v[k]
    const fields=Object.keys(shape[k])
    return record(item)&&Object.keys(item).length===fields.length&&fields.every(field=>{
      const value=item[field]
      return field==='flows'?Array.isArray(value)&&value.length===20&&value.every(entry):entry(value)
    })
  })
}
