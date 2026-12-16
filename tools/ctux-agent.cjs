// Optional local hooks for Claude Code, Gemini CLI and Codex CLI on Windows.
'use strict'
const fs = require('node:fs')
const path = require('node:path')
const [action, tool] = process.argv.slice(2)
const profile = process.env.USERPROFILE
const root = path.join(profile, 'AppData', 'Local', 'ClickTerminal')
const dir = path.join(root, 'agents')
const claude = tool === 'claude'
const gemini = tool === 'gemini'
const events = gemini ? ['SessionStart', 'BeforeAgent', 'AfterModel', 'AfterAgent', 'SessionEnd'] : ['SessionStart', 'UserPromptSubmit', 'PermissionRequest', 'PostToolUse', 'Stop', 'SessionEnd',
  ...(claude ? ['PreToolUse', 'PostToolUseFailure', 'PermissionDenied', 'StopFailure'] : ['Interrupt','PostModelRequest'])]

function atomic(file, text) {
  const tmp = file + '.' + process.pid + '.tmp'
  try {
    fs.writeFileSync(tmp, text, { flag: 'wx' })
    fs.renameSync(tmp, file)
  } finally { fs.rmSync(tmp, {force:true}) }
}

function usage(used, total) {
  if (Number.isSafeInteger(total) && total > 0 && total <= 0xffffffff &&
      Number.isSafeInteger(used) && used >= 0 && used <= 0xffffffff) return {used, total}
}

// Only read a bounded tail of the session named by Codex, never a nearby project's log.
function codexUsage(file) {
  if (typeof file !== 'string' || !path.isAbsolute(file) || !file.endsWith('.jsonl')) return
  let fd
  try {
    fd = fs.openSync(file, 'r')
    const size = fs.fstatSync(fd).size
    const tail = Buffer.alloc(Math.min(size, 2 * 1024 * 1024))
    const n = fs.readSync(fd, tail, 0, tail.length, size - tail.length)
    for (const line of tail.toString('utf8', 0, n).split('\n').reverse()) {
      if (!line.includes('"token_count"')) continue
      try {
        const {type, payload} = JSON.parse(line)
        if (type !== 'event_msg' || payload?.type !== 'token_count') continue
        const info = payload.info
        if (info) return usage(info.last_token_usage?.total_tokens, info.model_context_window)
      } catch {} // Partial final line.
    }
  } catch {} finally { if (fd !== undefined) fs.closeSync(fd) }
}

function geminiUsage(d) {
  const model = d.llm_request?.model || ''
  const meta = d.llm_response?.usageMetadata
  // Gemini CLI core/tokenLimits.ts. Never substitute a quota or cumulative session count.
  const limit = d.llm_request?.context_window_size ??
    (/^(?:models\/)?gemini-(?:2\.5|3(?:\.\d+)?)-(?:flash|pro)(?:-|$)/i.test(model) ? 1048576 : undefined)
  return usage(meta?.totalTokenCount ?? meta?.promptTokenCount, limit)
}

function publishClaude(input) {
  const key = (process.env.WT_SESSION || '').toLowerCase()
  if (!/^[\da-f]{8}(-[\da-f]{4}){3}-[\da-f]{12}$/.test(key)) return
  const {context_window: cw, session_id: session} = JSON.parse(input)
  if (!session || !Number.isFinite(cw?.used_percentage)) return
  const value = usage(Math.round(cw.context_window_size * cw.used_percentage / 100), cw.context_window_size)
  if (value) atomic(path.join(dir, key + '.ctx'), JSON.stringify({session, ...value}))
}

