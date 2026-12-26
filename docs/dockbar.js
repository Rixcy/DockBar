// This page runs its own small DockBar. The dock's sizes, springs and bounce are those of src/dock.cpp and src/dock_motion.h.
const $ = (s, el = document) => el.querySelector(s)
const $$ = (s, el = document) => [...el.querySelectorAll(s)]
const root = document.documentElement
const calm = matchMedia('(prefers-reduced-motion: reduce)')
const clamp = (v, lo, hi) => Math.min(Math.max(v, lo), hi)
const REPO = 'https://github.com/rixcy/DockBar'

const SIZE = 58, ZOOM = 96, REACH = 3.2, SEP = .28, PAD = 8
const F = $('.window').elements // the working Settings window holds every choice

// ---------- Dock ----------
class Spring {
	value = 0
	velocity = 0
	step(target, rate, dt) {
		const offset = this.value - target, slope = this.velocity + rate * offset, decay = Math.exp(-rate * dt)
		this.value = target + (offset + slope * dt) * decay
		this.velocity = (this.velocity - rate * slope * dt) * decay
		if (calm.matches || Math.abs(this.value - target) < .001 && Math.abs(this.velocity) < .03) {
			this.value = target
			this.velocity = 0
			return false
		}
		return true
	}
}

function lift(ms) {
	if (ms >= 620 || ms < 0) return 0
	const phase = ms < 460 ? ms / 460 : (ms - 460) / 160
	return 4 * phase * (1 - phase) * (ms < 460 ? .54 : .065)
}

class Dock {
	constructor(el) {
		this.el = el
		this.panel = $('.panel', el)
		this.tip = $('.tip', el)
		this.items = $$('li', el).map(li => ({ li, icon: li.firstElementChild, sep: li.classList.contains('sep'), bounce: 0 }))
		this.mag = new Spring()
		this.hide = new Spring()
		this.mouse = 0
		this.edge = 'bottom'
		this.fit()
	}
	get side() { return this.edge !== 'bottom' }
	fit() {
		this.shown = this.items.filter(i => i.li.getClientRects().length)
		const room = this.length = this.side ? this.el.clientHeight : this.el.clientWidth
		const units = this.shown.reduce((n, i) => n + (i.sep ? SEP : 1), 0), still = this.el.dataset.at
		// The specimen fills its frame. The live dock is the size chosen in Settings, and only shrinks when the screen is small.
		const c = this.cell = Math.max(1, Math.floor(still ? Math.min(room * .88 / (units + 2.2), 84) : Math.min(F.size.value, room * .9 / units)))
		this.big = still ? c * ZOOM / SIZE : Math.max(F.zoom.value, c)
		this.total = units * c
		this.start = (room - this.total) / 2
		const r = REACH * c, k = 2 * (this.big - c) / (c + 2 * r / Math.PI * Math.sin(Math.PI * c / (2 * r)))
		this.pull = still || (F.magnify.checked && !calm.matches) ? Math.min(k, Math.max(room - this.total - 3 * PAD, 0) / r) : 0
		let at = 0
		for (const i of this.shown) {
			const width = c * (i.sep ? SEP : 1)
			i.center = this.start + at + width / 2
			at += width
			i.end = at
		}
		this.el.style.setProperty('--cell', c + 'px')
		this.el.style.setProperty('--big', this.big + 'px')
		this.tipHalf = 0
		this.layout()
	}
	itemAt(x) { return this.shown.find(i => x >= i.x && x < i.x + i.w) }
	layout() {
		const end = this.cell / 2, u = clamp(this.mouse - this.start, end, this.total - end), r = REACH * this.cell, k = this.pull * this.mag.value / 2
		const place = e => { const d = e - u; return this.start + e + k * (Math.abs(d) < r ? d + r / Math.PI * Math.sin(Math.PI * d / r) : Math.sign(d) * r) }
		let x = place(0)
		this.left = x - PAD
		for (const i of this.shown) {
			i.x = x
			x = place(i.end)
			i.w = x - i.x
		}
		this.right = x + PAD
	}
	draw(now) {
		this.layout()
		if (this.over) this.hot = this.itemAt(this.mouse)
		const down = this.hide.value * (this.cell + 23), { side } = this
		const move = (x, up) => side ? `translate(${this.edge === 'left' ? up : -up}px, ${x}px)` : `translate(${x}px, ${-up}px)`
		const name = this.hot?.icon?.dataset.name
		const alpha = name && this.hide.value < .5 ? clamp((this.mag.value - .55) / .35, 0, 1) : 0
		// Measure only when the label changes, before moving the panel and its icons.
		if (alpha && (this.tip.textContent !== name || !this.tipHalf)) {
			this.tip.textContent = name
			this.tipHalf = (side ? this.tip.offsetHeight : this.tip.offsetWidth) / 2
		}
		this.panel.style[side ? 'height' : 'width'] = this.right - this.left + 'px'
		this.panel.style[side ? 'width' : 'height'] = ''
		this.panel.style.transform = move(this.left, -down)
		for (const i of this.shown) {
			i.li.style.transform = move(i.x + i.w / 2, -down)
			if (i.sep) continue
			if (i.bounce && (now - i.bounce >= 620 || calm.matches || !F.bounce.checked)) i.bounce = 0
			i.up = i.bounce ? lift(now - i.bounce) * this.cell * (1 - this.hide.value) : 0
			i.icon.style.transform = `${move(0, i.up)} scale(${i.w / this.big})`
		}
		this.tip.style.opacity = alpha
		if (alpha) {
			const half = this.tipHalf, center = this.hot.x + this.hot.w / 2
			const x = clamp(center, half + 4, Math.max(this.length - half - 4, half + 4))
			this.tip.style.setProperty('--arrow', center - x + 'px')
			this.tip.style.transform = move(x - half, this.hot.w + 8.5 + this.hot.up - down)
		}
	}
}

