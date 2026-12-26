<script setup lang="ts">
defineProps<{name:string}>()
const icons:Record<string,string> = {
  screen:'M3 4h18M5 10h14M7 16h10M10 21h4',
  portfolio:'M3 7h18v13H3zM8 7V4h8v3M3 12q9 3 18 0M12 12v3',
  star:'M12 2.5l3 6 6.7 1-4.9 4.7 1.2 6.6-6-3.1-6 3.1 1.2-6.6-4.9-4.7 6.7-1z',
  bell:'M5 10a7 7 0 0 1 14 0v3l2 4H3l2-4zM10 20q2 3 4 0',
  book:'M12 5Q6 2 2 5v15q4-3 10 0 6-3 10 0V5q-4-3-10 0v15',
  notes:'M6 3h13a1 1 0 0 1 1 1v16a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V4a1 1 0 0 1 1-1zM3 7h4m-4 5h4m-4 5h4m4-9h5m-5 4h4',
  gear:'M4 5h16M4 12h16M4 19h16M9 2v6M16 9v6M7 16v6',
  exit:'M10 4H4v16h6m-1-8h12m-5-5 5 5-5 5',
  search:'M18 10a7 7 0 1 1-14 0 7 7 0 1 1 14 0zm-2 5 6 6',
  refresh:'M3 12a9 9 0 0 1 16-5l2 2V3m0 6h-6m6 3a9 9 0 0 1-16 5l-2-2v6m0-6h6',
  arrow:'M4 12h16m-7-7 7 7-7 7',back:'M20 12H4m7 7-7-7 7-7',
  next:'M9 5l7 7-7 7',prev:'M15 5l-7 7 7 7',down:'M5 9l7 7 7-7',
  chart:'M2 19h20M4 15l6-6 4 4 6-9',
  sort:'M8 19V5M4 9l4-4 4 4m4-4v14m4-4-4 4-4-4',
  date:'M3 5h18v16H3zM7 3v4m10-4v4M3 10h18',
  close:'M6 6l12 12M6 18 18 6',
  lock:'M5 10h14v11H5zM8 10V7a4 4 0 0 1 8 0v3m-4 4v3',
  upload:'M12 16V3m-6 6 6-6 6 6M3 15v6h18v-6',
  plus:'M12 4v16M4 12h16',
  check:'M4 12l6 6L20 6',
  info:'M22 12a10 10 0 1 1-20 0 10 10 0 1 1 20 0M12 16v-4m0-4h.01',
}
</script>
<template><svg class="ico" viewBox="0 0 24 24" aria-hidden="true" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path :d="icons[name]" /></svg></template>
