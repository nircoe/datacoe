const http = require('http'), fs = require('fs'), path = require('path'), os = require('os');
const { spawn } = require('child_process');

const [dir, timeout, chrome, ...args] = process.argv.slice(2);

if (!chrome || !(Number(timeout) > 0) || args.length > 1) {
  console.error('Usage: node run.js <dir> <timeout seconds> <chrome path> [--reload | --suite=NAME | --test=SUITE.TEST]');
  process.exit(1);
}
const reload = args[0] === '--reload';
const program = reload ? 'datacoe_web_page' : 'datacoe_tests';
for (const file of [`${program}.js`, `${program}.wasm`]) {
  if (!fs.existsSync(path.join(dir, file))) {
    console.error(`Missing ${path.join(dir, file)}`);
    process.exit(1);
  }
}

const post = `const post = (url, body) => { const x = new XMLHttpRequest(); x.open('POST', url, false); x.send(body); };`;

// Every printed line as its own request is too slow, so lines go in batches. The flush timer can't fire while
// tests run, so a new line also flushes.
const suitePage = `<!doctype html><script>
let lines = [], lastFlush = 0;
${post}
const flush = () => { if (lines.length) post('/log', lines.join('\\n') + '\\n'); lines = []; lastFlush = performance.now(); };
const print = line => {
  lines.push(line);
  if (performance.now() - lastFlush > 500) flush();
};
const done = code => { flush(); post('/exit', String(code)); };
const fail = error => { print('ERROR ' + error); done(1); };
window.onerror = message => fail(message);
window.onunhandledrejection = event => fail(event.reason);
// 134 is what a native abort() exits with
var Module = { arguments: ${JSON.stringify(args)}, print, printErr: print, onExit: done,
  onAbort: reason => { print('ABORT ' + reason); done(134); } };
setInterval(flush, 500);
</script><script src="${program}.js"></script>`;

const plantEntries = keys => `await new Promise((resolve, reject) => {
      const request = indexedDB.open('datacoe', 1);
      request.onerror = () => reject(request.error);
      request.onsuccess = () => {
        const transaction = request.result.transaction('saves', 'readwrite');
        for (const key of ${JSON.stringify(keys)})
          transaction.objectStore('saves').put(new TextEncoder().encode('{"value":9}'), key);
        transaction.onabort = () => reject(transaction.error);
        transaction.oncomplete = () => { request.result.close(); resolve(); };
      };
    });`;

const blocked = "datacoe: can't load the saves, nothing will be stored on this page:";
const blockedCase = (name, open, slow) => [
  { name: `${name}: before`, expect: [`save:${name}:1 -> ok`] },
  {
    name, slow,
    setup: `IDBFactory.prototype.open = ${open};`,
    expect: [blocked, `load:${name} -> file_read_failure`, `save:${name}_new:2 -> file_write_failure`,
      `load:${name}_new -> 2`, `delete:${name} -> file_write_failure`, `save:${name}:3 -> file_write_failure`,
      `load:${name} -> 3`, 'load:/assets/x -> file_not_found'],
  },
  { name: `${name}: after`, expect: [`load:${name} -> 1`, `load:${name}_new -> file_not_found`] },
];

const foreignKeys = [5, '/assets/x', '/datacoe/../escaped', '/datacoe/z/../web_page/aliased'];
const skipped = foreignKeys.map(key => `datacoe: not restoring ${key}, it is not a datacoe save path`);

// Page loads that share one browser profile. The arguments of the program are the steps in expect.
const pages = [
  { name: 'counter', expect: ['counter: 1'] },
  { name: 'counter again', expect: ['counter: 2'] },
  { name: 'save', expect: ['load:saved -> file_not_found', 'save:saved:1 -> ok', 'save:saved:2 -> ok'] },
  { name: 'save: after', expect: ['load:saved -> 2'] },
  { name: 'save then delete', expect: ['save:deleted:1 -> ok', 'delete:deleted -> ok'] },
  { name: 'save then delete: after', expect: ['load:deleted -> file_not_found', 'save:replaced:1 -> ok'] },
  { name: 'delete then save', expect: ['delete:replaced -> ok', 'save:replaced:2 -> ok'] },
  { name: 'delete then save: after', expect: ['load:replaced -> 2'] },
  { name: 'delete', expect: ['delete:replaced -> ok'] },
  { name: 'delete: after', expect: ['load:replaced -> file_not_found'] },
  {
    name: 'quick changes', leaveAtOnce: true,
    expect: ['save:quick_deleted:1 -> ok', ...Array.from({ length: 10 }, (_, i) => `save:quick:${i + 1} -> ok`),
      'delete:quick_deleted -> ok'],
  },
  { name: 'quick changes: after', expect: ['load:quick -> 10', 'load:quick_deleted -> file_not_found'] },
  ...blockedCase('open_throws', `() => { throw new Error('blocked'); }`),
  ...blockedCase('open_fails', `() => {
    const request = { error: new Error('blocked') };
    setTimeout(() => request.onerror());
    return request;
  }`),
  ...blockedCase('open_hangs', `() => ({})`, true),
  { name: 'entry that fails: before', expect: ['save:parent/entry:1 -> ok', 'save:other:1 -> ok'] },
  {
    name: 'entry that fails',
    // A stored file named like the folder of another entry, so that entry can't be written to memory
    setup: plantEntries(['/datacoe/web_page/parent']),
    expect: ["datacoe: can't load /datacoe/web_page/parent/entry, it will not be changed on this page:",
      'load:parent/entry -> file_read_failure', 'delete:parent/entry -> file_write_failure', 'load:other -> 1',
      'delete:parent -> ok', 'save:parent/entry:2 -> file_write_failure', 'load:parent/entry -> 2'],
  },
  { name: 'entry that fails: after', expect: ['load:parent/entry -> 1', 'load:other -> 1'] },
  { name: 'foreign entries: before', expect: ['save:aliased:1 -> ok'] },
  {
    name: 'foreign entries',
    setup: plantEntries(foreignKeys),
    expect: [...skipped, 'load:/assets/x -> file_not_found', 'load:/datacoe/../escaped -> file_not_found',
      'load:aliased -> 1', 'save:/assets/x:2 -> invalid_argument', 'delete:/assets/x -> invalid_argument'],
  },
  { name: 'foreign entries: after', expect: [...skipped, 'load:aliased -> 1'] },
];