for (const el of $$('.still')) {
	const dock = new Dock(el), notes = $$('.callouts li', el.closest('.specimen'))
	const find = name => dock.items.find(i => !i.sep && $('img', i.li).src.includes(`/${name}.svg`))
	const place = () => {
		dock.fit()
		dock.hot = find(el.dataset.at)
		dock.mouse = dock.hot.center
		dock.mag.value = 1
		dock.draw(0)
		const wide = el.clientWidth
		for (const li of notes) {
			const i = find(li.dataset.for), x = i.x + i.w / 2, w = li.offsetWidth, left = clamp(x - w / 2, 0, wide - w)
			li.style.left = left + 'px'
			li.style.setProperty('--x', x - left + 'px')
		}
	}
	place()
	new ResizeObserver(place).observe(el)
	document.fonts?.ready.then(place)
}

const live = new Dock($('.live'))
const pointer = { x: 0, y: -1, mouse: false }
let running = false, last = 0, leftAt = 0, sweep = 0, preview = false, focused = null

function wake() {
	if (running) return
	running = true
	last = performance.now()
	requestAnimationFrame(tick)
}
function tick(now) {
	const dt = clamp((now - last) / 1000, 0, .05), d = live, box = d.el.getBoundingClientRect()
	last = now
	const x = d.side ? pointer.y - box.top : pointer.x - box.left
	const up = d.side ? d.edge === 'left' ? pointer.x - box.left : box.right - pointer.x : box.bottom - pointer.y
	const inside = pointer.mouse && x >= d.left && x < d.right
	const at = inside && d.itemAt(x)
	const reach = Math.max(d.cell + 9, at && !at.sep && d.mag.value > .1 ? at.w + 4.5 : 0)
	const was = d.over
	d.over = inside && !sweep && !preview && !focused && up >= -8 && up + d.hide.value * (d.cell + 23) <= reach && d.hide.value < .9
	if (was && !d.over) leftAt = now
	let aim = 0
	if (sweep) {
		const t = (now - sweep) / 1500
		d.mouse = d.start + d.total * t
		aim = t < .8 ? .9 : 0
		if (t >= 1) sweep = 0
	} else if (preview) { d.mouse = d.length / 2; d.hot = null; aim = 1 }
	else if (d.over) { d.mouse = x; aim = 1 }
	else if (focused) { d.hot = focused; d.mouse = focused.center; aim = 1 }
	const zooming = d.mag.step(aim, 36, dt)
	if (!d.mag.value) d.hot = null
	const canHide = F.hide.checked && !d.over && !(inside && up <= -4) && !focused && !preview && !sweep
	const waiting = canHide && now - leftAt <= 350
	const sliding = d.hide.step(canHide && !waiting ? 1 : 0, 25, dt)
	d.draw(now)
	running = Boolean(sweep || zooming || sliding || waiting || d.shown.some(i => i.bounce))
	if (running) requestAnimationFrame(tick)
}
addEventListener('pointermove', e => {
	Object.assign(pointer, { x: e.clientX, y: e.clientY, mouse: e.pointerType !== 'touch' })
	if (sweep && e.clientY > innerHeight - live.big - 32) sweep = 0
	if (e.movementX || e.movementY) focused = null
	wake()
})
root.addEventListener('pointerleave', () => { pointer.y = -1; pointer.mouse = false; wake() })
for (const i of live.items) if (!i.sep) {
	i.icon.addEventListener('click', () => { if (!calm.matches && F.bounce.checked) i.bounce = performance.now(); wake() })
	i.icon.addEventListener('focus', () => { sweep = 0; focused = i.icon.matches(':focus-visible') ? i : null; wake() })
	i.icon.addEventListener('blur', () => { focused = null; wake() })
}
if (!calm.matches) setTimeout(() => {
	if (!calm.matches && !live.over && !focused && !preview && !live.hide.value) { sweep = performance.now(); wake() }
}, 700)

