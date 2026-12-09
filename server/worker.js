// MLESP offsets server - Cloudflare Worker.
//
// Serves field offsets per game build, but only to customers with a valid
// licence. This is the "later" phase: it exists so the offsets are not sitting
// in a binary you ship, and so a leaked key can be revoked from the KeyAuth
// panel.
//
// Storage is a KV namespace named OFFSETS:
//     key   = the build tag (liblogic.so=...;libil2cpp.so=...;libunity.so=...;)
//     value = JSON offsets
//
// Endpoints
//   GET  /api/offsets?build=<tag>   header: X-License: <key>
//        -> 200 {build, offsets}   licence valid
//        -> 403             licence rejected / no entitlements
//        -> 404             no offsets stored for that build ("pending update")
//   GET  /api/health                -> {ok:true}
//   GET  /api/builds                header: X-Admin: <ADMIN_TOKEN> -> list
//   PUT  /api/offsets               header: X-Admin: <ADMIN_TOKEN>
//        body {build, offsets:{...}} -> stores it
//   DELETE /api/offsets             header: X-Admin: <ADMIN_TOKEN>
//        body {build} -> removes it
//   GET  /                           -> the admin page (this file's ADMIN_HTML)
//
// Secrets (set with `wrangler secret put <NAME>`):
//   KEYAUTH_NAME, KEYAUTH_OWNERID, KEYAUTH_VER, ADMIN_TOKEN

const KEYAUTH_URL = 'https://keyauth.win/api/1.2/';

function json(data, status = 200) {
  return new Response(JSON.stringify(data, null, 2), {
    status,
    headers: {
      'Content-Type': 'application/json',
      'Access-Control-Allow-Origin': '*',
      'Cache-Control': 'no-store',
    },
  });
}

// KeyAuth is picky: form-encoded bodies only, it identifies the app by
// name + ownerid (not an "appid"), and every call after init must echo back
// the sessionid it handed out.
async function keyauth(type, fields) {
  const body = new URLSearchParams({
    type,
    name: env('KEYAUTH_NAME'),
    ownerid: env('KEYAUTH_OWNERID'),
    ver: env('KEYAUTH_VER') || '1.0',
    hwid: fields.hwid || '',
    username: fields.username || '',
    sessionid: fields.sessionid || '',
  });
  if (fields.key) body.set('key', fields.key);

  const res = await fetch(KEYAUTH_URL, {
    method: 'POST',
    headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
    body: body.toString(),
  });
  return res.json();
}

function env(name) {
  // Wrangler exposes secrets on globalThis.env; bindings on globalThis.
  const e = globalThis.env || {};
  return e[name] !== undefined ? e[name] : '';
}

// The client derives its account name from the HWID, so the server does the same.
function accountFor(hwid) {
  return 'mlesp-' + String(hwid || '').slice(0, 12);
}

async function verifyLicence(key, hwid) {
  if (!key || !hwid) return { ok: false, why: 'missing licence key or hwid' };

  const username = accountFor(hwid);
  const init = await keyauth('init', { hwid, username });
  if (!init || !init.success || !init.sessionid) {
    return { ok: false, why: (init && init.message) || 'init failed' };
  }
  const check = await keyauth('check', { hwid, username, sessionid: init.sessionid });
  if (!check || !check.success) {
    return { ok: false, why: (check && check.message) || 'licence rejected' };
  }
  return { ok: true, username };
}

