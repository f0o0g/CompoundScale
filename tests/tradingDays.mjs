// node --experimental-strip-types --test tests/tradingDays.mjs
import {test} from 'node:test'
import assert from 'node:assert/strict'
import {tradingDays,daysOfMonth,nearestDate,dayInPeriod,shiftWeek} from '../web/src/tradingDays.ts'

test('order, duplicates and missing months follow the supplied trading days',()=>{
  const input=['2026-04-01','2025-12-31','2026-04-01','2026-01-05']
  const {days,months,years,byMonth}=tradingDays(input)
  assert.deepEqual(days,['2025-12-31','2026-01-05','2026-04-01'])
  assert.deepEqual(years,['2026','2025'])
  assert.deepEqual(months,['2025-12','2026-01','2026-04'])
  assert.deepEqual(byMonth.get('2026-01'),['2026-01-05'])
  assert.equal(input.length,4)
  assert.equal(tradingDays([]).months.length,0)
})

test('calendar uses Monday first and includes leap days in any browser time zone',()=>{
  assert.deepEqual(daysOfMonth('2024-02').at(-1),{date:'2024-02-29',day:29,column:4})
  assert.equal(daysOfMonth('2025-02').length,28)
  assert.equal(daysOfMonth('2026-02')[0].column,7)
  assert.equal(daysOfMonth('2026-06')[0].column,1)
  assert.equal(daysOfMonth('2026-12').length,31)
})

test('month jumps choose a real session for missing days or short months',()=>{
  const days=['2025-02-03','2025-02-06','2025-02-28']
  assert.equal(nearestDate(days,'2025-02-01'),days[0])
  assert.equal(nearestDate(days,'2025-02-05'),days[1])
  assert.equal(nearestDate(days,'2025-02-31'),days[2])
  assert.equal(nearestDate([],'2025-02-01'),'')
})

test('changing the year keeps the month even if a neighbouring month is closer',()=>{
  const calendar=tradingDays(['2025-07-31','2025-08-04','2025-08-29','2025-09-01','2026-08-31'])
  assert.equal(dayInPeriod(calendar,'2026-08-31','2025'),'2025-08-29')
  assert.equal(dayInPeriod(calendar,'2024-08-01','2025'),'2025-08-04')
  assert.equal(dayInPeriod(calendar,'2025-09-01','2025-08'),'2025-08-04')
})

test('leap day and empty months stay in the selected year',()=>{
  const calendar=tradingDays(['2024-02-29','2025-02-28','2025-03-03','2026-01-02'])
  assert.equal(dayInPeriod(calendar,'2024-02-29','2025'),'2025-02-28')
  assert.equal(dayInPeriod(calendar,'2025-02-28','2026'),'2026-01-02')
  assert.equal(dayInPeriod(calendar,'2024-12-31','2025'),'2025-03-03')
  assert.equal(dayInPeriod(calendar,'2025-02-28','2027'),'')
})

test('week navigation crosses gaps and stops at the first and last session',()=>{
  const days=['2025-12-26','2025-12-31','2026-01-05','2026-01-07','2026-01-30']
  assert.equal(shiftWeek(days,days[0],-1),days[0])
  assert.equal(shiftWeek(days,days[1],1),days[3])
  assert.equal(shiftWeek(days,days[3],-1),days[1])
  assert.equal(shiftWeek(days,days[3],1),days[4])
  assert.equal(shiftWeek(days,days[4],1),days[4])
})
