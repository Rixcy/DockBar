// One copy of Spotlight, on the sample desktop or over the page. Only the page links and Copy act outside it.
'use strict'
{
const panel = $('.spot'), desk = $('.spot-desk'), dialog = $('.spot-dialog')
const finder = $('.finder', panel), input = $('input', finder), list = $('#matches'), info = $('.spot-info'), foot = $('.spot-foot', finder)
const editor = $('.snippet'), title = $('input', editor), code = $('textarea', editor), remove = $('.spot-foot button', editor)
const examples = $$('.examples button')
let results, selected, editing

// Names, hints, shortcuts and command order from src/spotlight.cpp. Nothing indexes the visitor's computer.
const home = [
	{ name: 'Search Files', detail: 'Browse recent files or type a name or extension', icon: 'folder', key: 'Ctrl+F', prefix: 'file:', alias: 'find documents recent' },
	{ name: 'Search Snippets', detail: 'Find or create a reusable block of code or text', icon: 'snippet', key: ';', prefix: ';', alias: 'find code templates' },
	{ name: 'Calculator', detail: 'Try (48 + 12) / 5 or 15% of 80', icon: 'calc', key: '=', prefix: '= ', alias: 'calculate maths percentage' },
	{ name: 'Search the Web', detail: 'Use your default browser', icon: 'web', key: '?', prefix: '? ', alias: 'internet online browser google' },
	{ name: 'All Commands', detail: 'Window controls, clipboard history and more', icon: 'commands', key: '>', prefix: '>', alias: 'list actions shortcuts' },
]
const create = { name: 'Create Snippet', detail: 'Save code or text under a short name', icon: 'snippet', key: 'Ctrl+N', alias: 'new add' }
const commands = [
	{ name: 'Minimize Others', detail: 'Keep all windows of Notepad visible', icon: 'others', alias: 'minimise hide others focus', preview: 'Music and Photos would minimise, leaving Trip notes.txt in view.' },
	{ name: 'Show Desktop', detail: 'Hide all windows or bring them back', icon: 'desktop', key: 'Win+D', alias: 'minimize all minimise all', preview: 'Notepad, Music and Photos would disappear until you run Show Desktop again.' },
	{ name: 'Minimize Window', detail: 'Hide the front window', icon: 'min', alias: 'minimise', preview: 'Just Trip notes.txt would minimise. Music and Photos would stay open.' },
	{ name: 'Maximize Window', detail: 'Toggle the size of the front window', icon: 'max', alias: 'maximise zoom restore', preview: 'Notepad would fill the desktop.' },
	{ name: 'Left Half', detail: 'Snap the front window to the left', icon: 'left', key: 'Win+Left', alias: 'tile split snap', preview: 'Notepad would fill the left half of the desktop.' },
	{ name: 'Right Half', detail: 'Snap the front window to the right', icon: 'right', key: 'Win+Right', alias: 'tile split snap', preview: 'Notepad would fill the right half of the desktop.' },
	{ name: 'Clipboard History', detail: 'Open Windows clipboard history', icon: 'clipboard', key: 'Win+V', alias: 'copy paste', preview: 'Windows would show recent clips to paste into Notepad.' },
	{ name: 'Emoji & Symbols', detail: 'Open the Windows emoji picker', icon: 'emoji', key: 'Win+.', preview: 'You could pick an emoji to insert into Trip notes.txt.' },
	{ name: 'Take Screenshot', detail: 'Select an area to capture', icon: 'shot', key: 'Win+Shift+S', alias: 'snip screen capture', preview: 'Windows would open the Snipping Tool.' },
	{ name: 'Task View', detail: 'Switch windows and virtual desktops', icon: 'others', key: 'Win+Tab', alias: 'mission control', preview: 'You could switch between Notepad, Music and Photos or start another desktop.' },
	create, ...home,
]
for (const item of commands) item.type = 'command'
const snippets = [
	{ name: 'Log a request', text: 'function logRequest(id, elapsed) {\n    const time = Math.round(elapsed);\n    console.log({ id, time });\n}' },
	{ name: 'Debug log', text: 'console.log({ requestId, elapsed });' },
	{ name: 'Sign off', text: 'Best wishes,\nAlex' },
]
const documents = 'C:\\Users\\Alex\\Documents'
const catalogue = [
	{ type: 'file', name: 'Budget 2026.pdf', detail: documents + '\\Reports' },
	{ type: 'file', name: 'Budget draft.pdf', detail: documents + '\\Reports' },
	{ type: 'file', name: 'Trip notes.txt', detail: documents },
	{ type: 'file', name: 'Train times.pdf', detail: 'C:\\Users\\Alex\\Downloads' },
	{ type: 'file', name: 'Budget.xlsx', detail: documents },
	{ type: 'folder', name: 'Reports', detail: documents },
	{ type: 'folder', name: 'Documents', detail: 'C:\\Users\\Alex' },
	{ type: 'folder', name: 'Downloads', detail: 'C:\\Users\\Alex' },
	{ type: 'window', name: 'Trip notes.txt', detail: 'Notepad', icon: 'notes' },
	{ type: 'window', name: 'Morning playlist', detail: 'Music', icon: 'music' },
	{ type: 'window', name: 'Holiday photos', detail: 'Photos', icon: 'photos' },
	{ type: 'app', name: 'Visual Studio Code', icon: 'terminal', alias: 'vscode' },
	{ type: 'app', name: 'Notepad', icon: 'notes' },
	{ type: 'app', name: 'File Explorer', icon: 'files' },
	...['Mail', 'Music', 'Photos', 'Terminal', 'Calendar', 'Browser'].map(name => ({ type: 'app', name, icon: name.toLowerCase() })),
	{ type: 'settings', name: 'DockBar Settings', href: '#settings', alias: 'preferences theme' },
	{ type: 'settings', name: 'Sound', alias: 'audio volume speakers microphone' },
	{ type: 'settings', name: 'Display', alias: 'screen brightness resolution monitors' },
	{ type: 'settings', name: 'Wi-Fi', alias: 'wifi network internet' },
	...MENUS.Window.filter(m => m.href !== '#settings').map(m => ({ type: 'page', name: m.text, href: m.href, alias: m.href.slice(1) })),
]
const labels = { app: 'Application', window: 'Open window', settings: 'Settings', file: 'File', folder: 'Folder', command: 'Command', snippet: 'Snippet', calc: 'Calculator', web: 'Browser', page: 'On this page' }

// The arithmetic in src/calculator.h, including right-associative powers and postfix percentages. Never execute a query.
function calculate(text, explicit) {
	const tokens = text.toLowerCase().match(/(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?|of|\S/g) || []
	const priority = { '+': 1, '-': 1, '−': 1, '*': 2, x: 2, '×': 2, of: 2, '/': 2, '÷': 2, '^': 3 }
	let i = 0, operation = false
	function expression(level) {
		const token = tokens[i++]
		let n
		if (token === '(') {
			n = expression(0)
			if (tokens[i++] !== ')') return null
		} else if (priority[token] === 1) {
			n = expression(2)
			if (n !== null && token !== '+') n = -n
		} else if (Number.isNaN(n = Number(token))) return null
		if (n === null) return null
		if (tokens[i] === '%') { operation = true; n /= 100; i++ }
		while (priority[tokens[i]] > level) {
			operation = true
			const op = tokens[i++], rhs = expression(op === '^' ? 2 : priority[op])
			if (rhs === null) return null
			if (!Number.isFinite(n) || !Number.isFinite(rhs)) n = NaN
			else if (op === '^') n **= rhs
			else if (op === '+') n += rhs
			else if (priority[op] === 1) n -= rhs
			else if (op === '/' || op === '÷') n /= rhs
			else n *= rhs
		}
		return n
	}
	const answer = expression(0)
	return i === tokens.length && (operation || explicit) ? answer : null
}

const words = s => s.toLowerCase().normalize('NFD').replace(/[\u0300-\u036f]/g, '').replace(/[\s._/\\()[\]:,–—-]+/g, ' ').trim()
function score(name, term) {
	if (name === term) return 10
	if (name.startsWith(term)) return 8
	if (name.includes(' ' + term)) return 7
	const parts = name.split(' ')
	if (parts.map(p => p[0]).join('').startsWith(term)) return 6
	if (name.includes(term)) return 5
	// Allow one mistyped letter or a swapped pair, e.g. notpead.
	if (term.length >= 4) for (const part of parts) {
		let i = 0
		while (i < term.length && part[i] === term[i]) i++
		const a = part.slice(i), b = term.slice(i)
		if (a.startsWith(b.slice(1)) || a.slice(1).startsWith(b) || a.slice(1).startsWith(b.slice(1)) ||
			a[1] === b[0] && a[0] === b[1] && a.slice(2).startsWith(b.slice(2))) return 3
	}
	return 0
}
const scope = /^(app:|window:|file:|folder:|settings:|snippet:|command:|web:|calc:|[;>?=])\s*/i
function search(text) {
	if (!text) return home
	const prefix = text.match(scope)?.[1].toLowerCase(), query = text.replace(scope, '')
	const type = { ';': 'snippet', '>': 'command', '?': 'web', '=': 'calc' }[prefix] || prefix?.slice(0, -1)
	if (type === 'web') {
		if (query) return [{ type, name: 'Search the Web', detail: query }]
		message('Search the Web', 'Type a search to preview it here. Nothing is sent.')
		return []
	}
	if (!type || type === 'calc') {
		const n = calculate(query, type === 'calc')
		if (n !== null && Number.isFinite(n)) return [{ type: 'calc', name: String(Number(n.toPrecision(15))) }]
		if (n !== null || type) {
			message(n !== null ? 'Undefined or out of range' : query ? 'Check the expression' : 'Calculator', 'Try (48 + 12) / 5, 2^8 or 15% of 80.')
			return []
		}
	}
	const saved = snippets.map(s => ({ type: 'snippet', name: s.name, detail: s.text.trim().replace(/\n[\s\S]*/, ' …'), snippet: s }))
	const q = words(query), terms = q.split(' ')
	const matches = []
	for (const item of [...commands, ...saved, ...catalogue]) {
		if (type && (item.type !== type || item.prefix === '>')) continue
		if (!q) { if (type) matches.push(item); continue }
		const name = words(item.name), alias = words(item.snippet?.text || item.alias || (item.type === 'window' ? item.detail : ''))
		const ranks = terms.map(t => Math.max(score(name, t), alias.includes(t) ? 4 : 0))
		if (ranks.includes(0)) continue
		item.rank = q === name ? 100 : ranks.reduce((a, b) => a + b)
		matches.push(item)
	}
	if (q) matches.sort((a, b) => b.rank - a.rank)
	if (!q && type === 'snippet') matches.push(create)
	if (!matches.length) message('No matches', 'Try initials, a file extension or ? followed by a web search.')
	return matches.slice(0, 50)
}

// The same 32 px drawings as Spotlight. Only fixed artwork goes into SVG markup, never a query or snippet.
const tiles = {
	folder: '<path fill="#298fea" d="M0 27V7q0-3 3-3h8q3 0 3 3h15q3 0 3 3v17Z"/><path fill="#e5f6ff" d="M2 9h28v12H2z"/><rect y="11" width="32" height="18" rx="3" fill="#65c5fc"/>',
	snippet: '<path d="m11 11-5 5 5 5m3 3 4-16m3 3 5 5-5 5"/>',
	calc: '<path d="M7 10h6m-3-3v6m9-3h6M8 20l4 4m-4 0 4-4m7 0h6m-6 4h6"/>',
	web: '<circle cx="16" cy="16" r="10"/><ellipse cx="16" cy="16" rx="4" ry="10"/><path d="M6 16h20"/>',
	commands: '<path d="m7 10 6 6-6 6m9 0h9"/>',
	clipboard: '<path d="M9 8h14v18H9zm4 7h6m-6 5h4"/><path fill="white" d="M12 5h8v6h-8z"/>',
	emoji: '<circle cx="16" cy="16" r="10"/><path d="M12 13v1m8-1v1m-9 6q5 5 10 0"/>',
	others: '<path d="M11 23H6V8h20v5M12 14h15v12H12z"/>',
	desktop: '<path d="M6 8h20v15H6zm10 15v3m-5 0h10"/>',
	min: '<path d="M6 8h20v15H6zm5 11h10"/>',
	max: '<path d="M6 8h20v15H6zm0 4h20"/>',
	left: '<path d="M6 8h20v15H6Z"/><path fill="white" d="M6 8h10v15H6z"/>',
	right: '<path d="M6 8h20v15H6Z"/><path fill="white" d="M16 8h10v15H16z"/>',
}
function icon(item) {
	const id = item.icon || item.type, mark = document.createElement('span')
	mark.className = 'glyph ' + id
	mark.setAttribute('aria-hidden', 'true')
	if (id === 'file') mark.textContent = item.name.split('.').pop().toUpperCase()
	else if (tiles[id] || id === 'shot') mark.innerHTML = `<svg viewBox="0 0 32 32">${tiles[id] || tiles.max}</svg>`
	else mark.innerHTML = `<img alt="" src="${id === 'page' || item.href ? 'img/icon-64.png' : `icons/${id}.svg`}">`
	return mark
}

function message(name, detail) {
	info.replaceChildren()
	info.appendChild(document.createElement('b')).textContent = name
	if (detail) info.appendChild(document.createElement('span')).textContent = detail
}
function query(text, focus = true) {
	finder.hidden = false
	editor.hidden = true
	input.value = text
	render()
	if (focus) input.focus({ preventScroll: true })
}
function render() {
	info.replaceChildren()
	foot.replaceChildren()
	list.replaceChildren()
	input.removeAttribute('aria-activedescendant')
	const text = input.value.trim(), esc = $('.esc', finder)
	esc.disabled = !dialog.open && !input.value
	esc.setAttribute('aria-label', dialog.open ? 'Close Spotlight' : 'Clear search')
	for (const b of examples) b.toggleAttribute('data-current', $('code', b).textContent === text)
	results = search(text)
	input.setAttribute('aria-expanded', !!results.length)
	for (const [i, item] of results.entries()) {
		const row = list.appendChild(document.createElement('li'))
		row.id = 'match-' + i
		row.setAttribute('role', 'option')
		row.setAttribute('aria-selected', false)
		row.append(icon(item))
		const label = row.appendChild(document.createElement('span'))
		label.appendChild(document.createElement('b')).textContent = item.name
		if (item.detail) label.appendChild(document.createElement('small')).textContent = item.detail
		row.appendChild(document.createElement(item.key ? 'kbd' : 'span')).textContent = item.key || labels[item.type]
		// Crossing another result on the way to Edit or Copy mustn't change the selection.
		row.onmousedown = e => e.preventDefault()
		row.onclick = e => { select(i); accept(item, e.ctrlKey) }
	}
	selected = -1
	list.scrollTop = 0
	if (results.length) select(0)
}
function select(i) {
	i = clamp(i, 0, results.length - 1)
	if (i === selected || !results.length) return
	list.children[selected]?.setAttribute('aria-selected', false)
	const row = list.children[selected = i], item = results[i]
	row.setAttribute('aria-selected', true)
	input.setAttribute('aria-activedescendant', row.id)
	info.replaceChildren()
	foot.replaceChildren()
	function action(key, label, run) {
		const button = foot.appendChild(document.createElement('button'))
		button.appendChild(document.createElement('span')).textContent = key + ' to '
		button.append(label)
		button.onclick = run
	}
	const copy = item.snippet || item.type === 'calc'
	action('Enter', copy ? 'copy' : item.href ? 'go' : item.prefix || item === create ? 'open' : 'preview', () => accept(item))
	if (copy) action('Ctrl+Enter', 'paste', () => accept(item, true))
	if (item.snippet) action('Ctrl+E', 'edit', () => edit(item.snippet))
	if (item.type === 'file' || item.type === 'folder') {
		action('Ctrl+Enter', 'show in Explorer', () => accept(item, true))
		action('Ctrl+Shift+C', 'copy path', () => copyText(item, item.detail + '\\' + item.name))
	}
	if (results === home) action('Ctrl+N', 'create a snippet', () => edit())
	foot.appendChild(document.createElement('span')).textContent = `${i + 1} of ${results.length}`
}
async function copyText(item, text) {
	try {
		await navigator.clipboard.writeText(text)
		if (results[selected] === item) message('Copied to the clipboard')
	} catch {
		if (results[selected] === item) message('Select the text to copy it', text)
	}
}
function accept(item, secondary = false) {
	if (!item) return
	if (item.prefix) return query(item.prefix)
	if (item === create) return edit()
	if (item.href) {
		dialog.close()
		location.assign(item.href)
		return
	}
	if (item.snippet || item.type === 'calc') {
		const text = item.snippet?.text || item.name
		if (secondary) message('Notepad · sample paste', text)
		else copyText(item, text)
	} else if (item.type === 'web') message('Your default browser would search for:', item.detail)
	else if (item.type === 'file' || item.type === 'folder') message(secondary ? 'Show in File Explorer' : 'Open on the sample PC', item.detail + '\\' + item.name)
	else if (item.preview) message(item.preview)
	else message(item.type === 'window' ? 'Switch to this window on the sample PC' : 'Open on the sample PC', item.name)
}

// The demo's snippets last until reload. Keep their text out of storage, URLs and HTML.
const notice = $('[role=status]', editor)
$('.spot-line', editor).prepend(icon(create))
function edit(snippet) {
	editing = snippet
	finder.hidden = true
	editor.hidden = false
	title.value = snippet?.name || ''
	code.value = snippet?.text || ''
	remove.hidden = !snippet
	notice.textContent = 'Ctrl+Enter to save until reload'
	;(snippet ? code : title).focus()
}
editor.onsubmit = e => {
	e.preventDefault()
	const name = title.value.trim()
	if (!words(name)) { notice.textContent = 'Give the snippet a searchable name.'; return title.focus() }
	if (!code.value.trim()) { notice.textContent = 'Type or paste some code or text.'; return code.focus() }
	if (snippets.some(s => s !== editing && s.name.toLowerCase() === name.toLowerCase())) {
		notice.textContent = 'That name is taken. Choose another.'
		return title.focus()
	}
	const snippet = { name, text: code.value }
	if (editing) Object.assign(editing, snippet)
	else snippets.push(snippet)
	query(';' + name)
}
remove.onclick = () => {
	if (!confirm(`Delete the snippet “${editing.name}” from this demo?`)) return
	snippets.splice(snippets.indexOf(editing), 1)
	query(';')
}
editor.onkeydown = e => {
	if (e.isComposing) return
	if (e.ctrlKey && (e.key === 'Enter' || e.key === 's')) { e.preventDefault(); editor.requestSubmit() }
	else if (e.key === 'Enter' && e.target === title) { e.preventDefault(); code.focus() }
}
new ResizeObserver(([entry]) => {
	input.placeholder = entry.contentRect.width < 380 ? 'Search Spotlight' : 'Search apps, files and commands'
}).observe(input)
input.oninput = render
input.onkeydown = e => {
	if (e.isComposing) return
	const item = results[selected], key = e.key.toLowerCase()
	if (['arrowup', 'arrowdown', 'pageup', 'pagedown'].includes(key)) {
		const step = key.startsWith('page') ? 5 : 1
		select(selected + (key.endsWith('up') ? -step : step))
		list.children[selected]?.scrollIntoView({ block: 'nearest', behavior: 'instant' })
	} else if (key === 'enter') accept(item, e.ctrlKey)
	else if (e.ctrlKey && key === 'n') edit()
	else if (e.ctrlKey && key === 'e' && item?.snippet) edit(item.snippet)
	else if (e.ctrlKey && e.shiftKey && key === 'c' && ['file', 'folder'].includes(item?.type)) copyText(item, item.detail + '\\' + item.name)
	else if (e.ctrlKey && key === 'f') {
		const text = input.value.trim()
		query('file:' + text.replace(scope, ''))
		if (/^file:/i.test(text)) input.setSelectionRange(5, input.value.length)
	} else return
	e.preventDefault()
}

function escape() {
	if (!editor.hidden) query(input.value)
	else if (dialog.open) dialog.close()
	else if (input.value) query('')
	else input.blur()
}
for (const b of $$('.esc', panel)) b.onclick = escape
panel.onkeydown = e => { if (e.key === 'Escape' && !e.isComposing) { e.preventDefault(); escape() } }
for (const b of examples) {
	b.disabled = false
	b.onclick = () => {
		query($('code', b).textContent, !matchMedia('(pointer: coarse)').matches)
		panel.scrollIntoView({ block: 'nearest' })
	}
}
function launch() {
	shut()
	dialog.prepend(panel)
	dialog.showModal()
	query('')
}
$('.status .search').onclick = launch
dialog.onclick = e => { if (e.target === dialog || e.target.closest('a')) dialog.close() }
dialog.onclose = () => {
	desk.append(panel)
	query('', false)
}
addEventListener('keydown', e => {
	if (e.altKey && !e.ctrlKey && e.code === 'Space' && !root.classList.contains('off')) {
		e.preventDefault()
		if (!e.repeat) dialog.open ? dialog.close() : launch()
	}
})
panel.hidden = false
render()
}