const ADMIN_HTML = `<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>MLESP offsets</title>
<style>
  :root{--bg:#14171c;--panel:#1b1f26;--edge:#2a303a;--text:#e6e9ef;--dim:#8a93a3;--accent:#e8453c;--ok:#3dd68c;--err:#ff5c5c}
  *{box-sizing:border-box}
  body{margin:0;background:var(--bg);color:var(--text);font:14px/1.5 "Segoe UI",system-ui,sans-serif;padding:32px}
  .wrap{max-width:820px;margin:0 auto}
  h1{font-size:22px;margin:0 0 4px}h2{font-size:15px;margin:28px 0 10px;color:var(--dim);font-weight:600}
  .sub{color:var(--dim);margin:0 0 24px}
  .card{background:var(--panel);border:1px solid var(--edge);border-radius:12px;padding:18px;margin-bottom:18px}
  label{display:block;font-size:12px;color:var(--dim);margin:12px 0 6px}
  input,textarea{width:100%;background:#0f1116;border:1px solid var(--edge);color:var(--text);
    border-radius:8px;padding:10px;font:13px "Cascadia Mono",Consolas,monospace}
  textarea{min-height:120px;resize:vertical}
  button{background:var(--accent);color:#fff;border:0;border-radius:8px;padding:11px 20px;
    font:600 14px "Segoe UI",sans-serif;cursor:pointer;margin-top:14px}
  button.ghost{background:transparent;border:1px solid var(--edge);color:var(--dim)}
  .ok{color:var(--ok)}.err{color:var(--err)}.dim{color:var(--dim)}
  table{width:100%;border-collapse:collapse;font:12px Consolas,monospace}
  th,td{text-align:left;padding:8px;border-bottom:1px solid var(--edge)}
  th{color:var(--dim);font-weight:600}
  .row{display:flex;gap:10px}.row>*{flex:1}
  code{background:#0f1116;padding:2px 6px;border-radius:4px;color:var(--dim)}
</style></head><body><div class="wrap">
<h1>MLESP offsets</h1>
<p class="sub">Paste a build tag and its offsets. Stored in KV, served only to customers with a valid licence.</p>

<div class="card">
  <h2 style="margin-top:0">Admin token</h2>
  <input id="tok" type="password" placeholder="ADMIN_TOKEN">
  <div class="row" style="margin-top:12px">
    <button class="ghost" onclick="loadAll()">List builds</button>
    <button class="ghost" onclick="del()">Delete build</button>
  </div>
</div>

<div class="card">
  <h2 style="margin-top:0">Add / update a build</h2>
  <label>Build tag</label>
  <input id="build" placeholder="liblogic.so=27607344.1789649470;libil2cpp.so=384760.347158862;libunity.so=25334984.347158862;">
  <div class="row">
    <div><label>Offsets (JSON)</label><textarea id="off">{
  "show": "0x68",
  "logicFighter": "0x3b8",
  "camp": "0xd0",
  "hp": "0x1a4",
  "hpMax": "0x1a8",
  "actorId": "0x68",
  "id": "0x18c",
  "pos": "0x3F4"
}</textarea></div>
  </div>
  <button onclick="save()">Save</button>
  <div id="msg" class="dim" style="margin-top:10px"></div>
</div>

<div class="card">
  <h2 style="margin-top:0">Stored builds</h2>
  <table><thead><tr><th>Build tag</th><th>Updated</th></tr></thead><tbody id="rows"><tr><td colspan="2" class="dim">None yet</td></tr></tbody></table>
</div>

<div class="card dim" style="font-size:13px">
  <b style="color:var(--text)">How to get a build tag and offsets</b>
  <p>Tag: the daemon logs it on every start &mdash; <code>loaded cached layout (&hellip;)</code>.</p>
  <p>Offsets: read them out of the device cache <code>/data/local/tmp/mlesp_layout4.dat</code>, or let the
     daemon do a full discovery once and copy the values from the log
     (<code>se fields camp=0x&hellip;</code>).</p>
</div>
</div>
<script>
const H=()=>document.getElementById('tok').value.trim();
const M=(t,c)=>{const e=document.getElementById('msg');e.textContent=t;e.className=c;};
async function save(){
  let off;try{off=JSON.parse(document.getElementById('off').value);}
  catch(e){return M('Offsets must be valid JSON','err');}
  const r=await fetch('/api/offsets',{method:'PUT',headers:{'X-Admin':H(),'Content-Type':'application/json'},
    body:JSON.stringify({build:document.getElementById('build').value.trim(),offsets:off})});
  const j=await r.json().catch(()=>({}));
  r.ok?M('Saved.','ok'):M(j.error||('HTTP '+r.status),'err');
  if(r.ok)loadAll();
}
async function del(){
  const b=prompt('Build tag to delete:');
  if(!b)return;
  const r=await fetch('/api/offsets',{method:'DELETE',headers:{'X-Admin':H()},body:JSON.stringify({build:b})});
  r.ok?M('Deleted.','ok'):M('Failed','err'); loadAll();
}
async function loadAll(){
  const r=await fetch('/api/builds',{headers:{'X-Admin':H()}});
  if(!r.ok){document.getElementById('rows').innerHTML='<tr><td colspan="2" class="err">Bad admin token</td></tr>';return;}
  const j=await r.json();
  const rows=document.getElementById('rows');
  if(!j.builds||!j.builds.length){rows.innerHTML='<tr><td colspan="2" class="dim">None yet</td></tr>';return;}
  rows.innerHTML=j.builds.map(b=>'<tr><td>'+b.build.replace(/</g,'&lt;')+'</td><td class="dim">'+(b.updated||'')+'</td></tr>').join('');
}
</script></body></html>`;

