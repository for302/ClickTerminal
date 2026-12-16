// Optional local hooks for Claude Code and Codex CLI on Windows.
'use strict'
const fs = require('node:fs')
const path = require('node:path')
const [action, tool] = process.argv.slice(2)
const profile = process.env.USERPROFILE
const root = path.join(profile, 'AppData', 'Local', 'ClickTerminal')
const dir = path.join(root, 'agents')
const claude = tool === 'claude'
const events = ['SessionStart', 'UserPromptSubmit', 'PermissionRequest', 'PostToolUse', 'Stop', 'SessionEnd',
  ...(claude ? ['PreToolUse', 'PostToolUseFailure', 'PermissionDenied', 'StopFailure'] : ['Interrupt'])]

function atomic(file, text) {
  const tmp = file + '.' + process.pid + '.tmp'
  try {
    fs.writeFileSync(tmp, text, { flag: 'wx' })
    fs.renameSync(tmp, file)
  } finally { fs.rmSync(tmp, {force:true}) }
}

function record() {
  const key = (process.env.WT_SESSION || '').toLowerCase()
  if (!/^[\da-f]{8}(-[\da-f]{4}){3}-[\da-f]{12}$/.test(key)) return
  const d = JSON.parse(fs.readFileSync(0, 'utf8'))
  const event = d.hook_event_name
  const session = d.session_id
  if (!events.includes(event) || typeof session !== 'string' || !session || session.length > 128 || d.agent_id || d.subagent_id) return
  const file = path.join(dir, key + '.json')
  let prev = {}
  try { prev = JSON.parse(fs.readFileSync(file,'utf8')) } catch {}
  const start = event === 'SessionStart' || event === 'UserPromptSubmit'
  if (!start && prev.session && (session !== prev.session || prev.tool !== tool || prev.phase === 'exited')) return
  if (!start && d.turn_id && prev.turn && d.turn_id !== prev.turn) return
  const turn = d.turn_id || (start ? '' : prev.turn)
  let phase = 'running'
  if (event === 'PreToolUse' && d.tool_name !== 'AskUserQuestion') return
  if (event === 'PermissionRequest' || event === 'PreToolUse') phase = 'attention'
  if (event === 'SessionStart' || event === 'Interrupt') phase = 'unknown'
  if (event === 'Stop') phase = 'idle'
  if (event === 'StopFailure') phase = 'error'
  if (event === 'SessionEnd') phase = 'exited'
  if (phase === 'running' && !start && prev.phase !== 'attention') return
  if (phase === 'running' && !start && prev.request && d.tool_use_id && prev.request !== d.tool_use_id) return
  const request = phase === 'attention' ? d.tool_use_id : undefined
  const revision = Math.max(Date.now(), Number(prev.revision || 0) + 1)
  atomic(file, JSON.stringify({tool, phase, session, revision, turn, request}))
  if (phase === 'exited') fs.rmSync(path.join(dir,key+'.ctx'), {force:true})
  if (event === 'SessionStart') {
    for (const name of fs.readdirSync(dir)) {
      if (!/^[a-f0-9-]{36}\.(json|ctx)$/.test(name)) continue
      const old = path.join(dir, name)
      if (Date.now() - fs.statSync(old).mtimeMs > 7 * 86400000) fs.rmSync(old, {force:true})
    }
  }
}

function configure() {
  const config = claude ? path.join(process.env.CLAUDE_CONFIG_DIR || path.join(profile,'.claude'), 'settings.json')
    : path.join(process.env.CODEX_HOME || path.join(profile,'.codex'), 'hooks.json')
  const script = path.join(root, 'ctux-agent.cjs')
  const install = action === 'install'
  if (!install && !fs.existsSync(config)) return
  const before = fs.existsSync(config) ? fs.readFileSync(config,'utf8') : '{}'
  const data = JSON.parse(before.replace(/^\uFEFF/, ''))
  const object = v => v && typeof v === 'object' && !Array.isArray(v)
  if (!object(data) || ('hooks' in data && !object(data.hooks))) throw Error('Invalid hooks configuration')
  if (!data.hooks && !install) return
  data.hooks ||= {}
  const command = '"' + process.execPath.replaceAll('\\','/') + '" "' + script.replaceAll('\\','/') + '" record ' + tool
  if (/[$\x60%!]/.test(command)) throw Error('Unsupported shell character in installation path')
  const original = JSON.stringify(data)
  for (const event of events) {
    const entries = data.hooks[event] ?? []
    if (!Array.isArray(entries)) throw Error('Invalid hook group for ' + event)
    const keep = entries.filter(g => !(g?.hooks?.length === 1 && g.hooks[0]?.command === command))
    if (install) {
      const group = {hooks:[{type:'command',command,timeout:3}]}
      if (event === 'PreToolUse') group.matcher = '^AskUserQuestion$'
      keep.push(group)
    }
    if (keep.length) data.hooks[event] = keep
    else if (entries.length) delete data.hooks[event]
  }
  if (install) {
    fs.mkdirSync(dir, {recursive:true})
    fs.mkdirSync(path.dirname(config), {recursive:true})
    atomic(script, fs.readFileSync(__filename))
  }
  if (original === JSON.stringify(data)) return
  if (!Object.keys(data.hooks).length) delete data.hooks
  if (install && fs.existsSync(config)) fs.copyFileSync(config, config + '.ctux-' + Date.now() + '.bak', fs.constants.COPYFILE_EXCL)
  atomic(config, JSON.stringify(data,null,2) + '\n')
  console.log(action, config)
}

if (!['claude','codex'].includes(tool) || !['record','install','uninstall'].includes(action)) {
  console.error('node tools/ctux-agent.cjs install|uninstall claude|codex')
  process.exitCode = 1
} else if (action === 'record') {
  try { record() } catch {} // Never interfere with the CLI or write to its stdout.
} else configure()
