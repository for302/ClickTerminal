'use strict'
const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const {spawnSync} = require('node:child_process')
const profile = fs.mkdtempSync(path.join(require('node:os').tmpdir(), 'ctux-test-'))
const key = require('node:crypto').randomUUID()
const root = path.join(profile,'AppData','Local','ClickTerminal','agents',key)
const env = {...process.env, USERPROFILE:profile, WT_SESSION:key, CODEX_HOME:'', CLAUDE_CONFIG_DIR:''}
function run(action, tool, data, args = []) {
  const result = spawnSync(process.execPath,[path.join(__dirname,'ctux-agent.cjs'), action, tool, ...args],
    {env, input:JSON.stringify(data), encoding:'utf8'})
  assert.equal(result.status,0,result.stderr)
  return result.stdout
}
const read = (file = root+'.json') => JSON.parse(fs.readFileSync(file,'utf8'))
const event = (tool, hook_event_name, data) => {
  run('record', tool, {session_id:tool, hook_event_name, ...data})
  return read()
}
try {
  const original = {statusLine:{type:'command',command:'C:/python/python.exe C:/user/statusline-command.py'}, hooks:{Stop:[{hooks:[{command:'other'}]}]}}
  const settings = path.join(profile,'.claude','settings.json')
  fs.mkdirSync(path.dirname(settings))
  fs.writeFileSync(settings,JSON.stringify(original))
  for (const tool of ['claude','gemini','codex']) {
    run('install',tool)
    run('install',tool)
  }
  assert.equal(read(settings).hooks.Stop.length,2)
  assert.ok(read(settings).statusLine.command.includes('status claude'))
  const file = path.join(profile,'rollout.jsonl')
  const count = n => JSON.stringify({type:'event_msg',payload:{type:'token_count',info:{
    model_context_window:200000, total_token_usage:{total_tokens:900000},last_token_usage:{total_tokens:n}}}})
  fs.writeFileSync(file,count(999)+'\n'+count(40000)+'\n{"type":')
  assert.equal(event('codex','UserPromptSubmit',{transcript_path:file}).used,40000)
  assert.equal(event('codex','PostModelRequest',{status:'completed',token_usage:{total_tokens:47000}}).used,47000)
  assert.equal(event('codex','Stop').total,200000)
  assert.equal(event('codex','SessionEnd').total,undefined)
  event('gemini','BeforeAgent')
  const after = model => event('gemini','AfterModel',{llm_request:{model},llm_response:{usageMetadata:{totalTokenCount:524288}}})
  assert.equal(after('gemini-2.5-pro').total,1048576)
  assert.equal(event('gemini','AfterAgent').used,524288)
  assert.equal(after('unknown').total,undefined)
  event('claude','SessionStart')
  const data = {session_id:'claude',context_window:{context_window_size:200000,used_percentage:35}}
  const echo = path.join(profile,'echo.cjs')
  fs.writeFileSync(echo,"process.stdin.pipe(process.stdout)")
  assert.equal(run('status','claude',data,[process.execPath,echo]),JSON.stringify(data))
  assert.equal(read(root+'.ctx').used,70000)
  event('claude','SessionEnd')
  assert.ok(!fs.existsSync(root+'.ctx'))
  for (const tool of ['claude','gemini','codex']) run('uninstall',tool)
  assert.deepEqual(read(settings),original)
  console.log('PASS: three CLI adapters, latest usage, unknown limit, status forwarding, session cleanup, install and restore')
} finally {fs.rmSync(profile,{recursive:true,force:true})}
