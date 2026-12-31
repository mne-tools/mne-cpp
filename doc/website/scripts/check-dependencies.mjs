// SPDX-License-Identifier: BSD-3-Clause
// Copyright (c) 2026 MNE-CPP Authors
//   Christoph Dinh <christoph.dinh@mne-cpp.org>

// Exercise the installed consumers, including their nested dependencies and module formats.
import assert from 'node:assert/strict';
import { createRequire } from 'node:module';
import { JSDOM } from 'jsdom';

const require = createRequire(import.meta.url);
const markup = '<!doctype html><html><head><title>EEG</title></head><body>' +
  '<main><h1>Brain &amp; EEG</h1><p>Time <!-- -->12 ms</p><pre>1  2\n3</pre></main></body></html>';

for (const name of ['@docusaurus/bundler', 'html-webpack-plugin']) {
  const load = createRequire(require.resolve(name));
  const { minify } = load('html-minifier-terser');
  const html = await minify(markup, {
    removeComments: false,
    sortClassName: false,
    removeScriptTypeAttributes: true,
    removeStyleLinkTypeAttributes: true,
    useShortDoctype: true,
  });
  const { document } = new JSDOM(html).window;
  assert.equal(document.querySelector('h1').textContent, 'Brain & EEG');
  assert.equal(document.querySelector('pre').textContent, '1  2\n3');
  // React uses comment nodes between adjacent text nodes during hydration.
  assert.equal(document.querySelector('p').childNodes[1].nodeType, 8);
}

const search = createRequire(require.resolve('@easyops-cn/docusaurus-search-local'));
const $ = search('cheerio').load(markup);
assert.equal($('main h1').text(), 'Brain & EEG');
assert.equal(require('minimatch')('docs/a/b.mdx', '**/*.mdx'), true);
console.log('Website minifiers, search selectors and file matching passed.');
