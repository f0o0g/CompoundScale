export const categories={learning:'价投学习',essay:'杂谈'} as const
export type Category=keyof typeof categories
export type NoteStatus='draft'|'published'
export interface Article {
  title:string
  category:Category
  format:'markdown'|'text'
  content:string
}
export interface Note extends Article {
  id:string
  version:number
  status:NoteStatus
  created_at:string
  updated_at:string
  published_at:string|null
  excerpt:string
}
export type Summary=Omit<Note,'content'>
export const limit=256*1024
export const defaultArticle=():Article=>({title:'',category:'learning',format:'markdown',content:''})
