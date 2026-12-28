// All comparisons use ISO calendar dates. Never use the browser time zone or
// assume a weekday has data for a particular security and release.
export function tradingDays(dates:readonly string[]){
  const days=[...new Set(dates)].sort()
  const byMonth=new Map<string,string[]>()
  for(const day of days){
    const month=day.slice(0,7)
    if(!byMonth.has(month))byMonth.set(month,[])
    byMonth.get(month)!.push(day)
  }
  const months=[...byMonth.keys()]
  const years=[...new Set(months.map(m=>m.slice(0,4)))].reverse()
  return {days,byMonth,months,years}
}

export function daysOfMonth(month:string){
  if(!month)return []
  const [year,m]=month.split('-').map(Number)
  const count=new Date(Date.UTC(year,m,0)).getUTCDate()
  const offset=(new Date(Date.UTC(year,m-1,1)).getUTCDay()+6)%7
  return Array.from({length:count},(_,i)=>({
    date:month+'-'+String(i+1).padStart(2,'0'),day:i+1,column:(offset+i)%7+1
  }))
}

export function nearestDate(dates:string[],target:string){
  const next=dates.findIndex(d=>d>=target)
  if(next===-1)return dates.at(-1)||''
  if(next===0)return dates[0]
  const stamp=Date.parse(target)
  return stamp-Date.parse(dates[next-1])<=Date.parse(dates[next])-stamp?dates[next-1]:dates[next]
}

export function dayInPeriod(calendar:ReturnType<typeof tradingDays>,current:string,period:string){
  const target=period+current.slice(period.length)
  // When changing only the year, keep the displayed month if it has any sessions.
  const sameMonth=calendar.byMonth.get(target.slice(0,7))
  if(sameMonth)return nearestDate(sameMonth,target)
  if(period.length!==4)return ''
  return nearestDate(calendar.days.filter(d=>d.startsWith(period)),target)
}

export function shiftWeek(days:string[],current:string,direction:1|-1){
  const target=new Date(Date.parse(current)+direction*7*86400000).toISOString().slice(0,10)
  const choices=days.filter(d=>direction===1?d>current:d<current)
  return nearestDate(choices,target)||current
}
