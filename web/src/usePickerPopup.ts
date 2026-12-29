import {onUnmounted,ref,type Ref} from 'vue'

// Date and reporting-period controls share viewport placement and dismissal.
export function usePickerPopup(root:Ref<HTMLElement|undefined>,trigger:Ref<HTMLButtonElement|undefined>,popup:Ref<HTMLElement|undefined>){
  const opened=ref(false)
  function position(){
    const panel=popup.value,button=trigger.value
    if(!panel||!button||!root.value)return
    const anchor=button.getBoundingClientRect(),box=root.value.getBoundingClientRect()
    const margin=8,w=panel.offsetWidth,h=panel.offsetHeight
    const left=Math.max(margin,Math.min(anchor.left+(anchor.width-w)/2,document.documentElement.clientWidth-w-margin))
    const below=anchor.bottom+7,above=anchor.top-7-h
    const top=below+h<=window.innerHeight-margin?below:above>=margin?above:Math.max(margin,window.innerHeight-h-margin)
    panel.style.left=left-box.left+'px'
    panel.style.top=top-box.top+'px'
  }
  function outside(event:Event){
    if(!root.value?.contains(event.target as Node))close()
  }
  function close(focus=false){
    if(!opened.value)return
    opened.value=false
    document.removeEventListener('pointerdown',outside,true)
    document.removeEventListener('focusin',outside,true)
    window.removeEventListener('resize',position)
    if(focus)trigger.value?.focus({preventScroll:true})
  }
  function show(){
    opened.value=true
    document.addEventListener('pointerdown',outside,true)
    document.addEventListener('focusin',outside,true)
    window.addEventListener('resize',position)
  }
  onUnmounted(()=>close())
  return {opened,position,show,close}
}
