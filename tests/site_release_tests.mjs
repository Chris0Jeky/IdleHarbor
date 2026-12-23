import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';
import vm from 'node:vm';
import { releaseAssetNames, validateDownloadNames, validateSiteRelease } from '../tools/check-site-release.mjs';

const html = readFileSync(new URL('../docs/index.html', import.meta.url), 'utf8');
const version = JSON.parse(html.match(/<script type="application\/ld\+json">([\s\S]*?)<\/script>/)[1])
  ['@graph'].find(node => node['@type'] === 'SoftwareApplication').softwareVersion;
const next = '9.8.7';
function change(pattern, replacement) {
  const changed = html.replace(pattern, replacement);
  assert.notEqual(changed, html, 'Fixture mutation must change the source.');
  return changed;
}

test('the checked-in site has six agreeing release references', () => {
  assert.equal(validateSiteRelease(html), version);
});
test('a coordinated site repoint does not depend on the CMake version', () => {
  assert.equal(validateSiteRelease(html.replaceAll(version, next)), next);
});
for (const field of ['softwareVersion', 'downloadUrl', 'installUrl']) {
  test(`reject independent ${field} drift`, () => {
    const changed = change(new RegExp(`("${field}"\\s*:\\s*")([^"]+)(")`),
      (_, before, value, after) => before + value.replace(version, next) + after);
    assert.throws(() => validateSiteRelease(changed), /release|version/i);
  });
}
for (const [name, pattern] of [
  ['download button', /Download v\d+\.\d+\.\d+/],
  ['checksum command', /Get-FileHash [^\r\n<]+/],
  ['attestation command', /gh attestation verify [^\r\n<]+/],
]) {
  test(`reject independent ${name} drift`, () => {
    assert.throws(() => validateSiteRelease(change(pattern, text => text.replace(version, next))), /release|version/i);
  });
  test(`reject missing ${name}`, () => {
    assert.throws(() => validateSiteRelease(change(pattern, 'removed')), /exactly one|missing/i);
  });
}
test('reject a release URL for another repository', () => {
  assert.throws(() => validateSiteRelease(change(/("downloadUrl"\s*:\s*")[^"]+/, '$1https://github.com/other/repo/releases/tag/v' + version)), /release/i);
});
test('reject mismatching archive architectures in verification commands', () => {
  assert.throws(() => validateSiteRelease(change(/Get-FileHash [^\r\n<]+/, text => text.replace('x64', 'arm64'))), /archive/i);
});
test('reject malformed JSON-LD', () => {
  assert.throws(() => validateSiteRelease(change(/"softwareVersion":/, 'invalid:')), /JSON/i);
});
test('reject duplicate download buttons instead of accepting the first', () => {
  assert.throws(() => validateSiteRelease(html + `<a href="#download">Download v${version}</a>`), /exactly one/i);
});
test('ignore commented-out release examples', () => {
  assert.equal(validateSiteRelease(html + '\n<!-- Get-FileHash .\\IdleHarbor-9.8.7-windows-x64-portable.zip -->'), version);
});
const readme = readFileSync(new URL('../README.md', import.meta.url), 'utf8');
const x64 = `IdleHarbor-${version}-windows-x64-portable.zip`;
const arm64 = `IdleHarbor-${version}-windows-arm64-portable.zip`;