// A page reloads from inside onExit, so its output waits in sessionStorage and the next page sends it
const reloadPage = ({ setup = '', leaveAtOnce = false, expect }) => `<!doctype html><body><script type="module">
${post}
const previous = sessionStorage.getItem('result');
if (previous) post('/page', previous);
let started;
const lines = [];
const print = line => { started ??= performance.now(); lines.push(line); };
// Saved before a page's setup replaces it
const openDatabase = IDBFactory.prototype.open;
const store = () => sessionStorage.setItem('result', JSON.stringify({ started, lines }));
// A reload drops writes that are still running. This empty transaction finishes only after them
const done = () => {
  store();
  if (${leaveAtOnce}) return location.reload();
  const giveUp = error => {
    lines.push('ERROR ' + error);
    store();
    location.reload();
  };
  const request = openDatabase.call(indexedDB, 'datacoe', 1);
  // For a page that failed before datacoe made the store
  request.onupgradeneeded = () => request.result.createObjectStore('saves');
  request.onerror = () => giveUp(request.error);
  request.onsuccess = () => {
    const transaction = request.result.transaction('saves', 'readwrite');
    transaction.onabort = () => giveUp(transaction.error);
    transaction.oncomplete = () => location.reload();
  };
};
const fail = error => { print('ERROR ' + error); done(); };
window.onerror = message => fail(message);
window.onunhandledrejection = event => fail(event.reason);
console.error = message => lines.push(message);
window.Module = {
  arguments: ${JSON.stringify(expect.filter(line => line.includes(' -> ')).map(line => line.split(' -> ')[0]))},
  print, printErr: print, onExit: done, onAbort: fail,
};
${setup}
const script = document.createElement('script');
script.src = '${program}.js';
document.body.append(script);
</script>`;
const lastPage = `<!doctype html><script>${post} post('/page', sessionStorage.getItem('result'));</script>`;

let served = 0, checked = 0, failed = 0;
const checkPage = ({ started, lines }) => {
  const { name, expect, slow = false } = pages[checked++];
  const ok = JSON.stringify(lines) === JSON.stringify(expect) && (started >= 10000) === slow;
  console.log(`${ok ? 'PASSED' : 'FAILED'} ${name} (started after ${Math.round(started)} ms)`);
  if (!ok) {
    failed++;
    console.log(`  expected ${slow ? 'after' : 'within'} 10 seconds:\n    ${expect.join('\n    ')}`);
    console.log(`  got:\n    ${lines.join('\n    ')}`);
  }
  if (checked < pages.length) return;
  console.log(`${checked - failed} of ${checked} pages passed`);
  finish(failed ? 1 : 0);
};

const types = { '.js': 'text/javascript', '.wasm': 'application/wasm' };
const profile = fs.mkdtempSync(path.join(os.tmpdir(), 'datacoe-chrome-'));
let browser, finished = false;

const finish = code => {
  if (finished) return;
  finished = true;
  // The negative pid kills Chrome's child processes too
  if (browser.pid) try { process.kill(-browser.pid, 'SIGKILL'); } catch {}
  setTimeout(() => {
    fs.rmSync(profile, { recursive: true, force: true, maxRetries: 5 });
    process.exit(code);
  }, 300);
};

const server = http.createServer((request, response) => {
  if (request.method === 'POST') {
    let body = '';
    request.on('data', data => body += data);
    request.on('end', () => {
      response.end();
      if (request.url === '/log') process.stdout.write(body);
      else if (request.url === '/page') checkPage(JSON.parse(body));
      else finish(Number(body));
    });
    return;
  }
  if (request.url === '/') {
    response.writeHead(200, { 'Content-Type': 'text/html', 'Cache-Control': 'no-store' });
    if (!reload) return response.end(suitePage);
    return response.end(served < pages.length ? reloadPage(pages[served++]) : lastPage);
  }
  const file = path.join(dir, path.basename(request.url));
  if (!fs.existsSync(file)) {
    response.writeHead(404);
    return response.end();
  }
  response.writeHead(200, { 'Content-Type': types[path.extname(file)] || 'application/octet-stream' });
  response.end(fs.readFileSync(file));
});

server.listen(0, '127.0.0.1', () => {
  browser = spawn(chrome, ['--headless=new', `--user-data-dir=${profile}`, '--no-first-run',
    `http://127.0.0.1:${server.address().port}/`], { detached: true, stdio: 'ignore' });
  browser.on('error', error => {
    console.error(`Can't start Chrome: ${error.message}`);
    finish(1);
  });
  browser.on('exit', (code, signal) => {
    if (finished) return;
    console.error(`Chrome exited before the tests reported (${signal || code})`);
    finish(1);
  });
  // Chrome runs in its own process group, so Ctrl-C doesn't reach it. 130 and 143 are what a shell reports.
  process.on('SIGINT', () => finish(130));
  process.on('SIGTERM', () => finish(143));
  // 124 is what the timeout command exits with
  setTimeout(() => {
    console.log('TIMEOUT');
    finish(124);
  }, Number(timeout) * 1000);
});
