<script setup lang="ts">
import {computed} from 'vue'
import {categories,type Article} from './notes'
const props=defineProps<{article:Article;date?:string|null}>()

// Present a small Markdown subset with Vue text nodes only. No embedded HTML,
// images, or other resources from the file are loaded by the reader.
type Block={tag:'p'|'h2'|'h3'|'blockquote'|'ul'|'ol';lines:string[]}
const blocks=computed(()=>{
  const result:Block[]=[]
  if(props.article.format==='text')return result
  let current:Block|undefined
  for(const line of props.article.content.split(/\r\n?|\n/)){
    if(!line.trim()){current=undefined;continue}
    const part=/^(#{1,6}|>|[-+*]|\d+\.)[ \t]+(.+)$/.exec(line)
    const marker=part?.[1]||''
    const tag:Block['tag']=marker.startsWith('#')?(marker.length<3?'h2':'h3'):
      marker==='>'?'blockquote':/^\d/.test(marker)?'ol':marker?'ul':'p'
    if(!current||current.tag!==tag||tag==='h2'||tag==='h3'){
      current={tag,lines:[]}
      result.push(current)
    }
    current.lines.push(part?.[2]||line)
  }
  return result
})
function spans(text:string){
  return text.split(/(\*\*[^*\n]+\*\*)/).filter(Boolean).map(value=>{
    const bold=value.startsWith('**')&&value.endsWith('**')&&value.length>4
    return {bold,value:bold?value.slice(2,-2):value}
  })
}
</script>
<template>
  <article class="panel paper">
    <header>
      <div class="inline"><span class="tag">{{categories[article.category]}}</span><small>{{date?.slice(0,10)||'文章预览'}}</small></div>
      <h1>{{article.title.trim()||'未命名笔记'}}</h1>
    </header>
    <div v-if="article.format==='text'" class="plain">{{article.content}}</div>
    <template v-else>
      <component v-for="(block,i) in blocks" :is="block.tag" :key="i">
        <component v-for="(line,j) in block.lines" :key="j" :is="block.tag==='ul'||block.tag==='ol'?'li':'span'">
          <component v-for="(part,k) in spans(line)" :key="k" :is="part.bold?'strong':'span'">{{part.value}}</component>
        </component>
      </component>
    </template>
  </article>
</template>
<style scoped>
.paper{max-width:860px;margin:auto;padding:clamp(22px,5vw,68px);font-size:16px;line-height:2;overflow-wrap:anywhere;color:#263f39}
.paper header{border-bottom:1px solid var(--line);padding-bottom:25px;margin-bottom:28px}
.paper h1{font:600 clamp(24px,3vw,34px)/1.5 "Songti SC",STSong,SimSun,serif;margin-top:15px;color:var(--deep)}
.paper :is(h2,h3){font-weight:650;margin:1.45em 0 .55em;line-height:1.55;color:var(--deep)}
.paper h2{font-size:21px}
.paper h3{font-size:18px}
.paper p{margin-bottom:1em}
.paper :is(p,h2,h3,blockquote)>span{display:block}
.paper :is(ul,ol){padding-left:1.45em}
.paper blockquote{margin:1.5em 0;padding:12px 20px;border-left:3px solid #78a98e;background:#f4f8f3;color:#425c51}
.plain,.paper p{white-space:pre-wrap}
</style>