test('the packaging scripts name the listed assets', () => {
  assert.deepEqual(releaseAssetNames(version), { archives: [x64, arm64], checksums: 'SHA256SUMS.txt' });
});
test('site and README download names match the packaging scripts', () => {
  assert.equal(validateDownloadNames(html, version), version);
  assert.match(validateDownloadNames(readme), /^\d+\.\d+\.\d+$/);
});
// The name check alone would pass if the two links were swapped, so tie each link to the words a visitor chooses by.
const architectureLinks = {
  site: /based processor<\/q>\.<\/p>\s*<p><a [^>]*href="([^"]+)"[^>]*>Download for (x64|ARM64)<\/a>/g,
  README: /^\| 64-bit operating system, (x64|ARM)-based processor[^|]*\| \[`[^`]+`\]\(([^)]+)\)/gm,
};
for (const [label, page] of [['site', html], ['README', readme]]) {
  test(`each ${label} architecture links its own archive`, () => {
    const own = label === 'site' ? version : validateDownloadNames(page);
    const found = Object.fromEntries([...page.matchAll(architectureLinks[label])].map(([, a, b]) => label === 'site' ? [b, a] : [a, b]));
    const base = `https://github.com/Chris0Jeky/IdleHarbor/releases/download/v${own}/IdleHarbor-${own}-windows-`;
    assert.deepEqual(found, { x64: `${base}x64-portable.zip`, [label === 'site' ? 'ARM64' : 'ARM']: `${base}arm64-portable.zip` });
  });
}
// A release bumps the README before the site, so each page is checked against its own version.
for (const [label, page] of [['site', html], ['README', readme], ['README of the next release', readme.replaceAll(version, next)]]) {
  const own = label === 'site' ? version : validateDownloadNames(page);
  const own_arm64 = `IdleHarbor-${own}-windows-arm64-portable.zip`;
  const mutate = (from, to) => {
    const changed = page.replaceAll(from, to);
    assert.notEqual(changed, page, 'Fixture mutation must change the source.');
    return () => validateDownloadNames(changed, label === 'site' ? version : undefined);
  };
  test(`reject a ${label} archive name the packaging script does not produce`, () => {
    assert.throws(mutate(own_arm64, `IdleHarbor-${own}-win-arm64.zip`), /not an asset|does not publish/);
  });
  test(`reject a ${label} download link into another release`, () => {
    assert.throws(mutate(`download/v${own}/${own_arm64}`, `download/v99.0.0/${own_arm64}`), /points at release/);
  });
  test(`reject a ${label} with no checksum file link`, () => {
    assert.throws(mutate(`download/v${own}/SHA256SUMS.txt`, 'tag/removed'), /Missing a direct download link/);
  });
}

function runSiteScript(page) {
  const fileLinks = [...page.matchAll(/<a [^>]*href="([^"]+)"[^>]*\sdata-release-file[\s>]/g)].map(([, href]) => {
    const link = { href, getAttribute: () => link.href, setAttribute: (_, value) => { link.href = value; } };
    return link;
  });
  const blocks = [...page.matchAll(/<script type="application\/ld\+json">([\s\S]*?)<\/script>/g)].map(m => ({ textContent: m[1] }));
  const context = { document: { readyState: 'complete', addEventListener() {}, querySelectorAll: selector =>
    selector === 'a[data-release-file]' ? fileLinks : selector === 'script[type="application/ld+json"]' ? blocks : [] } };
  context.window = context;
  vm.runInNewContext(readFileSync(new URL('../docs/site.js', import.meta.url), 'utf8'), context);
  return fileLinks.map(link => link.href);
}
const latest = 'https://github.com/Chris0Jeky/IdleHarbor/releases/latest';

test('the site script leaves direct file links alone when they match the advertised release', () => {
  const hrefs = runSiteScript(html);
  assert.equal(hrefs.length, 3);
  for (const href of hrefs) assert.ok(href.includes(`/releases/download/v${version}/`), href);
});
test('direct file links fall back to the releases page without release metadata', () => {
  assert.deepEqual(runSiteScript(change(/"softwareVersion":/, '"removed":')), [latest, latest, latest]);
});
test('direct file links fall back to the releases page when the metadata names another release', () => {
  assert.deepEqual(runSiteScript(change(/("softwareVersion"\s*:\s*")[^"]+/, `$1${next}`)), [latest, latest, latest]);
});
test('inert hosting plan names the canonical-routing and release authorities', async () => {
  const { existsSync } = await import('node:fs');
  const plan = JSON.parse(readFileSync(new URL('../.hosting/manifest.json', import.meta.url), 'utf8'));
  const required = ['docs/index.html', 'docs/sitemap.xml', 'docs/robots.txt', 'docs/_headers', 'docs/_redirects',
    'packaging/cloudflare/wrangler.jsonc', 'packaging/cloudflare/README.md',
    'packaging/Test-CloudflareSite.ps1', 'packaging/Submit-IndexNow.ps1', 'tools/check-site-release.mjs'];
  for (const path of required) {
    assert.ok(plan.source_paths.includes(path), `Hosting source_paths omits ${path}.`);
    assert.ok(existsSync(new URL('../' + path, import.meta.url)), `Hosting source ${path} is missing.`);
  }
  assert.equal(plan.activation_authorized, false);
  assert.equal(plan.runtime_class, 'local');
  assert.equal(plan.public_origin, 'https://chris0jeky.github.io/IdleHarbor/');
});
