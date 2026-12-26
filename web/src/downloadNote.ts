export function downloadNote(filename:string,lines:string[]){
  const link=document.createElement('a')
  link.href=URL.createObjectURL(new Blob([lines.join('\n')],{type:'text/markdown;charset=utf-8'}))
  link.download=filename
  link.click()
  window.setTimeout(()=>URL.revokeObjectURL(link.href),1000)
}