// A dot marks the part of the page you're in, as it marks an open app.
const spy = new IntersectionObserver(list => {
	for (const e of list) for (const i of live.items) if (!i.sep && i.icon.hash === '#' + e.target.id) i.li.classList.toggle('open', e.isIntersecting)
}, { rootMargin: '-45% 0px -45%' })
for (const i of live.items) if (i.icon?.hash && i.icon.host === location.host) spy.observe($(i.icon.hash))

// The desktop and the dock example are two crops of one 16:10 wallpaper. Measure the endpoints
// in layout coordinates, unaffected by the scroll animation or by landing halfway down the page.
const main = $('main'), hero = $('.hero'), example = $('#dock'), strip = $('.strip')
if (CSS.supports('animation-timeline: scroll(root)') && CSS.supports('animation-range: 0px 100px')) {
	const cover = el => Math.max(el.offsetWidth, el.offsetHeight * 1.6)
	const frame = () => {
		const travel = $('.specimen').offsetTop + strip.offsetHeight
		example.style.setProperty('--travel', travel + 'px')
		example.style.setProperty('--desktop', hero.offsetHeight + 'px')
		example.style.setProperty('--zoom', cover(hero) / cover(strip))
		// Leave room for the fixed dock and its magnified icons as the example rises.
		main.classList.toggle('fold', Math.min(innerHeight, hero.offsetHeight) >= travel + ZOOM + PAD)
		backdrop()
	}
	new ResizeObserver(frame).observe(example)
	addEventListener('resize', frame)
}

