import assert from 'node:assert/strict'
import { existsSync, readFileSync } from 'node:fs'
import { join } from 'node:path'
import { execFileSync } from 'node:child_process'
import { build, root, out } from './build.mjs'
import { comparisons } from './data.mjs'
import { base, launch, localPage, settled } from './browser.mjs'

const publicURL = 'https://notfortext.com/bloodflow'
execFileSync('python3', ['scripts/charts.py', '--check'], { cwd: root })
build()
const card = readFileSync(join(out, 'card.png'))
assert.equal(card.toString('ascii', 1, 4), 'PNG')
assert.deepEqual([card.readUInt32BE(16), card.readUInt32BE(20)], [1200, 630])
const readme = readFileSync(join(root, 'README.md'), 'utf8')
for (const file of ['vials', 'vials-ffturbo', 'vials-mobile', 'vials-ffturbo-mobile']) {
  const path = `docs/assets/benchmarks/${file}.png`
  assert.ok(readme.includes(path) && existsSync(join(root, path)), path)
}

const errors = []
async function open(browser, options = {}) {
  const page = await localPage(browser, options)
  page.on('pageerror', err => errors.push(err.message))
  page.on('response', res => { if (!res.ok()) errors.push(res.status() + ' ' + res.url()) })
  page.on('requestfailed', request => errors.push(request.url() + ' ' + request.failure().errorText))
  return page
}

async function pages(browser) {
  const page = await open(browser)
  const targets = new Map()
  const links = new Set()
  for (const path of ['', '/guide.html', '/workflows.html', '/benchmarks.html']) {
    await page.goto(base + path)
    await settled(page)
    const meta = selector => page.locator(selector).getAttribute('content')
    assert.equal(await page.locator('link[rel=canonical]').getAttribute('href'), publicURL + path)
    assert.equal(await meta('[property="og:url"]'), publicURL + path)
    assert.equal(await meta('[property="og:image"]'), publicURL + '/card.png')
    assert.equal(await meta('[name="twitter:image"]'), publicURL + '/card.png')
    assert.equal(await meta('[name="twitter:card"]'), 'summary_large_image')
    assert.equal(await meta('[property="og:title"]'), await page.title())
    assert.equal(await page.locator('h1').count(), 1)
    const ids = await page.locator('[id]').evaluateAll(nodes => nodes.map(el => el.id))
    assert.equal(new Set(ids).size, ids.length, 'Duplicate id on ' + path)
    targets.set(base + path, new Set(ids))
    for (const href of await page.locator('a').evaluateAll(nodes => nodes.map(a => a.href))) links.add(href)
    if (path === '/benchmarks.html') {
      assert.equal(await page.locator('article img').count(), 6)
      assert.equal(await page.locator('details table').count(), 5)
      await page.locator('details').evaluateAll(nodes => nodes.forEach(el => el.open = true))
    }
    for (const width of [320, 390, 768, 1024, 1080, 1440]) {
      await page.setViewportSize({ width, height: 860 })
      const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth)
      assert.equal(overflow, 0, `${path} overflows at ${width}px`)
    }
  }
  for (const href of links) {
    const { origin, pathname, hash } = new URL(href)
    if (origin === 'https://docs.test') {
      if (targets.has(origin + pathname)) {
        if (hash) assert.ok(targets.get(origin + pathname).has(hash.slice(1)), href)
      } else {
        assert.ok(pathname.startsWith('/bloodflow/') && existsSync(join(out, pathname.slice(11))), href)
      }
    } else if (href.startsWith('https://github.com/hiftikha/bloodflow/blob/main/')) {
      assert.ok(existsSync(join(root, pathname.split('/blob/main/')[1])), href)
    } else assert.equal(new URL(href).protocol, 'https:', href)
  }
  console.log(`4 pages, ${links.size} links, 6 widths, 6 charts, 5 result tables and a 1200 × 630 card`)
  await page.close()
}

