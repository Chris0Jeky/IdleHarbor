import { readFileSync } from 'node:fs';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

function exactlyOne(matches, label) {
  if (matches.length !== 1) throw new Error(`Expected exactly one ${label}; found ${matches.length}.`);
  return matches[0];
}

/** Validate the site's own published-release consensus, not the build version. */
export function validateSiteRelease(source) {
  if (typeof source !== 'string') throw new TypeError('Site source must be text.');
  const html = source.replace(/<!--[\s\S]*?-->/g, '');
  const applications = [];
  function visit(node) {
    if (Array.isArray(node)) { node.forEach(visit); return; }
    if (!node || typeof node !== 'object') return;
    if (node['@type'] === 'SoftwareApplication') applications.push(node);
    if (node['@graph']) visit(node['@graph']);
  }
  for (const block of html.matchAll(/<script\b[^>]*\btype\s*=\s*["']application\/ld\+json["'][^>]*>([\s\S]*?)<\/script\s*>/gi)) {
    let data;
    try { data = JSON.parse(block[1]); }
    catch (cause) { throw new Error('Invalid JSON-LD in site source.', { cause }); }
    visit(data);
  }
  const application = exactlyOne(applications, 'SoftwareApplication JSON-LD record');
  const version = application.softwareVersion;
  if (typeof version !== 'string' || !/^(0|[1-9]\d*)\.(0|[1-9]\d*)\.(0|[1-9]\d*)$/.test(version)) {
    throw new Error('SoftwareApplication softwareVersion must be a stable release version.');
  }
  const releaseUrl = `https://github.com/Chris0Jeky/IdleHarbor/releases/tag/v${version}`;
  for (const field of ['downloadUrl', 'installUrl']) {
    if (application[field] !== releaseUrl) throw new Error(`${field} disagrees with release version ${version}.`);
  }
  const button = exactlyOne([...html.matchAll(/<a\b[^>]*\bhref\s*=\s*["']#download["'][^>]*>\s*Download\s+v([^\s<]+)\s*<\/a\s*>/gi)], 'versioned download button');
  if (button[1] !== version) throw new Error(`Download button disagrees with release version ${version}.`);

  const hash = exactlyOne([...html.matchAll(/Get-FileHash[ \t]+\.\\(IdleHarbor-[^\s<]+)[ \t]+-Algorithm[ \t]+SHA256\b/gi)], 'checksum command');
  const attestation = exactlyOne([...html.matchAll(/gh[ \t]+attestation[ \t]+verify[ \t]+\.\\(IdleHarbor-[^\s<]+)[ \t]+--repo[ \t]+Chris0Jeky\/IdleHarbor\b/gi)], 'attestation command');
  for (const [label, match] of [['checksum', hash], ['attestation', attestation]]) {
    const archive = /^IdleHarbor-(\d+\.\d+\.\d+)-windows-(x64|arm64)-portable\.zip$/.exec(match[1]);
    if (!archive || archive[1] !== version) throw new Error(`${label} archive disagrees with release version ${version}.`);
  }
  if (hash[1] !== attestation[1]) throw new Error('Checksum and attestation commands must verify the same archive.');
  return version;
}

const repoFile = path => readFileSync(new URL('../' + path, import.meta.url), 'utf8');

/** The names a release publishes, read from the scripts that create them. */
export function releaseAssetNames(version) {
  const template = exactlyOne([...repoFile('packaging/New-ReleasePackage.ps1').matchAll(/\$packageName = "([^"]+)"/g)], 'package name template')[1];
  const architectures = [...repoFile('.github/workflows/release.yml').matchAll(/^\s*- arch: (\w+)\s*$/gm)].map(match => match[1]);
  if (architectures.length === 0) throw new Error('The release workflow lists no architectures.');
  const checksums = exactlyOne([...repoFile('packaging/New-Checksums.ps1').matchAll(/Join-Path \$InputDirectory '([^']+)'/g)], 'checksum file name')[1];
  return {
    archives: architectures.map(arch => `${template.replace('$Version', version).replace('$Architecture', arch)}.zip`),
    checksums,
  };
}

/**
 * Every archive name and direct download link in a page belongs to one release and is a name the
 * packaging scripts produce, and every published architecture plus the checksum file is linked.
 * Without `version`, the page's first direct link names it (README is updated before the site is).
 */
export function validateDownloadNames(source, version) {
  const text = source.replace(/<!--[\s\S]*?-->/g, '');
  const links = [...text.matchAll(/releases\/download\/([^/"')\s]+)\/([^"')\s<>]+)/g)];
  const release = version ?? /^v(\d+\.\d+\.\d+)$/.exec(links[0]?.[1] ?? '')?.[1];
  if (!release) throw new Error('No direct release download link names a release.');
  const { archives, checksums } = releaseAssetNames(release);
  for (const [name] of text.matchAll(/IdleHarbor-[\w.-]*?\.zip/g)) {
    if (!archives.includes(name)) throw new Error(`${name} is not an asset of release v${release}.`);
  }
  for (const [, tag, name] of links) {
    if (tag !== `v${release}`) throw new Error(`Download link for ${name} points at release ${tag}, not v${release}.`);
    if (![...archives, checksums].includes(name)) throw new Error(`Download link names ${name}, which release v${release} does not publish.`);
  }
  for (const name of [...archives, checksums]) {
    if (!links.some(link => link[2] === name)) throw new Error(`Missing a direct download link for ${name}.`);
  }
  return release;
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  try {
    const path = process.argv[2] ?? new URL('../docs/index.html', import.meta.url);
    const html = readFileSync(path, 'utf8');
    const version = validateSiteRelease(html);
    console.log(`Site release contract passed: six references agree on v${version}.`);
    validateDownloadNames(html, version);
    const readme = validateDownloadNames(repoFile('README.md'));
    console.log(`Download names passed: site links v${version}, README links v${readme}.`);
  } catch (error) {
    console.error(error.message);
    process.exitCode = 1;
  }
}