export default {
  async fetch(request, env, ctx) {
    globalThis.env = env;
    const url = new URL(request.url);
    const path = url.pathname;

    if (request.method === 'OPTIONS') {
      return new Response(null, {
        headers: {
          'Access-Control-Allow-Origin': '*',
          'Access-Control-Allow-Methods': 'GET,PUT,DELETE,OPTIONS',
          'Access-Control-Allow-Headers': 'X-License,X-Admin,Hwid,Content-Type',
        },
      });
    }

    const admin = () => request.headers.get('X-Admin') || '';

    // ---- admin page -------------------------------------------------------
    if (request.method === 'GET' && (path === '/' || path === '/admin')) {
      return new Response(ADMIN_HTML, {
        headers: { 'Content-Type': 'text/html; charset=utf-8' },
      });
    }

    if (path === '/api/health') return json({ ok: true, builds: 'see /admin' });

    // ---- admin: list ------------------------------------------------------
    if (request.method === 'GET' && path === '/api/builds') {
      if (!admin() || admin() !== env('ADMIN_TOKEN')) {
        return json({ error: 'bad admin token' }, 403);
      }
      const list = await env.OFFSETS.list();
      return json({
        builds: list.keys.map((k) => ({ build: k.name, updated: k.metadata && k.metadata.updated })),
      });
    }

    // ---- admin: store -----------------------------------------------------
    if (request.method === 'PUT' && path === '/api/offsets') {
      if (!admin() || admin() !== env('ADMIN_TOKEN')) {
        return json({ error: 'bad admin token' }, 403);
      }
      const body = await request.json().catch(() => null);
      if (!body || !body.build || !body.offsets) {
        return json({ error: 'need {build, offsets}' }, 400);
      }
      await env.OFFSETS.put(body.build, JSON.stringify(body.offsets), {
        metadata: { updated: new Date().toISOString() },
      });
      return json({ ok: true });
    }

    // ---- admin: delete ----------------------------------------------------
    if (request.method === 'DELETE' && path === '/api/offsets') {
      if (!admin() || admin() !== env('ADMIN_TOKEN')) {
        return json({ error: 'bad admin token' }, 403);
      }
      const body = await request.json().catch(() => null);
      if (!body || !body.build) return json({ error: 'need {build}' }, 400);
      await env.OFFSETS.delete(body.build);
      return json({ ok: true });
    }

    // ---- customer: fetch offsets -----------------------------------------
    if (request.method === 'GET' && path === '/api/offsets') {
      const key = request.headers.get('X-License') || url.searchParams.get('key') || '';
      const hwid = request.headers.get('Hwid') || url.searchParams.get('hwid') || '';
      const build = url.searchParams.get('build') || '';

      if (!key) return json({ error: 'missing X-License' }, 403);

      const rec = await env.OFFSETS.get(build, 'json');
      if (!rec) {
        return json({ error: 'no offsets stored for this build yet' }, 404);
      }

      const v = await verifyLicence(key, hwid);
      if (!v.ok) return json({ error: v.why }, 403);

      return json({ build, offsets: rec });
    }

    return json({ error: 'not found' }, 404);
  },
};