// Read the actual uniforms. A label alone cannot prove that the glass levels
// changed, especially after resizing or switching comparisons on a phone.
async function checkVials(page, name, expectedRows) {
  await settled(page)
  const state = await page.locator('.vials-canvas').evaluate(canvas => {
    const gl = canvas.getContext('webgl2')
    const program = gl.getParameter(gl.CURRENT_PROGRAM)
    const uniform = key => gl.getUniform(program, gl.getUniformLocation(program, key))
    return {
      rows: uniform('u_rows'),
      fill: Array.from({length: 8}, (_, i) => uniform('u_vialState[' + i + ']')[0]),
    }
  })
  assert.equal(state.rows, expectedRows)
  const pairs = comparisons[name].pairs
  for (let i = 0; i < pairs.length; ++i) {
    assert.equal(state.fill[2*i], 1)
    assert.ok(Math.abs(state.fill[2*i+1] - pairs[i].fraction) < 1e-6)
    const row = page.locator('.specimen').nth(i)
    assert.equal(await row.locator('.delta b').textContent(), pairs[i].ratio)
    assert.equal(await row.locator('.sample').textContent(), pairs[i].name)
    assert.equal(await row.locator('.before').textContent(), name + ' ' + pairs[i].before + ' ' + pairs[i].unit)
    assert.equal(await row.locator('.after').textContent(), 'Bloodflow ' + pairs[i].after + ' ' + pairs[i].unit)
  }
}

async function controls(browser) {
  const page = await open(browser)
  await page.addInitScript(() => {
    Object.defineProperty(navigator, 'clipboard', { value: {
      writeText: async text => { window.copiedText = text },
    } })
  })
  await page.goto(base + '#benchmarks')
  await page.locator('.rack.has-webgl').waitFor()
  assert.ok(await page.locator('#replay').isHidden())
  await checkVials(page, 'FFmpeg', 1)
  await page.locator('[data-vs="FFTurbo"]').click()
  await checkVials(page, 'FFTurbo', 1)
  assert.equal(page.url(), base + '?vs=FFTurbo#benchmarks')
  await page.setViewportSize({width: 390, height: 850})
  await checkVials(page, 'FFTurbo', 2)
  await page.locator('[data-vs="FFmpeg"]').press('Enter')
  await checkVials(page, 'FFmpeg', 2)
  await page.emulateMedia({reducedMotion: 'no-preference'})
  await page.locator('#replay').click()
  await page.emulateMedia({reducedMotion: 'reduce'})
  await checkVials(page, 'FFmpeg', 2)
  for (const mode of ['first', 'changed', 'restored']) {
    await page.locator('[data-mode="' + mode + '"]').click()
    assert.equal(await page.locator('.timeline').getAttribute('data-state'), mode)
    assert.ok(await page.locator('[data-page="' + mode + '"]').isVisible())
  }
  for (const option of ['blood', 'python', 'ts', 'cli', 'codecs', 'source', 'agent', 'terminal']) {
    await page.locator('[data-pick="' + option + '"]').click()
    const panel = page.locator('[data-page="' + option + '"]')
    await panel.locator('.copy').click()
    assert.equal(await page.evaluate(() => window.copiedText), await panel.locator('pre').textContent())
  }
  console.log('All 8 comparison pairs, mobile WebGL, reduced motion, replay, revision states and code copying')
  await page.close()
}

async function fallback(browser) {
  const page = await open(browser, { viewport: {width: 370, height: 850} })
  await page.addInitScript(() => { HTMLCanvasElement.prototype.getContext = () => null })
  await page.goto(base + '?vs=FFTurbo#benchmarks')
  for (const name of ['FFTurbo', 'FFmpeg']) {
    await page.locator('[data-vs="' + name + '"]').click()
    await page.locator('.still').evaluateAll(els => Promise.all(els.map(el => el.decode())))
    assert.equal(await page.locator('#rival').textContent(), name)
    assert.equal(await page.locator('img.still:visible[src*="' + name + '"]').count(), 4)
    assert.ok(await page.locator('#replay').isHidden())
  }
  await page.close()
  const staticPage = await open(browser, {javaScriptEnabled: false})
  await staticPage.goto(base + '#benchmarks')
  assert.equal(await staticPage.locator('.specimen:visible').count(), 4)
  assert.ok((await staticPage.locator('.setup').innerText()).includes('brew install hiftikha/tap/bloodflow'))
  assert.ok((await staticPage.locator('#examples').innerText()).includes('bloodflow decode output.mp4'))
  await staticPage.close()
  console.log('Direct FFTurbo links, WebGL fallback and server-rendered content')
}

const browser = await launch()
try {
  await pages(browser)
  await controls(browser)
  await fallback(browser)
  assert.deepEqual(errors, [])
} finally {
  await browser.close()
}
