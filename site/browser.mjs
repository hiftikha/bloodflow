// Offline browser used exclusively for documentation tests and image generation.
import { chromium } from 'playwright-core'
import { existsSync } from 'node:fs'
import { resolve, sep } from 'node:path'
import { out } from './build.mjs'

export const base = 'https://docs.test/bloodflow'

export function launch() {
  const executablePath = process.env.CHROME_PATH
  return chromium.launch({
    ...(executablePath ? { executablePath } : { channel: 'chrome' }),
    args: ['--enable-webgl', '--use-angle=swiftshader', '--enable-unsafe-swiftshader'],
  })
}

export async function localPage(browser, options = {}) {
  const page = await browser.newPage({
    viewport: { width: 1360, height: 1080 },
    reducedMotion: 'reduce',
    serviceWorkers: 'block',
    ...options,
  })
  await page.route('**/*', async route => {
    const url = new URL(route.request().url())
    if (url.origin !== 'https://docs.test') return route.abort()
    const path = url.pathname.replace(/^\/bloodflow\/?$/, '/bloodflow/index.html')
    if (!path.startsWith('/bloodflow/')) return route.abort()
    const file = resolve(out, decodeURIComponent(path.slice('/bloodflow/'.length)))
    if (!file.startsWith(out + sep) || !existsSync(file)) return route.fulfill({ status: 404 })
    await route.fulfill({ path: file })
  })
  return page
}

export async function settled(page) {
  await page.evaluate(async () => {
    await document.fonts.ready
    await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))
  })
}
