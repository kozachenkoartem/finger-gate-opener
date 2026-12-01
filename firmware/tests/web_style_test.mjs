import fs from 'node:fs';
import assert from 'node:assert/strict';

const [fingerGate, managedPage, stylesheet] = process.argv.slice(2).map(path => fs.readFileSync(path, 'utf8'));
for (const page of [fingerGate, managedPage]) {
    assert.match(page, /<link\s+rel="stylesheet"\s+href="\/device\/style\.css"\s*\/?\s*>/i,
        'both pages load the same locally served stylesheet');
}
assert.match(stylesheet, /button:active:not\(:disabled\)/, 'enabled buttons retain visible pressed feedback');
assert.match(stylesheet, /#101927/i, 'dark Finger Gate background is the default');
assert.match(stylesheet, /#a7d4ff/i, 'Finger Gate button color is the default');
assert.doesNotMatch(stylesheet, /@import|url\(\s*["']?https?:/i, 'stylesheet does not depend on external assets');
