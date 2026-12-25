import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import test from 'node:test';
import { fileURLToPath } from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const repository = 'https://github.com/rcazussie-arch/RCTailRemote';
const read = (file) => fs.readFileSync(path.join(root, file), 'utf8');

test('the connection screen offers this fork\'s source', () => {
  assert.ok(read('web/index.html').includes(`class="sourceLink" href="${repository}"`));
});

test('packaged viewers link to the commit they are built from', (t) => {
  const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'source-link-'));
  t.after(() => fs.rmSync(dir, { recursive: true, force: true }));
  fs.copyFileSync(path.join(root, 'web/index.html'), path.join(dir, 'index.html'));
  const python = process.platform === 'win32' ? 'python' : 'python3';
  const run = () => execFileSync(python, [path.join(root, 'scripts/set-source-link.py'), dir], { stdio: 'pipe' });
  run();
  run();
  const commit = execFileSync('git', ['-C', root, 'rev-parse', 'HEAD'], { encoding: 'utf8' }).trim();
  assert.ok(fs.readFileSync(path.join(dir, 'index.html'), 'utf8').includes(`href="${repository}/tree/${commit}"`));
});

test('help links do not send users to the CokacRemote repository', () => {
  const files = ['web/i18n.js', 'web/overlay.js', ...fs.readdirSync(path.join(root, 'web/i18n')).map((f) => `web/i18n/${f}`)];
  for (const file of files) assert.ok(!read(file).includes('github.com/kstost/'), file);
});