function statusLine() {
  const input = fs.readFileSync(0)
  try { publishClaude(input) } catch {}
  // Forward unchanged bytes to the user's existing program, without a shell.
  const [exe, ...args] = process.argv.slice(4)
  if (exe) {
    const result = require('node:child_process').spawnSync(exe, args,
      { input, windowsHide:true, stdio:['pipe','inherit','inherit'] })
    process.exitCode = result.status ?? 1
  }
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
  const start = ['SessionStart','UserPromptSubmit','BeforeAgent'].includes(event)
  const same = prev.session === session && prev.tool === tool && prev.phase !== 'exited'
  let context = same ? usage(prev.used, prev.total) : undefined
  if (event === 'SessionStart') context = undefined
  if (tool === 'codex' && event !== 'SessionEnd') {
    context = codexUsage(d.transcript_path) ?? context
    if (event === 'PostModelRequest' && d.status === 'completed' && context)
      context = usage(d.token_usage?.total_tokens, context.total) ?? context
  }
  if (event === 'AfterModel') {
    const next = geminiUsage(d)
    if (!next && !d.llm_response?.usageMetadata) return
    context = next
  }
  if (!start && prev.session && (session !== prev.session || prev.tool !== tool || prev.phase === 'exited')) return
  if (!start && d.turn_id && prev.turn && d.turn_id !== prev.turn) return
  const turn = d.turn_id || (start ? '' : prev.turn)
  let phase = 'running'
  if (event === 'PreToolUse' && d.tool_name !== 'AskUserQuestion') return
  if (event === 'PermissionRequest' || event === 'PreToolUse') phase = 'attention'
  if (event === 'SessionStart' || event === 'Interrupt') phase = 'unknown'
  if (event === 'Stop' || event === 'AfterAgent') phase = 'idle'
  if (event === 'StopFailure') phase = 'error'
  if (event === 'SessionEnd') phase = 'exited'
  if (phase === 'running' && !start && prev.phase !== 'attention' && event !== 'AfterModel') {
    if (!context || (context.used === prev.used && context.total === prev.total)) return
    phase = prev.phase || phase
  }
  if (phase === 'running' && !start && prev.request && d.tool_use_id && prev.request !== d.tool_use_id) return
  const request = phase === 'attention' ? d.tool_use_id : undefined
  const revision = Math.max(Date.now(), Number(prev.revision || 0) + 1)
  atomic(file, JSON.stringify({tool, phase, session, revision, turn, request, ...(phase === 'exited' ? {} : context)}))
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
  const config = gemini ? path.join(profile,'.gemini','settings.json') : claude ? path.join(process.env.CLAUDE_CONFIG_DIR || path.join(profile,'.claude'), 'settings.json')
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
  const legacy = '"' + process.execPath.replaceAll('\\','/') + '" "' + script.replaceAll('\\','/') + '" record ' + tool
  const command = claude ? legacy : 'node "' + script.replaceAll('\\','/') + '" record ' + tool
  if (/[$\x60%!]/.test(command)) throw Error('Unsupported shell character in installation path')
  const original = JSON.stringify(data)
  for (const event of events) {
    const entries = data.hooks[event] ?? []
    if (!Array.isArray(entries)) throw Error('Invalid hook group for ' + event)
    const keep = entries.filter(g => !(g?.hooks?.length === 1 && [command,legacy].includes(g.hooks[0]?.command)))
    if (install) {
      const group = {hooks:[{type:'command',command,timeout:gemini ? 3000 : 3}]}
      if (event === 'PreToolUse') group.matcher = '^AskUserQuestion$'
      keep.push(group)
    }
    if (keep.length) data.hooks[event] = keep
    else if (entries.length) delete data.hooks[event]
  }
  if (claude) {
    const prefix = legacy.replace(/ record claude$/, ' status claude')
    const old = data.statusLine?.command
    // Wrap only a plain, absolute Python invocation. Leave custom shell syntax intact.
    if (install && typeof old === 'string' && /^[a-z]:\/[\w./-]+\/python(?:3)?\.exe [a-z]:\/[\w./-]+\.py$/i.test(old))
      data.statusLine.command = prefix + ' ' + old
    if (!install && old?.startsWith(prefix + ' ')) data.statusLine.command = old.slice(prefix.length + 1)
  }
  if (install) {
    fs.mkdirSync(dir, {recursive:true})
    fs.mkdirSync(path.dirname(config), {recursive:true})
    atomic(script, fs.readFileSync(__filename))
  }
  if (original === JSON.stringify(data)) return
  if (!Object.keys(data.hooks).length) delete data.hooks
  if (install && fs.existsSync(config)) fs.copyFileSync(config, config + '.ctux-' + Date.now() + '.bak', fs.constants.COPYFILE_EXCL)
  const updated = JSON.stringify(data,null,2) + '\n'
  try { atomic(config, updated) } catch (error) {
    // Some Windows clients allow writes but keep the settings file open without FILE_SHARE_DELETE.
    if (process.platform !== 'win32' || error.code !== 'EPERM' || !install ||
        !fs.lstatSync(config).isFile() || fs.readFileSync(config,'utf8') !== before) throw error
    try {
      fs.writeFileSync(config,updated)
      if (fs.readFileSync(config,'utf8') !== updated) throw Error('Configuration verification failed')
    } catch (failure) {
      fs.writeFileSync(config,before)
      throw failure
    }
  }
  console.log(action, config)
}

if (action === 'status' && claude) statusLine()
else if (!['claude','codex','gemini'].includes(tool) || !['record','install','uninstall'].includes(action)) {
  console.error('node tools/ctux-agent.cjs install|uninstall claude|codex|gemini')
  process.exitCode = 1
} else if (action === 'record') {
  try { record() } catch {} // Never interrupt the CLI.
  if (gemini) process.stdout.write('{}')
} else configure()