// Glass over the hills, solid over text, with writing to suit how bright the result is, as src/menubar.cpp and src/dock.cpp do.
const BEHIND = { // the wallpaper's colours along the top and bottom of a wide window, and the page's own
	light: { sky: [151, 196, 240], hills: [105, 183, 70], paper: [238, 244, 245] },
	dark: { sky: [8, 29, 56], hills: [30, 85, 85], paper: [12, 26, 37] },
}
const mix = (under, over, a) => under.map((v, i) => v * (1 - a) + over[i] * a)
const bright = ([r, g, b]) => (.299 * r + .587 * g + .114 * b) / 255
const linear = v => (v /= 255) <= .04045 ? v / 12.92 : ((v + .055) / 1.055) ** 2.4
const againstWhite = ([r, g, b]) => 1.05 / (.2126 * linear(r) + .7152 * linear(g) + .0722 * linear(b) + .05) // WCAG contrast
let tint = [250, 250, 250]
function backdrop() {
	const sky = hero.getBoundingClientRect(), footer = $('footer').getBoundingClientRect(), page = BEHIND[root.dataset.theme]
	const folding = !calm.matches && main.classList.contains('fold')
	const over = (y, part, end) => footer.top <= y ? BEHIND.dark[part] : page[end < y ? 'paper' : part]
	const top = over(28, 'sky', folding ? sky.bottom - sky.height / 2 : sky.bottom)
	const low = over(innerHeight - 40, 'hills', folding ? strip.getBoundingClientRect().bottom : sky.bottom)
	const above = top === page.paper && !touched.has('barClear'), below = low === page.paper && !touched.has('dockClear')
	// With the automatic theme, the bar's glass goes light or dark to suit what's behind it.
	const bar = F.look.value !== 'auto' ? tint : bright(top) < .6 ? [28, 28, 30] : [250, 250, 250]
	let barAlpha = above ? .95 : 1 - F.barClear.value / 100
	const white = bright(mix(top, bar, barAlpha)) < .6
	// Until you choose how clear the bar is, white writing gets as much colour behind it as it needs.
	while (white && !touched.has('barClear') && barAlpha < .9 && againstWhite(mix(top, bar, barAlpha)) < 4.6) barAlpha += .02
	const dockAlpha = below ? .95 : 1 - F.dockClear.value / 100, dark = bright(mix(low, tint, dockAlpha)) <= .52
	root.classList.toggle('text-above', above)
	root.classList.toggle('text-below', below)
	const wear = (el, colours) => { for (const name in colours) el.style.setProperty('--' + name, colours[name]) }
	wear($('.menubar'), { 'bar-tint': bar.join(' '), 'bar-alpha': barAlpha, 'bar-ink': white ? '#fff' : '#0c2233', lift: white ? '255 255 255' : '0 0 0' })
	wear(live.el, { 'dock-alpha': dockAlpha, dot: dark ? 'rgb(255 255 255 / .86)' : 'rgb(20 20 24 / .78)', divider: `rgb(${dark ? '255 255 255' : '0 0 0'} / .26)`, rim: dark ? .39 : .60 })
}
addEventListener('scroll', backdrop, { passive: true })

// ---------- On, off and theme ----------
function toggle() {
	const off = root.classList.toggle('off')
	if (off) $('.spot-dialog').close()
	$('.taskbar').inert = !off
	$('.menubar').inert = $('.live').inert = off
	$('#taskbar [data-toggle-dockbar]').textContent = off ? 'Turn it back on' : 'Turn it off on this page'
}
function theme(name) {
	root.dataset.theme = localStorage.theme = name
	apply()
}
for (const b of $$('[data-toggle-dockbar]')) b.addEventListener('click', toggle)
$('[data-toggle-theme]').addEventListener('click', () => theme(root.dataset.theme === 'dark' ? 'light' : 'dark'))
addEventListener('keydown', e => { if (e.ctrlKey && e.altKey && e.key === 'F12') { e.preventDefault(); toggle() } })

