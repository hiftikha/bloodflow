// The initial comparison, install steps and every article are in the HTML.
for (const link of document.querySelectorAll('nav a')) {
  if (link.pathname === location.pathname && !link.hash) link.setAttribute('aria-current', 'page')
}

function activate(button) {
  const group = button.closest('.options')
  for (const option of group.querySelectorAll('button')) {
    option.setAttribute('aria-pressed', String(button === option))
  }
  return group.parentElement
}

for (const button of document.querySelectorAll('[data-pick], [data-mode]')) {
  button.addEventListener('click', () => {
    const section = activate(button)
    const value = button.dataset.pick ?? button.dataset.mode
    for (const panel of section.querySelectorAll('[data-page]')) {
      panel.hidden = panel.dataset.page !== value
    }
    if (button.dataset.mode) section.querySelector('.timeline').dataset.state = value
  })
}

for (const pre of document.querySelectorAll('pre')) {
  const block = document.createElement('div')
  block.className = 'code-block'
  const copy = document.createElement('button')
  copy.className = 'copy'
  copy.textContent = 'copy'
  copy.setAttribute('aria-live', 'polite')
  copy.setAttribute('type', 'button')
  pre.replaceWith(block)
  block.append(pre, copy)
  let timer
  copy.addEventListener('click', async () => {
    clearTimeout(timer)
    try {
      await navigator.clipboard.writeText(pre.textContent.trimEnd())
      copy.classList.add('done')
      copy.textContent = 'copied'
    } catch {
      // Leave the text selected for a manual copy in restricted browsers.
      window.getSelection()?.selectAllChildren(pre)
      copy.textContent = 'select'
    }
    timer = setTimeout(() => {
      copy.textContent = 'copy'
      copy.classList.remove('done')
    }, 1600)
  })
}

function comparison(rack) {
  const data = JSON.parse(document.getElementById('bench-data').textContent)
  const reduced = matchMedia('(prefers-reduced-motion: reduce)')
  const replay = document.getElementById('replay')
  let selected = 'FFmpeg'
  let setLevels
  const levels = () => data[selected].pairs.map(pair => pair.fraction)

  for (const button of document.querySelectorAll('[data-vs]')) {
    button.addEventListener('click', event => {
      if (selected === button.dataset.vs) return
      activate(button)
      selected = button.dataset.vs
      const url = new URL(location.href)
      if (selected === 'FFmpeg') url.searchParams.delete('vs')
      else url.searchParams.set('vs', selected)
      history.replaceState(history.state, '', url)
      document.getElementById('rival').textContent = selected
      document.getElementById('setup-note').textContent = data[selected].note
      rack.querySelectorAll('.specimen').forEach((el, i) => {
        const pair = data[selected].pairs[i]
        el.querySelector('.still').src = `/bloodflow/stills/${selected}-${i}.webp`
        el.querySelector('.before .sr').textContent = selected + ' '
        el.querySelector('.before span:last-child').textContent = pair.before + ' ' + pair.unit
        el.querySelector('.after span:last-child').textContent = pair.after + ' ' + pair.unit
        el.querySelector('.sample').textContent = pair.name
        el.querySelector('.delta b').textContent = pair.ratio
        el.querySelector('.delta span').textContent = pair.result
      })
      setLevels?.(levels(), false, event.detail === 0)
    })
  }
  if (new URLSearchParams(location.search).get('vs') === 'FFTurbo') {
    document.querySelector('[data-vs="FFTurbo"]').click()
  }

  const updateReplay = () => {
    replay.hidden = reduced.matches || !rack.classList.contains('has-webgl')
  }
  replay.addEventListener('click', () => setLevels?.(levels(), true))
  reduced.addEventListener('change', updateReplay)
  new MutationObserver(updateReplay).observe(rack, { attributes: true, attributeFilter: ['class'] })

  // Only load the shader as the reader approaches the benchmark. Keep the
  // pre-rendered pairs and the comparison controls if WebGL is unavailable.
  const observer = new IntersectionObserver(async entries => {
    if (!entries.some(entry => entry.isIntersecting)) return
    observer.disconnect()
    try {
      const { initVials } = await import('./vials.js')
      setLevels = initVials(rack, levels())
    } catch {
      rack.classList.remove('has-webgl')
    }
  }, { rootMargin: '160px' })
  observer.observe(rack)
}

const rack = document.querySelector('.rack')
if (rack) comparison(rack)
