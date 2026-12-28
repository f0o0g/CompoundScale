export interface Lens {
  id:string;name:string;focus:string;content:string;version:number;questions:string[];kind:'lens'
}
export interface DocumentInfo {
  id:string;version?:number;filename:string;count:number;status:string;warning?:string
  parts?:{index:number;label:string;text:string}[]
}
export interface FinancialCard {
  id:string;title:string;body:string;source:string;pub:string;period:string;tags:string[]
}
export interface EvidenceSet {
  code:string;name:string;date:string;dates:string[];release_id:string;cards:FinancialCard[]
}
export interface Argument {
  side:'support'|'against'|'unknown';point:string;evidence_id:string;quote:string;verify:string
}
export const stances={unknown:'证据不足',watch:'继续观察',retain:'保留原判断',reject:'否定原判断'}
export const checks={pending:'待核对',agree:'认同',disagree:'有异议',insufficient:'依据不足'}
export const sides={support:'支持',against:'反对',unknown:'待查'}
export interface Verdict {
  revision:number;saved_at?:string;conclusion:string;next:string
  stance:keyof typeof stances;checks:(keyof typeof checks)[]
}
export interface Selection {id:string;all?:boolean;indices?:number[]}
export interface Preview {
  fingerprint:string;prompt:string;estimate:number;remaining:number;mode:string
  selection:{selections:Selection[]}
}
export interface StudyRow {
  kind:'lens';id:string;name:string;code:string;cutoff:string;skill_id:string;skill_name:string
  skill_version:number;created_at:string;status:string;parent_id:string;mode?:string;stance?:keyof typeof stances
}
export interface Study extends StudyRow {
  release_id:string;thesis:string;cards:FinancialCard[];preview?:Preview;request_id?:string
  evidence:{id:string;title:string;text:string;source:string}[]
  analysis:string;arguments:Argument[];questions:string[];analyzed_at:string
  verdict?:Verdict;verdict_history?:Verdict[]
}