// ---------- Menu bar ----------
const go = (text, hash) => ({ text, href: hash })
const MENUS = {
	File: [{ text: 'Download DockBar', href: REPO + '/releases/latest/download/DockBar.exe' }, { text: 'Source on GitHub', href: REPO }, null,
		{ text: 'Print…', key: 'Ctrl+P', run: () => print() }],
	Edit: [{ text: 'Copy Link to This Page', run: () => navigator.clipboard?.writeText(location.href.split('#')[0]) }],
	View: [{ text: 'Day', on: () => root.dataset.theme === 'light', run: () => theme('light') }, { text: 'Night', on: () => root.dataset.theme === 'dark', run: () => theme('dark') }, null,
		{ text: 'Magnification', on: () => F.magnify.checked, run: () => F.magnify.click() },
		{ text: 'Automatically Hide the Dock', on: () => F.hide.checked, run: () => F.hide.click() }, null,
		...['Left', 'Bottom', 'Right'].map((name, i) => ({ text: 'Position on ' + name, on: () => F.edge[i].checked, run: () => F.edge[i].click() })), null,
		go('DockBar Settings…', '#settings'), { text: 'Turn Off DockBar', key: 'Ctrl+Alt+F12', run: toggle }],
	Window: [go('Top', '#top'), go('The Dock', '#dock'), go('The Menu Bar', '#menu-bar'), go('Spotlight', '#spotlight'), go('Settings', '#settings'), go('Mac Habits', '#mac'), go('Getting the Taskbar Back', '#taskbar'), go('Installing', '#install'), go('Questions', '#questions')],
	Help: [go('Questions', '#questions'), go('Uninstalling', '#uninstall'), null, { text: 'Report a Problem…', href: REPO + '/issues' }],
}
const bar = $('.menubar nav')
let open = null
function shut(refocus) {
	if (!open) return
	open.menu.remove()
	open.title.setAttribute('aria-expanded', 'false')
	if (refocus) open.title.focus()
	open = null
}
function show(title, focus) {
	shut()
	const menu = document.createElement('ul')
	menu.className = 'menu'
	menu.setAttribute('role', 'menu')
	menu.setAttribute('aria-label', title.textContent)
	for (const m of MENUS[title.textContent]) {
		const li = menu.appendChild(document.createElement('li'))
		if (!m) { li.className = 'sep'; li.setAttribute('role', 'separator'); continue }
		li.setAttribute('role', 'none')
		const item = li.appendChild(document.createElement(m.href ? 'a' : 'button'))
		item.append(m.text)
		item.setAttribute('role', m.on ? 'menuitemcheckbox' : 'menuitem')
		if (m.on) item.setAttribute('aria-checked', m.on())
		if (m.href) item.href = m.href
		if (m.key) item.appendChild(document.createElement('kbd')).textContent = m.key
		item.tabIndex = -1
		item.addEventListener('click', () => { shut(!m.href); m.run?.() })
	}
	title.after(menu)
	menu.style.left = title.getBoundingClientRect().left + 'px'
	title.setAttribute('aria-expanded', 'true')
	open = { title, menu }
	if (focus) $('a, button', menu).focus()
}
for (const text of Object.keys(MENUS)) {
	const title = bar.appendChild(document.createElement('button'))
	title.type = 'button'
	title.textContent = text
	title.setAttribute('aria-haspopup', 'menu')
	title.setAttribute('aria-expanded', 'false')
	title.addEventListener('pointerdown', e => { if (e.button) return; e.preventDefault(); open?.title === title ? shut() : show(title) })
	title.addEventListener('pointerenter', () => { if (open && open.title !== title) show(title) }) // slide between open menus
	title.addEventListener('click', e => { if (!e.detail) show(title, true) }) // Enter and Space
}
bar.addEventListener('keydown', e => {
	const titles = $$(':scope > button', bar), at = titles.indexOf(open?.title ?? document.activeElement)
	const step = { ArrowRight: 1, ArrowLeft: -1 }[e.key]
	if (step) {
		const next = titles[(at + step + titles.length) % titles.length]
		open ? show(next, true) : next.focus()
	} else if (open && ['ArrowDown', 'ArrowUp', 'Home', 'End'].includes(e.key)) {
		const all = $$('a, button', open.menu), i = all.indexOf(document.activeElement)
		all[{ ArrowDown: (i + 1) % all.length, ArrowUp: (i - 1 + all.length) % all.length, Home: 0, End: all.length - 1 }[e.key]].focus()
	} else if (e.key === 'ArrowDown') show(titles[at], true)
	else if (e.key === 'Escape') shut(true)
	else { if (e.key === 'Tab') shut(); return }
	e.preventDefault()
})
addEventListener('pointerdown', e => { if (!bar.contains(e.target)) shut() })
addEventListener('scroll', () => shut(), { passive: true })

