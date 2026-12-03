#pragma once

namespace ra::server {

// 控制台页面直接编译进 exe，运行时不需要任何静态文件。
inline constexpr char kAdminConsoleHtml[] = R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>XS Remote Server · 控制台</title>
<style>
:root{
  --canvas:#ffffff; --surface:#ffffff; --muted:#f5f6f8; --hover:#eef0f3;
  --line:#ebedf1; --line-strong:#dce0e6;
  --text:#0f1115; --dim:#5f6673; --faint:#969da9;
  --ink:#111318; --on-ink:#fff;
  --ok:#12a150; --ok-bg:#e8f7ee; --warn:#ba6808; --warn-bg:#fdf5e6; --bad:#d6342c; --bad-bg:#fdeeed;
}
*{box-sizing:border-box}
html,body{margin:0;background:var(--canvas);color:var(--text);
  font-family:"Segoe UI Variable Text","Segoe UI","Microsoft YaHei UI","Microsoft YaHei",system-ui,sans-serif;
  font-size:14px;line-height:1.5;-webkit-font-smoothing:antialiased}
header{position:sticky;top:0;z-index:5;height:56px;display:flex;align-items:center;gap:12px;
  padding:0 24px;background:rgba(255,255,255,.92);backdrop-filter:blur(12px);border-bottom:1px solid var(--line)}
.mark{width:28px;height:28px;border-radius:9px;background:var(--ink);position:relative;flex:none}
.mark:before{content:"";position:absolute;inset:8px 6px 11px 6px;border:1.6px solid #fff;border-radius:2px}
.mark:after{content:"";position:absolute;width:6px;height:6px;border-radius:50%;right:2px;top:2px;background:#0a84ff}
.brand{font-weight:600;letter-spacing:.2px}
.brand small{color:var(--faint);font-weight:400;margin-left:6px}
.spacer{flex:1}
.pill{display:inline-flex;align-items:center;gap:6px;height:26px;padding:0 11px;border-radius:99px;
  background:var(--muted);color:var(--dim);font-size:12px;white-space:nowrap}
.pill .dot{width:6px;height:6px;border-radius:50%;background:var(--faint)}
.pill.ok{background:var(--ok-bg);color:var(--ok)} .pill.ok .dot{background:var(--ok)}
.pill.bad{background:var(--bad-bg);color:var(--bad)} .pill.bad .dot{background:var(--bad)}
main{max-width:1120px;margin:0 auto;padding:28px 24px 64px}
h1{font-size:26px;margin:0 0 4px;font-weight:600;letter-spacing:.2px}
.lead{color:var(--faint);font-size:13px;margin:0 0 22px;font-variant-numeric:tabular-nums}
.cards{display:grid;grid-template-columns:repeat(4,1fr);gap:12px;margin-bottom:18px}
.card{border:1px solid var(--line);border-radius:18px;padding:16px 18px;background:var(--surface)}
.card label{display:block;font-size:12px;color:var(--dim);margin-bottom:6px}
.card b{font-size:28px;font-weight:600;letter-spacing:-.4px}
.card span{display:block;color:var(--faint);font-size:12px;margin-top:2px}
.panel{border:1px solid var(--line);border-radius:18px;background:var(--surface);margin-bottom:16px;overflow:hidden}
.panel h2{margin:0;padding:16px 20px;font-size:15px;font-weight:600;border-bottom:1px solid var(--line);
  display:flex;align-items:center;gap:10px}
.panel h2 .count{color:var(--faint);font-weight:400;font-size:12px}
table{width:100%;border-collapse:collapse}
th,td{text-align:left;padding:11px 20px;font-size:13px;border-bottom:1px solid var(--line)}
th{color:var(--faint);font-weight:400;font-size:12px}
tbody tr:last-child td{border-bottom:0}
tbody tr:hover{background:var(--muted)}
td.mono{font-family:"Cascadia Code",Consolas,"SF Mono",monospace;font-size:12px;color:var(--dim)}
.empty{padding:26px 20px;color:var(--faint);font-size:13px;text-align:center}
.term{background:var(--ink);border-radius:14px;margin:0 16px;padding:14px 16px;height:220px;overflow:auto;
  font-family:"Cascadia Code",Consolas,"SF Mono",monospace;font-size:12.5px;line-height:1.65;color:#e8ecf3;white-space:pre-wrap}
.term .ok{color:#6ee7a8}.term .err{color:#ff9d95}.term .dim{color:#8b93a1}
.cmdbar{display:flex;gap:8px;padding:12px 16px 16px;align-items:center}
.cmdbar .ps{color:var(--faint);font-family:Consolas,monospace;font-size:13px}
input[type=text],input[type=password]{flex:1;height:42px;border:1px solid var(--line);background:var(--muted);border-radius:12px;
  padding:0 14px;font-size:14px;color:var(--text);outline:none;transition:border-color .18s,box-shadow .18s}
input:focus{border-color:#0a84ff;box-shadow:0 0 0 3px rgba(10,132,255,.14);background:#fff}
button{height:38px;padding:0 16px;border-radius:11px;border:1px solid var(--line);background:#fff;color:var(--text);
  font-size:13px;cursor:pointer;transition:background .18s,border-color .18s,transform .08s}
button:hover{background:var(--muted);border-color:var(--line-strong)}
button:active{transform:scale(.985)}
button.primary{background:var(--ink);border-color:var(--ink);color:var(--on-ink)}
button.primary:hover{background:#262a32}
button.danger{color:var(--bad);border-color:#f3d6d3;background:var(--bad-bg)}
.quick{display:flex;flex-wrap:wrap;gap:8px;padding:14px 16px 0}
.quick button{height:32px;padding:0 12px;font-size:12.5px;border-radius:9px;background:var(--muted);border-color:transparent}
.quick button:hover{background:var(--hover)}
.toast{position:fixed;left:50%;bottom:24px;transform:translate(-50%,12px);opacity:0;pointer-events:none;
  background:var(--ink);color:#fff;padding:10px 16px;border-radius:12px;font-size:13px;transition:.22s;z-index:40}
.toast.show{opacity:1;transform:translate(-50%,0)}
.overlay{position:fixed;inset:0;background:rgba(13,15,19,.42);backdrop-filter:blur(6px);z-index:30;
  display:flex;align-items:center;justify-content:center;padding:24px}
.overlay[hidden]{display:none}
.dialog{width:380px;max-width:100%;background:#fff;border-radius:20px;border:1px solid var(--line);
  box-shadow:0 24px 70px rgba(16,20,28,.18);padding:28px}
.dialog .lock{width:44px;height:44px;border-radius:14px;background:var(--ink);position:relative;margin-bottom:16px}
.dialog .lock:before{content:"";position:absolute;left:13px;right:13px;top:11px;height:12px;border:1.8px solid #fff;border-top:0;border-radius:0 0 4px 4px}
.dialog .lock:after{content:"";position:absolute;left:16px;right:16px;top:8px;height:10px;border:1.8px solid #fff;border-bottom:0;border-radius:6px 6px 0 0}
.dialog h3{margin:0 0 6px;font-size:18px;font-weight:600}
.dialog p{margin:0 0 18px;color:var(--faint);font-size:13px}
.dialog form{display:flex;flex-direction:column;gap:10px}
.dialog .err{color:var(--bad);font-size:12.5px;min-height:18px}
.stopped .dialog .lock{background:var(--bad)}
.stopped .dialog .lock:before,.stopped .dialog .lock:after{display:none}
.stopped .dialog .lock{display:flex;align-items:center;justify-content:center;color:#fff;font-size:24px}
@media (max-width:820px){.cards{grid-template-columns:repeat(2,1fr)}.term{height:180px}}
</style>
</head>
<body>
<header>
  <div class="mark"></div>
  <div class="brand">XS Remote <small>Server Console</small></div>
  <div class="spacer"></div>
  <span class="pill" id="pill-conn"><span class="dot"></span><span id="conn-text">连接中</span></span>
  <span class="pill" id="pill-uptime">运行 —</span>
  <button id="logout" hidden style="height:26px;padding:0 10px;font-size:12px;border-radius:99px">切换令牌</button>
</header>
<main>
  <h1>服务端控制台</h1>
  <p class="lead" id="lead">正在读取服务端状态…</p>

  <section class="cards">
    <div class="card"><label>在线设备</label><b id="c-online">–</b><span id="c-devices">共 0 台</span></div>
    <div class="card"><label>活跃会话</label><b id="c-sessions">–</b><span id="c-sessions-sub">同上</span></div>
    <div class="card"><label>账号</label><b id="c-accounts">–</b><span id="c-accounts-sub">已禁用 0</span></div>
    <div class="card"><label>进程内存</label><b id="c-memory">–</b><span id="c-threads">线程 —</span></div>
  </section>

  <section class="panel">
    <h2>设备 <span class="count" id="devices-count"></span></h2>
    <table>
      <thead><tr><th>账号</th><th>设备</th><th>状态</th><th>系统</th><th>地址</th><th>最后在线</th></tr></thead>
      <tbody id="devices"></tbody>
    </table>
    <div class="empty" id="devices-empty" hidden>还没有注册设备</div>
  </section>

  <section class="panel">
    <h2>会话 <span class="count" id="sessions-count"></span></h2>
    <table>
      <thead><tr><th>状态</th><th>主控</th><th>被控</th><th>开始时间</th><th>中继</th></tr></thead>
      <tbody id="sessions"></tbody>
    </table>
    <div class="empty" id="sessions-empty" hidden>当前没有会话</div>
  </section>

  <section class="panel">
    <h2>管理命令</h2>
    <div class="quick">
      <button data-cmd="status">状态</button>
      <button data-cmd="users">账号列表</button>
      <button data-cmd="sessions">会话记录</button>
      <button data-action="logs">最近日志</button>
      <button data-action="kick">踢下线</button>
      <button data-action="disable">禁用账号</button>
      <button data-action="enable">启用账号</button>
      <button data-action="resetpwd">重置密码</button>
      <button data-action="delete">删除账号</button>
      <button class="danger" data-action="quit">停止服务端</button>
    </div>
    <div class="term" id="term"><span class="dim">输入 help 查看全部命令。命令与原来的控制台一致。</span></div>
    <form class="cmdbar" id="cmdform">
      <span class="ps">xs&gt;</span>
      <input id="cmd" type="text" placeholder="输入命令，回车执行" autocomplete="off" spellcheck="false">
      <button class="primary" type="submit">执行</button>
    </form>
  </section>
</main>

<div class="overlay" id="login" hidden>
  <div class="dialog">
    <div class="lock"></div>
    <h3>需要访问令牌</h3>
    <p>令牌保存在服务器的 <code>data/admin_token.txt</code>，启动日志里也会打印一次。</p>
    <form id="loginform">
      <input id="token" type="password" placeholder="粘贴访问令牌" autocomplete="off" spellcheck="false">
      <div class="err" id="loginerr"></div>
      <button class="primary" type="submit">进入控制台</button>
    </form>
  </div>
</div>

<div class="overlay stopped" id="stopped" hidden>
  <div class="dialog">
    <div class="lock">×</div>
    <h3>服务端已停止</h3>
    <p>进程已退出，这个页面不会再有数据。重新启动服务端后刷新即可。</p>
  </div>
</div>

<div class="toast" id="toast"></div>
<script>
(function(){
  // 脚本出错时把信息显示出来，不再默默停在“正在读取服务端状态”。
  window.addEventListener('error', event => {
    const lead = document.getElementById('lead');
    if (lead) lead.textContent = '页面脚本异常：' + (event.message || '未知错误');
  });
  const $ = id => document.getElementById(id);
  const term = $('term');
  const stored = localStorage.getItem('xsAdminToken');
  const fromUrl = new URLSearchParams(location.search).get('token') || '';
  let token = fromUrl || stored || '';
  if (fromUrl) {
    localStorage.setItem('xsAdminToken', fromUrl);
    window.history.replaceState(null, '', location.pathname);
  }
  let cmdHistory = [], histIndex = -1, polling = null, stopped = false;

  function authHeaders(extra){
    const headers = Object.assign({}, extra || {});
    if (token) headers['X-Admin-Token'] = token;
    return headers;
  }
  function api(path, options){
    options = options || {};
    options.headers = authHeaders(options.headers);
    return fetch(path, options).then(r => {
      if (r.status === 401) { showLogin(); throw new Error('需要访问令牌'); }
      if (r.status === 429) throw new Error('尝试次数过多，请稍后重试');
      if (!r.ok) throw new Error('HTTP ' + r.status);
      return r.json();
    });
  }
  function esc(s){
    return String(s == null ? '' : s).replace(/[&<>"']/g, c => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[c]));
  }
  function toast(text){
    const t = $('toast'); t.textContent = text; t.classList.add('show');
    clearTimeout(toast.timer); toast.timer = setTimeout(() => t.classList.remove('show'), 2200);
  }
  function log(text, kind){
    const span = document.createElement('span');
    if (kind) span.className = kind;
    span.textContent = text + '\n';
    term.appendChild(span);
    term.scrollTop = term.scrollHeight;
  }
  function ago(ms){
    if (!ms) return '—';
    const diff = Date.now() - ms;
    if (diff < 60000) return Math.max(0, Math.round(diff/1000)) + ' 秒前';
    if (diff < 3600000) return Math.round(diff/60000) + ' 分钟前';
    if (diff < 86400000) return Math.round(diff/3600000) + ' 小时前';
    return Math.round(diff/86400000) + ' 天前';
  }
  function duration(sec){
    sec = Math.max(0, Math.floor(sec || 0));
    const d = Math.floor(sec/86400), h = Math.floor(sec%86400/3600), m = Math.floor(sec%3600/60);
    if (d) return d + ' 天 ' + h + ' 小时';
    if (h) return h + ' 小时 ' + m + ' 分';
    if (m) return m + ' 分 ' + (sec%60) + ' 秒';
    return sec + ' 秒';
  }

  function showLogin(){
    if (stopped) return;
    $('login').hidden = false;
    $('logout').hidden = true;
    setTimeout(() => $('token').focus(), 60);
  }
  function enterConsole(){
    $('login').hidden = true;
    $('logout').hidden = false;
    refresh();
  }

  function render(s){
    $('pill-conn').className = 'pill ok';
    $('conn-text').textContent = '已连接';
    $('pill-uptime').textContent = '运行 ' + duration(s.uptimeSeconds);
    $('lead').textContent = 'PID ' + s.pid + ' · 监听 ' + s.bind + ':' + s.port +
      ' · 中继 UDP ' + s.relayPort + ' · 网页控制台 :' + s.adminPort +
      ' · 版本 ' + s.version + ' · 启动于 ' + (s.startedAt || '—');
    $('c-online').textContent = s.onlineDevices;
    $('c-devices').textContent = '共 ' + s.totalDevices + ' 台';
    $('c-sessions').textContent = s.activeSessions;
    $('c-sessions-sub').textContent = '最近记录 ' + s.recentSessions + ' 条';
    $('c-accounts').textContent = s.accounts;
    $('c-accounts-sub').textContent = '已禁用 ' + s.disabledAccounts;
    $('c-memory').textContent = s.memoryMb + ' MB';
    $('c-threads').textContent = '线程 ' + s.threads + ' · 连接 ' + s.connections;

    const devices = s.devices || [];
    $('devices-count').textContent = devices.length ? devices.length + ' 台' : '';
    $('devices-empty').hidden = devices.length > 0;
    $('devices').innerHTML = devices.map(d =>
      '<tr><td>' + esc(d.username) + '</td><td>' + esc(d.name) + '</td>' +
      '<td><span class="pill ' + (d.online ? 'ok' : '') + '"><span class="dot"></span>' +
      (d.online ? '在线' : '离线') + '</span></td>' +
      '<td class="mono">' + esc(d.os || 'Windows') + '</td>' +
      '<td class="mono">' + esc(d.lanIp || d.publicIp || '—') + (d.udpPort ? ':' + d.udpPort : '') + '</td>' +
      '<td>' + (d.online ? '现在' : ago(d.lastSeenMs)) + '</td></tr>').join('');

    const sessions = s.sessions || [];
    $('sessions-count').textContent = sessions.length ? sessions.length + ' 个' : '';
    $('sessions-empty').hidden = sessions.length > 0;
    $('sessions').innerHTML = sessions.map(x =>
      '<tr><td><span class="pill ' + (x.active ? 'ok' : '') + '"><span class="dot"></span>' +
      (x.active ? '进行中' : '已结束') + '</span></td>' +
      '<td>' + esc(x.controllerUser) + ' / ' + esc(x.controllerDevice) + '</td>' +
      '<td>' + esc(x.targetUser) + ' / ' + esc(x.targetDevice) + '</td>' +
      '<td class="mono">' + esc(x.startedAt || '—') + '</td>' +
      '<td>' + (x.relay ? '是' : '否') + '</td></tr>').join('');
  }

  function refresh(){
    if (stopped) return;
    api('/api/status').then(render).catch(err => {
      if (err.message === '需要访问令牌') return;
      $('pill-conn').className = 'pill bad';
      $('conn-text').textContent = '连接断开';
      $('lead').textContent = '无法读取服务端状态：' + err.message;
    });
  }

  function runCommand(cmd){
    if (!cmd.trim() || stopped) return;
    log('xs> ' + cmd, 'dim');
    api('/api/command', {
      method: 'POST',
      headers: {'Content-Type': 'application/json'},
      body: JSON.stringify({command: cmd})
    }).then(res => {
      log(res.output || '(无输出)', res.ok ? 'ok' : 'err');
      if (res.stopping) markStopped();
      refresh();
    }).catch(err => log('请求失败：' + err.message, 'err'));
  }

  function shutdown(){
    if (stopped) return;
    stopped = true;  // 先停轮询，避免关服时刷错误
    if (polling) { clearInterval(polling); polling = null; }
    fetch('/api/shutdown', {method: 'POST', headers: authHeaders()})
      .then(() => markStopped())
      .catch(() => markStopped());
  }
  function markStopped(){
    stopped = true;
    if (polling) { clearInterval(polling); polling = null; }
    $('stopped').hidden = false;
    $('pill-conn').className = 'pill bad';
    $('conn-text').textContent = '已停止';
  }

  function showLogs(){
    api('/api/logs').then(res => {
      const lines = (res.text || '').replace(/\s+$/, '').split('\n');
      log('xs> logs (最近 ' + Math.min(lines.length, 60) + ' 行)', 'dim');
      log(lines.slice(-60).join('\n'), 'ok');
    }).catch(err => log('日志读取失败：' + err.message, 'err'));
  }

  $('loginform').addEventListener('submit', e => {
    e.preventDefault();
    const value = $('token').value.trim();
    if (!value) return;
    $('loginerr').textContent = '';
    fetch('/api/status', {headers: {'X-Admin-Token': value}})
      .then(r => {
        if (r.status === 200) {
          token = value;
          localStorage.setItem('xsAdminToken', value);
          $('token').value = '';
          enterConsole();
        } else if (r.status === 429) {
          $('loginerr').textContent = '尝试次数过多，请稍后再试';
        } else {
          $('loginerr').textContent = '令牌不正确';
        }
      })
      .catch(() => { $('loginerr').textContent = '无法连接服务端'; });
  });

  $('logout').addEventListener('click', () => {
    localStorage.removeItem('xsAdminToken');
    token = '';
    $('loginerr').textContent = '';
    showLogin();
  });

  $('cmdform').addEventListener('submit', e => {
    e.preventDefault();
    const v = $('cmd').value;
    if (v.trim()) { cmdHistory.push(v); histIndex = cmdHistory.length; }
    $('cmd').value = '';
    runCommand(v);
  });
  $('cmd').addEventListener('keydown', e => {
    if (e.key === 'ArrowUp' && cmdHistory.length) {
      histIndex = Math.max(0, histIndex - 1); $('cmd').value = cmdHistory[histIndex]; e.preventDefault();
    } else if (e.key === 'ArrowDown') {
      histIndex = Math.min(cmdHistory.length, histIndex + 1);
      $('cmd').value = histIndex >= cmdHistory.length ? '' : cmdHistory[histIndex]; e.preventDefault();
    }
  });

  document.querySelectorAll('.quick button').forEach(btn => {
    btn.addEventListener('click', () => {
      if (btn.dataset.cmd) return runCommand(btn.dataset.cmd);
      const action = btn.dataset.action;
      // 停服：直接执行，不再问用户名/二次确认。
      if (action === 'quit') return shutdown();
      if (action === 'logs') return showLogs();
      const user = prompt('账号用户名');
      if (!user) return;
      if (action === 'resetpwd') {
        const pwd = prompt('新密码（至少 8 位）');
        if (!pwd) return;
        return runCommand('resetpwd ' + user + ' ' + pwd);
      }
      if (action === 'delete' && !confirm('确定删除账号 ' + user + '？')) return;
      runCommand(action + ' ' + user);
    });
  });

  if (!token) showLogin(); else enterConsole();
  polling = setInterval(refresh, 3000);
})();
</script>
</body>
</html>
)HTML";

}  // namespace ra::server
