// Use the same per-command trials as the README. Never compare different edits.
import { readFileSync } from 'node:fs'
import assert from 'node:assert/strict'

function report(file) {
  return JSON.parse(readFileSync(new URL('../results/' + file + '.json', import.meta.url), 'utf8'))
}

const workflows = report('workflows')
const highlight = report('bench')
const smart = report('smart')
const uhd = report('uhd')
const hour = workflows.hour.jobs
const batch = workflows.batch.jobs
const cut = smart['cut.mp4'].engines
const fourK = uhd['uhd.mp4'].engines
const long = highlight.jobs.long
const { first, changed, fresh_changed: fresh } = workflows.revisions

for (const source of [highlight, smart, uhd]) assert.equal(source.chip, workflows.chip)
assert.deepEqual(changed.frames, fresh.frames)
assert.equal(changed.frames.length, 20)
assert.equal(changed.frames[9][0] - first.frames[9][0], 16)

function measure(job, key) {
  const samples = job.samples ?? job.trials
  const sorted = samples.map(x => x[key]).sort((a, b) => a - b)
  const result = sorted[(samples.length - 1) / 2]
  assert.ok(Number.isFinite(result) && result > 0)
  assert.equal(result, job.median?.[key] ?? job.median_ms)
  return key === 'rss' ? result / 1048576 : result
}

function pair(name, baseline, bloodflow, key = 'ms') {
  const compare = measure(baseline, key)
  const current = measure(bloodflow, key)
  const fraction = current / compare
  const memory = key === 'rss'
  const digits = fraction < 0.1 ? 1 : 2
  assert.ok(fraction <= 1, 'A new baseline is lower. Update vial scaling before publishing.')
  return {
    name, fraction, unit: memory ? 'MiB' : 'ms',
    before: compare.toFixed(1), after: current.toFixed(1),
    ratio: memory ? Math.round(100 * (1 - fraction)) + '%' : Number((1 / fraction).toFixed(digits)) + '×',
    result: memory ? 'less memory' : 'as fast',
  }
}

export const comparisons = {
  FFmpeg: {
    pairs: [
      pair('Join 100 ranges', hour.ffmpeg_concat, hour.bloodflow),
      pair('Export 100 clips', batch.ffmpeg_seek, batch.bloodflow),
      pair('4K edit', fourK.ffmpeg, fourK.hflow),
      pair('100 clips · RSS', batch.ffmpeg_seek, batch.bloodflow, 'rss'),
    ],
    note: 'One hour of color bars with FFmpeg concat. The 100-clip batch uses input seeks. The 4K edit compares an 8-second smart cut with a full x264 transcode.',
  },
  FFTurbo: {
    pairs: [
      pair('One highlight', long.turbo, long.blood),
      pair('1080p edit', cut.ffturbo, cut.hflow),
      pair('4K edit', fourK.ffturbo, fourK.hflow),
      pair('4K edit · RSS', fourK.ffturbo, fourK.hflow, 'rss'),
    ],
    note: 'A 9.6-second packet-copy highlight, a 12-second 1080p edit and an 8-second 4K edit. The frame-accurate cutters use different encoder settings.',
  },
}

export const revision = {
  first: measure(first, 'ms').toFixed(1),
  changed: measure(changed, 'ms').toFixed(1),
  fresh: measure(fresh, 'ms').toFixed(1),
  ratio: Number((measure(fresh, 'ms') / measure(changed, 'ms')).toFixed(1)),
}
assert.ok(first.trials.every(t => t.encoded === 640 && t.reused === 0))
assert.ok(changed.trials.every(t => t.encoded === 16 && t.reused === 608))
export const hardware = workflows.chip
