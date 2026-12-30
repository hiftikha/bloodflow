// Static HTML, including benchmark labels and social metadata, for every URL.
import { cpSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs'
import { basename, dirname, join, resolve } from 'node:path'
import { fileURLToPath } from 'node:url'
import { Marked } from 'marked'
import { comparisons, hardware, revision } from './data.mjs'

export const here = dirname(fileURLToPath(import.meta.url))
export const root = resolve(here, '..')
export const out = join(root, '.local/bloodflow-docs/bloodflow')
const read = file => readFileSync(join(root, file), 'utf8')
const base = 'https://notfortext.com/bloodflow'
const repo = 'https://github.com/hiftikha/bloodflow'
const files = repo + '/blob/main/'
const escape = s => s.replaceAll('&', '&amp;').replaceAll('"', '&quot;').replaceAll('<', '&lt;')
const stamp = `<svg aria-hidden="true" class="filters" width="0" height="0">
  <filter id="ink" x="-8%" y="-10%" width="116%" height="120%" color-interpolation-filters="sRGB">
    <feTurbulence type="fractalNoise" baseFrequency=".033 .045" numOctaves="3" seed="12" result="noise"/>
    <feDisplacementMap in="SourceGraphic" in2="noise" scale="2.3" xChannelSelector="R" yChannelSelector="G"/>
  </filter>
  <filter id="edge" x="-8%" y="-30%" width="116%" height="160%" color-interpolation-filters="sRGB">
    <feTurbulence type="fractalNoise" baseFrequency=".082 .118" numOctaves="3" seed="22" result="noise"/>
    <feDisplacementMap in="SourceGraphic" in2="noise" scale="3.1" xChannelSelector="R" yChannelSelector="G"/>
  </filter>
</svg>`
const mark = read('site/assets/favicon.svg').replace('fill="#e72240"', 'fill="currentColor"')
const logo = `<span class="wordmark" aria-hidden="true">${mark}<span>BLOODFLOW</span></span>`
const wordmark = `<h1><span class="sr">Bloodflow</span>${logo}</h1>`
const links = `<nav aria-label="Main"><a href="/bloodflow#benchmarks">benchmarks</a>
  <a href="/bloodflow/guide.html">guide</a><a href="/bloodflow/workflows.html">workflows</a>
  <a href="${repo}">GitHub <span aria-hidden="true">↗</span></a></nav>`

function page({ title, description, path, body, home = false }) {
  const url = base + path
  const image = base + '/card.png'
  const alt = 'Bloodflow, a video editing library built in Blood. Make frame-accurate cuts, export 100 clips at once and reuse unchanged frames.'
  return `<!doctype html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="theme-color" content="#090909">
<title>${escape(title)}</title>
<meta name="description" content="${escape(description)}">
<link rel="canonical" href="${url}">
<link rel="alternate" type="text/plain" href="/bloodflow/llms.txt">
<link rel="icon" type="image/svg+xml" href="/bloodflow/favicon.svg">
<meta property="og:type" content="website">
<meta property="og:site_name" content="Bloodflow">
<meta property="og:title" content="${escape(title)}">
<meta property="og:description" content="${escape(description)}">
<meta property="og:url" content="${url}">
<meta property="og:image" content="${image}">
<meta property="og:image:secure_url" content="${image}">
<meta property="og:image:type" content="image/png">
<meta property="og:image:width" content="1200">
<meta property="og:image:height" content="630">
<meta property="og:image:alt" content="${alt}">
<meta name="twitter:card" content="summary_large_image">
<meta name="twitter:title" content="${escape(title)}">
<meta name="twitter:description" content="${escape(description)}">
<meta name="twitter:image" content="${image}">
<meta name="twitter:image:alt" content="${alt}">
<link rel="preload" href="/bloodflow/fonts/anton.woff2" as="font" type="font/woff2" crossorigin>
<link rel="preload" href="/bloodflow/fonts/openmono-kinky-400.woff2" as="font" type="font/woff2" crossorigin>
<link rel="stylesheet" href="/bloodflow/style.css">
<noscript><style>.options button, .bench-control { display: none }</style></noscript>
<script type="module" src="/bloodflow/app.js"></script>
</head><body>
${stamp}
<a class="skip" href="#content">Skip to content</a>
<div class="sheet">
  <div class="top">${home ? '' : `<a class="mini" href="/bloodflow" aria-label="Bloodflow home">${logo}</a>`}${links}</div>
  <main id="content">${body}</main>
  <footer>
    <a href="/bloodflow">Bloodflow</a><a href="${repo}/blob/main/LICENSE">MIT</a>
    <a href="https://blood-lang.org/">Built in Blood</a>
    <a href="https://anoma.ly/spaceman/blood/">Vials by Spaceman</a>
    <a href="/bloodflow/credits.txt">Credits</a>
    <a href="#content">top ↑</a>
  </footer>
</div>
</body></html>\n`
}

function specimen(pair, i) {
  return `<div class="specimen">
    <div class="glass" aria-hidden="true"><img class="still" src="/bloodflow/stills/FFmpeg-${i}.webp" alt="" decoding="async" loading="lazy">
      <div class="tube-slot"></div><div class="tube-slot"></div></div>
    <div class="values"><span class="before"><span class="sr">FFmpeg </span><span>${pair.before} ${pair.unit}</span></span>
      <span class="after"><span class="sr">Bloodflow </span><span>${pair.after} ${pair.unit}</span></span></div>
    <span class="sample">${pair.name}</span>
    <span class="delta"><b>${pair.ratio}</b> <span>${pair.result}</span></span>
  </div>`
}

function homepage() {
  const values = {
    wordmark, hardware, ...revision,
    pairs: comparisons.FFmpeg.pairs.map(specimen).join(''),
    comparisons: JSON.stringify(comparisons).replaceAll('<', '\\u003c'),
    comparisonNote: comparisons.FFmpeg.note,
    timeline: Array.from({ length: 20 }, (_, i) =>
      `<span class="shot"><small>${String(i + 1).padStart(2, '0')}</small><i></i><i></i></span>`).join(''),
  }
  const body = read('site/home.html').replace(/\{\{(\w+)\}\}/g, (_, key) => {
    if (!(key in values)) throw Error('Unknown home variable ' + key)
    return values[key]
  })
  return page({ home: true, title: 'Bloodflow — Cut video in Blood. Keep the good parts.',
    description: 'Install Bloodflow with Homebrew on Apple silicon. Encode H.264 and HEVC, decode video frames, edit clips and compare benchmarks with FFmpeg and FFTurbo.',
    path: '', body })
}

function localLink(href) {
  if (href.startsWith('../README.md#get-started')) return '/bloodflow#get-started'
  if (href.startsWith('../')) return files + href.slice(3)
  if (/^(guide|workflows)\.md/.test(href)) return '/bloodflow/' + href.replace('.md', '.html')
  if (href.startsWith('docs/')) return localLink(href.slice(5))
  if (href.startsWith('results/')) return files + href
  return href
}

function article(id, title, description) {
  const sections = []
  const parser = new Marked({
    renderer: {
      heading({ text, depth, tokens }) {
        const slug = text.toLowerCase().replace(/[^a-z0-9 -]/g, '').trim().replaceAll(' ', '-')
        if (depth === 2 || (id === 'benchmarks' && depth === 3)) sections.push({ slug, text })
        return `<h${depth} id="${slug}">${this.parser.parseInline(tokens)}</h${depth}>\n`
      },
    },
    walkTokens(token) {
      if (token.type === 'link') token.href = localLink(token.href)
      if (token.type === 'image') token.href = token.href.replace('docs/assets/', '/bloodflow/')
    },
  })
  const md = id === 'benchmarks'
    ? '# Benchmarks\n\n' + read('README.md').split('## Benchmarks\n')[1].split('## Verification\n')[0]
        .replace(/^Run `make charts`.*$/m, '')
    : read(`docs/${id}.md`)
  const html = parser.parse(md).replace(/<table>/g, '<div class="scroll"><table>').replaceAll('</table>', '</table></div>')
  const toc = sections.map(s => `<a href="#${s.slug}">${s.text}</a>`).join('')
  const body = `<div class="document"><aside aria-label="On this page"><span>On this page</span>${toc}</aside>
    <article>${html}</article></div>`
  return page({title: title + ' · Bloodflow', path: '/' + id + '.html', description, body})
}

export function build() {
  rmSync(out, { recursive: true, force: true })
  mkdirSync(out, { recursive: true })
  cpSync(join(here, 'assets'), out, {
    recursive: true, filter: file => !basename(file).startsWith('.'),
  })
  cpSync(join(root, 'docs/assets/benchmarks'), join(out, 'benchmarks'), {
    recursive: true, filter: file => basename(file) === 'benchmarks' || file.endsWith('.svg'),
  })
  writeFileSync(join(out, 'index.html'), homepage())
  const docs = [
    ['guide', 'Library guide', 'Set up Bloodflow, cut H.264 video, swap providers and check supported inputs.'],
    ['workflows', 'Video workflows', 'Encode H.264 or HEVC, decode frames, batch cuts, revise edits, trim silence and retain captions.'],
    ['benchmarks', 'Benchmarks', 'Time, peak process memory and VMAF measurements on an Apple M3 Max with FFmpeg and FFTurbo.'],
  ]
  for (const doc of docs) writeFileSync(join(out, doc[0] + '.html'), article(...doc))
  writeFileSync(join(out, 'credits.txt'), [
    'Bloodflow', repo, read('LICENSE'),
    'Vials adapted from https://github.com/anomalyco/spaceman/tree/9598a58c16a5d328a3fe8b48214537d9db229e15/website/public/blood',
    read('site/assets/Spaceman-MIT.txt'), read('site/assets/fonts/OpenMono-OFL.txt'), read('site/assets/fonts/anton-OFL.txt'),
  ].join('\n\n'))
  writeFileSync(join(out, 'llms.txt'), [
    '# Bloodflow', '> Video encoding, decoding and editing in Blood for Apple silicon.',
    'Install with `brew install hiftikha/tap/bloodflow`. Use `bloodflow encode input.mov output.mp4` and `bloodflow decode output.mp4`.',
    '## Documentation', ...docs.map(([id, title]) => '- [' + title + '](' + base + '/' + id + '.html)'),
    '- [Repository and installation](' + repo + ')', '',
  ].join('\n'))
}

if (process.argv[1] === fileURLToPath(import.meta.url)) build()
