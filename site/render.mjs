// The README, WebGL fallback and social image use the actual homepage UI.
import { mkdirSync, writeFileSync } from 'node:fs'
import { join } from 'node:path'
import { build, here, root } from './build.mjs'
import { base, launch, localPage, settled } from './browser.mjs'
import { comparisons } from './data.mjs'

const assets = join(here, 'assets')
const charts = join(root, 'docs/assets/benchmarks')

async function vials(browser) {
  const page = await localPage(browser, { deviceScaleFactor: 2 })
  await page.goto(base)
  // Move the rack out of the page grid and give it a self-contained caption.
  await page.addStyleTag({ content: `
    body { visibility: hidden; background: #0b0b0d }
    .rack { visibility: visible; position: fixed; left: 0; top: 0; z-index: 2; width: 960px; border-radius: 0 }
    .plate-name, .capture-note { display: block }
    .rack-heading { padding: 23px 30px 12px; font-size: 17px }
    .plate-name span, .capture-note { color: #b5b4b8 }
    .capture-note { padding: 4px 24px 22px; font-size: 15px; text-align: center }
    .specimen { font-size: 17px }
    .values { font-size: 15px }
    .rack.phone { width: 420px }
    .phone .rack-heading { padding: 18px 14px 10px; gap: 0; white-space: nowrap; font-size: 13px }
    .phone .legend { margin: 0; gap: 1.5ch; font-size: inherit }
    .phone .specimen { font-size: 15px }
    .phone .values { font-size: 13px }
    .phone .capture-note { padding: 0 22px 16px; font-size: 13px; text-wrap: balance }
  ` })
  const rack = page.locator('.rack')
  await page.locator('.rack.has-webgl').waitFor({timeout: 20000})
  mkdirSync(join(assets, 'stills'), {recursive: true})
  for (const rival of Object.keys(comparisons)) {
    await page.locator(`[data-vs="${rival}"]`).evaluate(el => el.click())
    const note = rival === 'FFmpeg'
      ? 'Synthetic H.264  ·  5-run medians  ·  FFmpeg concat, input seeks and x264  ·  peak RSS'
      : 'Synthetic H.264  ·  21 runs for the highlight, 5 for each edit  ·  medians and peak RSS'
    await rack.locator('.capture-note').evaluate((el, text) => el.textContent = text, note)
    await settled(page)
    const name = rival === 'FFmpeg' ? 'vials' : 'vials-ffturbo'
    await rack.screenshot({path: join(charts, name + '.png')})
    for (const [index, glass] of (await rack.locator('.glass').all()).entries()) {
      const png = await glass.screenshot()
      // Encode with the same browser so regenerating the art needs no image tools.
      const webp = await page.evaluate(async src => {
        const image = new Image()
        image.src = 'data:image/png;base64,' + src
        await image.decode()
        const canvas = document.createElement('canvas')
        canvas.width = image.width
        canvas.height = image.height
        canvas.getContext('2d').drawImage(image, 0, 0)
        return canvas.toDataURL('image/webp', .93).split(',')[1]
      }, png.toString('base64'))
      writeFileSync(join(assets, 'stills', `${rival}-${index}.webp`), Buffer.from(webp, 'base64'))
    }
    await rack.evaluate(el => el.classList.add('phone'))
    await settled(page)
    await rack.screenshot({path: join(charts, name + '-mobile.png')})
    await rack.evaluate(el => el.classList.remove('phone'))
  }
  await page.close()
}

async function card(browser) {
  const page = await localPage(browser, { viewport: { width: 1200, height: 630 } })
  await page.goto(base)
  await page.addStyleTag({ content: `
    body { background: radial-gradient(ellipse at 12% 52%, #10090a, #0b0b0b 54%) }
    .sheet { padding: 0 56px }
    .hero { height: 630px; padding: 0; display: flex; flex-direction: column; justify-content: center }
    .hero h1 { margin: 0 }
    .wordmark { --cap: 161px }
    .hero .lead { font-size: 29px; line-height: 1.65; margin-top: 55px; white-space: nowrap }
    .stamp { letter-spacing: .018em }
    .stamp::before { background: #dc1f3a }
    .top, .requirements, .setup, .band, footer { display: none }
  ` })
  await settled(page)
  const fits = await page.evaluate(() => [...document.querySelectorAll('.hero .wordmark, .lead .stamp')]
    .every(el => el.getBoundingClientRect().right < innerWidth - 40))
  if (!fits) throw Error('The social card needs a larger safe margin')
  await page.screenshot({path: join(assets, 'card.png')})
  await page.close()
}

build()
const browser = await launch()
try {
  await vials(browser)
  await card(browser)
} finally {
  await browser.close()
}
build()
