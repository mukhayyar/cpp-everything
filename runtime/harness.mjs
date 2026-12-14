// cpp-everything harness for TypeScript/JavaScript originals: inspect, run and time them.
import { readFileSync } from 'node:fs'
import { pathToFileURL } from 'node:url'

function normType(text) {
  if (text === undefined) return null
  const t = text.replace(/\s+/g, '').replace(/^readonly/, '')
  if (t === 'string') return 'str'
  if (t === 'number') return 'float'
  if (t === 'boolean') return 'bool'
  if (t === 'void' || t === 'undefined') return 'none'
  if (t === 'string[]' || t === 'Array<string>' || t === 'ReadonlyArray<string>') return 'list[str]'
  if (t === 'number[]' || t === 'Array<number>' || t === 'ReadonlyArray<number>') return 'list[float]'
  return '?' + t
}

function inspectFile(file) {
  const info = { file, functions: [], imports: [], classes: 0, error: null }
  let source
  try {
    source = readFileSync(file, 'utf8')
  } catch (error) {
    info.error = String(error)
    return info
  }
  for (const m of source.matchAll(/^\s*import\s[^'"]*['"]([^'"]+)['"]/gm)) info.imports.push(m[1])
  info.classes = [...source.matchAll(/^\s*export\s+(?:default\s+)?class\s/gm)].length
  const pattern = /^export\s+(async\s+)?function\s+([A-Za-z_][\w]*)\s*\(([^)]*)\)\s*(?::\s*([^{]+?))?\s*\{/gm
  for (const m of source.matchAll(pattern)) {
    const entry = { name: m[2], params: [], ret: null, skip: null, risks: [], sig: m[0].replace(/\s*\{$/, '').trim() }
    if (m[1]) entry.skip = 'async function'
    for (const raw of m[3].split(',').map((p) => p.trim()).filter(Boolean)) {
      const colon = raw.indexOf(':')
      const name = (colon < 0 ? raw : raw.slice(0, colon)).trim()
      const rest = colon < 0 ? undefined : raw.slice(colon + 1)
      const hasDefault = rest !== undefined && rest.includes('=')
      const kind = normType(hasDefault ? rest.split('=')[0] : rest)
      entry.params.push({ name: name.replace(/[?.]/g, ''), type: kind ?? '?' })
      if (entry.skip) continue
      if (name.startsWith('...')) entry.skip = 'rest parameter'
      else if (name.endsWith('?') || hasDefault) entry.skip = `optional parameter \`${name}\``
      else if (kind === null) entry.skip = `parameter \`${name}\` has no type`
      else if (kind.startsWith('?') || kind === 'none') entry.skip = `parameter type \`${kind.replace('?', '')}\` is not supported`
    }
    const ret = normType(m[4])
    entry.ret = ret ?? '?'
    if (!entry.skip) {
      if (ret === null) entry.skip = 'no return type'
      else if (ret.startsWith('?')) entry.skip = `return type \`${ret.slice(1)}\` is not supported`
    }
    const body = source.slice(m.index, source.indexOf('\n}', m.index) + 2)
    if (/console\.|process\.|require\(|fetch\(/.test(body)) entry.risks.push('io')
    if (/Date\.now|new Date\(\)|performance\./.test(body)) entry.risks.push('clock')
    if (/Math\.random|crypto\./.test(body)) entry.risks.push('random')
    info.functions.push(entry)
  }
  return info
}

function ser(v) {
  if (v === undefined || v === null) return 'null'
  if (typeof v === 'number') {
    if (Number.isNaN(v)) return '{"$f":"nan"}'
    if (!Number.isFinite(v)) return v > 0 ? '{"$f":"inf"}' : '{"$f":"-inf"}'
    if (Object.is(v, -0)) return '-0.0'
    const s = String(v)
    return /^-?\d+$/.test(s) ? s + '.0' : s // every JS number is a double
  }
  if (typeof v === 'bigint') return v.toString()
  if (typeof v === 'string' || typeof v === 'boolean') return JSON.stringify(v)
  if (Array.isArray(v)) return '[' + v.map(ser).join(',') + ']'
  if (typeof v === 'object') return '{' + Object.entries(v).map(([k, x]) => JSON.stringify(k) + ':' + ser(x)).join(',') + '}'
  throw new TypeError(`result of type ${typeof v} cannot be recorded`)
}

function dec(v) {
  if (Array.isArray(v)) return v.map(dec)
  if (v && typeof v === 'object' && Object.keys(v).length === 1 && '$f' in v) return Number(v.$f.replace('inf', 'Infinity'))
  return v
}

function readRequests() {
  return readFileSync(0, 'utf8').split('\n').filter((line) => line.trim()).map((line) => JSON.parse(line))
}

async function run(file) {
  const realWrite = process.stdout.write.bind(process.stdout)
  const module = await import(pathToFileURL(file).href)
  const out = []
  process.stdout.write = () => true // the original's prints must not reach the result stream
  for (const request of readRequests()) {
    let result
    try {
      result = '{"ok":' + ser(module[request.fn](...request.args.map(dec))) + '}'
    } catch (error) {
      const cls = error && error.constructor ? error.constructor.name : 'Error'
      result = '{"err":{"class":' + JSON.stringify(cls) + ',"message":' + JSON.stringify(String(error?.message ?? error)) + '}}'
    }
    out.push(result)
  }
  process.stdout.write = realWrite
  process.stdout.write(out.join('\n') + '\n')
}

async function bench(file, minMs) {
  const module = await import(pathToFileURL(file).href)
  const calls = readRequests().map((r) => [module[r.fn], r.args.map(dec)])
  const onePass = (rounds) => {
    const start = process.hrtime.bigint()
    for (const [fn, args] of calls) {
      for (let i = 0; i < rounds; i++) {
        try { fn(...args) } catch {}
      }
    }
    return Number(process.hrtime.bigint() - start)
  }
  onePass(1)
  onePass(200) // let the JIT see the code first
  const once = Math.max(onePass(1), 1)
  const rounds = Math.floor(Math.max(1, Math.min(5e7, (minMs * 1e6) / once)))
  let best = Infinity
  for (let i = 0; i < 3; i++) best = Math.min(best, onePass(rounds))
  console.log(JSON.stringify({ calls: rounds * calls.length, ns: best }))
}

const [mode, ...rest] = process.argv.slice(2)
if (mode === 'inspect') for (const file of rest) console.log(JSON.stringify(inspectFile(file)))
else if (mode === 'run') await run(rest[0])
else if (mode === 'bench') await bench(rest[0], Number(rest[2]))
else process.exit(2)