// ---------- Clock, in the order the visitor's country writes dates, as DockBar does ----------
let ticking
function clock() {
	const now = new Date(), part = o => now.toLocaleDateString([], o), hour12 = { 12: true, 24: false }[F.clock.value], seconds = F.seconds.checked
	const time = now.toLocaleTimeString([], { hour: 'numeric', minute: '2-digit', second: seconds ? '2-digit' : undefined, hour12 })
	const day = part({ day: 'numeric' }), month = part({ month: 'short' }), dayFirst = /^\D*13/.test(new Date(2026, 10, 13).toLocaleDateString())
	const date = `${part({ weekday: 'short' })} ${dayFirst ? `${day} ${month}` : `${month} ${day}`}  `
	$('.status time').textContent = (F.date.checked ? date : '') + time
	$('.taskbar time').textContent = `${now.toLocaleTimeString([], { hour: 'numeric', minute: '2-digit' })}\n${now.toLocaleDateString()}`
	clearTimeout(ticking)
	const every = seconds ? 1000 : 60000
	ticking = setTimeout(clock, every - now % every)
}

// ---------- Settings: a working copy of DockBar's own window ----------
const touched = new Set() // once you choose a transparency, you see it over text as well
function apply(sliding) {
	const look = F.look.value
	$('.window').dataset.page = F.page.value
	root.dataset.look = look
	root.dataset.tone = look === 'auto' ? root.dataset.theme : look === 'light' || look === 'rose' ? 'light' : 'dark'
	$('#spotlight figcaption a').href = `img/spotlight-${root.dataset.theme === 'dark' ? 'night' : 'day'}.webp`
	tint = getComputedStyle(root).getPropertyValue('--tint').trim().split(' ').map(Number)
	root.classList.toggle('no-bar', !F.bar.checked)
	root.classList.toggle('no-dots', !F.dots.checked)
	for (const name of ['sound', 'net', 'search', 'quick']) $('.status .' + name).style.display = F[name].checked ? '' : 'none'
	$('.menubar nav').hidden = !F.menus.checked
	for (const range of $$('[type=range]', $('.window'))) range.style.setProperty('--at', (range.value - range.min) / (range.max - range.min) * 100 + '%')
	F.zoom.disabled = !F.magnify.checked
	const edge = innerWidth > 760 ? F.edge.value : 'bottom' // a phone has no room beside the text
	if (edge !== live.edge) {
		live.edge = live.el.dataset.edge = root.dataset.edge = edge
		live.mag = new Spring()
		live.hot = null
	}
	live.fit()
	if (!sliding) root.style.setProperty('--strip', (live.side ? live.cell + 4 : 0) + 'px') // the page makes room once you let go, as other windows do
	leftAt = performance.now()
	backdrop()
	clock()
	wake()
}
$('.window').addEventListener('input', e => {
	if (e.target.name.endsWith('Clear')) touched.add(e.target.name)
	preview = e.target.name === 'zoom'
	apply(e.target.type === 'range')
})
$('.window').addEventListener('change', () => { preview = false; apply() })
$('.window').addEventListener('submit', e => e.preventDefault())
$('[data-reset]').addEventListener('click', () => {
	const page = F.page.value
	$('.window').reset()
	F.page.value = page
	touched.clear()
	apply()
})
calm.addEventListener('change', () => { sweep = 0; apply() })
addEventListener('resize', () => apply())
apply()
