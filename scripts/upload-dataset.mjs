// Dataset'i 2 GiB sınırı için parçalara böler (<seed>.bin.0, <seed>.bin.1, …), bir
// manifest (<seed>.json: {total, parts:[{name,size,offset}]}) yazar ve bu repo'nun
// "dataset" release'ine yükler; güncel seed dışındaki eski asset'leri siler.
//
// CI'da çalışır (ubuntu runner): disk bol, o yüzden parçalar geçici dosyalara yazılır
// (sunucudaki streaming'e gerek yok). gh, GH_TOKEN ile kimliklenir.
//   kullanım: node scripts/upload-dataset.mjs <seed-hex> <dataset-path>
import fs from 'node:fs';
import { execFileSync } from 'node:child_process';
import { pipeline } from 'node:stream/promises';

const [, , seed, datasetPath] = process.argv;
const REPO = process.env.REPO;
const TAG = process.env.TAG || 'dataset';
const PART_SIZE = 1_610_612_736; // 1,5 GiB → her parça < 2 GiB

if (!/^[0-9a-f]{64}$/.test(seed || '')) { console.error('geçersiz seed'); process.exit(1); }
if (!REPO) { console.error('REPO env yok'); process.exit(1); }
if (!datasetPath || !fs.existsSync(datasetPath)) { console.error('dataset dosyası yok'); process.exit(1); }

function gh(args) {
  return execFileSync('gh', args, { stdio: ['ignore', 'pipe', 'inherit'], maxBuffer: 64 * 1024 * 1024 }).toString();
}

// Release'i garanti et.
try { gh(['release', 'view', TAG, '--repo', REPO]); }
catch { gh(['release', 'create', TAG, '--repo', REPO, '--title', 'RandomX dataset', '--notes', 'Fast mode dataset parçaları + manifest. GitHub Actions ile otomatik üretilir.']); }

const total = fs.statSync(datasetPath).size;
const parts = [];
let index = 0;
for (let offset = 0; offset < total; offset += PART_SIZE) {
  const size = Math.min(PART_SIZE, total - offset);
  const name = `${seed}.bin.${index}`;
  await pipeline(
    fs.createReadStream(datasetPath, { start: offset, end: offset + size - 1 }),
    fs.createWriteStream(name),
  );
  parts.push({ name, size, offset });
  console.log(`parça yazıldı: ${name} (${(size / 1048576).toFixed(0)} MB)`);
  index++;
}

const manifestName = `${seed}.json`;
fs.writeFileSync(manifestName, JSON.stringify({
  total,
  parts: parts.map((p) => ({ name: p.name, size: p.size, offset: p.offset })),
}));

// Önce parçalar, en son manifest (belirince istemciler tamamlanmış sayar).
for (const p of parts) {
  gh(['release', 'upload', TAG, p.name, '--repo', REPO, '--clobber']);
  console.log(`yüklendi: ${p.name}`);
}
gh(['release', 'upload', TAG, manifestName, '--repo', REPO, '--clobber']);
console.log(`yüklendi: ${manifestName}`);

// Eski seed'lerin asset'lerini sil.
try {
  const assets = JSON.parse(gh(['release', 'view', TAG, '--repo', REPO, '--json', 'assets'])).assets || [];
  for (const a of assets) {
    const n = a?.name || '';
    if (!n || n.startsWith(seed)) continue;
    if (!/\.bin(\.\d+)?$/.test(n) && !n.endsWith('.json')) continue;
    try { gh(['release', 'delete-asset', TAG, n, '--repo', REPO, '--yes']); console.log(`eski asset silindi: ${n}`); } catch { /* yoksay */ }
  }
} catch { /* temizlik atlanır */ }

console.log(`bitti: ${parts.length} parça + manifest (${(total / 1048576).toFixed(0)} MB)`);
