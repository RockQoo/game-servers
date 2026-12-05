// polyfork 모델을 받아 클라이언트가 쓰는 클립(idle·walk·attack·hit·die)을 glb 안에 넣는다.
//
//   node Tools/Polyfork/build-models.mjs            -- models.json 전부
//   node Tools/Polyfork/build-models.mjs knight     -- 이름 하나만
//
// polyfork 사람형 캐릭터는 모두 같은 Mixamo 이름 뼈대(Hips, Spine, ... 22개)를 쓰고, 클립(cdn/anim-<이름>.json)은
// "뼈 이름별 로컬 회전(쿼터니언)" + "엉덩이 높이"로 되어 있어 리타깃 없이 어느 몸에나 맞는다. 그래서 할 일은
// 클립 값을 glTF animation 채널(뼈 노드의 rotation, Hips 의 translation)로 옮겨 적는 것뿐이다.
// 제자리 재생(in place)이다: 엉덩이의 앞뒤·좌우 이동은 버리고 높이만 쓴다. 캐릭터는 게임이 움직인다.
//
// 결과: Client/Assets/Models/<name>.glb, 출처 목록 Client/Assets/Models/LICENSE.md(메시 CC BY 4.0, 클립 CC0).
import { readFile, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const outDir = join(here, '..', '..', 'Client', 'Assets', 'Models');
const cdn = 'https://polyfork.dev/cdn/';
const api = 'https://polyfork.dev/api/assets/';

// 클립을 구운 기준 엉덩이 높이(m). 몸마다 엉덩이 높이 / 이 값으로 높이 변화를 늘이고 줄인다(clips.mjs 와 같은 값).
const bakedHip = 0.95;

const slug = (name) => name.toLowerCase().replace(/[^a-z0-9]+/g, '-');

async function fetchOk(url) {
  const response = await fetch(url);
  if (!response.ok) {
    throw new Error(`${url}: HTTP ${response.status}`);
  }
  return response;
}

// ---- GLB 읽고 쓰기(헤더 12바이트 + JSON 청크 + BIN 청크) ----

function readGlb(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (view.getUint32(0, true) !== 0x46546c67) {
    throw new Error('glb 가 아니다');
  }
  let offset = 12;
  let json = null;
  let bin = new Uint8Array(0);
  while (offset < bytes.byteLength) {
    const length = view.getUint32(offset, true);
    const type = view.getUint32(offset + 4, true);
    const body = bytes.subarray(offset + 8, offset + 8 + length);
    if (type === 0x4e4f534a) {
      json = JSON.parse(new TextDecoder().decode(body));
    } else if (type === 0x004e4942) {
      bin = body;
    }
    offset += 8 + length;
  }
  return { json, bin };
}

function writeGlb(json, bin) {
  const pad = (length) => (4 - (length % 4)) % 4;
  let jsonBytes = new TextEncoder().encode(JSON.stringify(json));
  jsonBytes = concat([jsonBytes, new Uint8Array(pad(jsonBytes.length)).fill(0x20)]);
  const binBytes = concat([bin, new Uint8Array(pad(bin.length))]);
  const total = 12 + 8 + jsonBytes.length + 8 + binBytes.length;
  const head = new DataView(new ArrayBuffer(12 + 8));
  head.setUint32(0, 0x46546c67, true);
  head.setUint32(4, 2, true);
  head.setUint32(8, total, true);
  head.setUint32(12, jsonBytes.length, true);
  head.setUint32(16, 0x4e4f534a, true);
  const binHead = new DataView(new ArrayBuffer(8));
  binHead.setUint32(0, binBytes.length, true);
  binHead.setUint32(4, 0x004e4942, true);
  return concat([new Uint8Array(head.buffer), jsonBytes, new Uint8Array(binHead.buffer), binBytes]);
}

function concat(parts) {
  const out = new Uint8Array(parts.reduce((sum, part) => sum + part.length, 0));
  let offset = 0;
  for (const part of parts) {
    out.set(part, offset);
    offset += part.length;
  }
  return out;
}

// BIN 뒤에 float 배열을 붙이고 accessor 번호를 돌려준다.
function makeAppender(json, binParts, binLength) {
  let length = binLength;
  return (floats, type, withBounds) => {
    const padding = (4 - (length % 4)) % 4;
    if (padding) {
      binParts.push(new Uint8Array(padding));
      length += padding;
    }
    const bytes = new Uint8Array(Float32Array.from(floats).buffer);
    json.bufferViews.push({ buffer: 0, byteOffset: length, byteLength: bytes.length });
    binParts.push(bytes);
    length += bytes.length;
    const components = { SCALAR: 1, VEC3: 3, VEC4: 4 }[type];
    const accessor = { bufferView: json.bufferViews.length - 1, componentType: 5126, count: floats.length / components, type };
    if (withBounds) {
      // 애니메이션 입력(시간) accessor 는 min/max 가 필수다.
      accessor.min = [Math.min(...floats)];
      accessor.max = [Math.max(...floats)];
    }
    json.accessors.push(accessor);
    return json.accessors.length - 1;
  };
}

// 뼈 이름 -> 노드 번호. 같은 이름의 일반 노드(그룹 "Head" 등)와 헷갈리지 않게 스킨 관절에서만 찾는다.
function boneNodes(json) {
  const joints = new Set((json.skins ?? []).flatMap((skin) => skin.joints));
  const bones = {};
  for (const index of joints) {
    const name = json.nodes[index].name;
    if (name && bones[name] === undefined) {
      bones[name] = index;
    }
  }
  for (const required of ['Hips', 'Spine2', 'LeftForeArm', 'RightUpLeg']) {
    if (bones[required] === undefined) {
      throw new Error(`사람형 뼈대가 아니다(${required} 없음)`);
    }
  }
  return bones;
}

async function buildModel(model, clipCache) {
  const glb = readGlb(new Uint8Array(await (await fetchOk(`${cdn}${model.id}.glb`)).arrayBuffer()));
  const { json } = glb;
  const bones = boneNodes(json);
  const hips = bones.Hips;
  const rest = json.nodes[hips].translation ?? [0, 0, 0];
  const ratio = (rest[1] || bakedHip) / bakedHip;

  // polyfork 가 넣어 둔 Idle·Walk·Run 은 버리고 우리 이름으로 새로 넣는다(데이터는 버퍼에 남지만 쓰지 않는다).
  json.animations = [];
  json.bufferViews ??= [];
  json.accessors ??= [];
  if (!json.buffers?.length) {
    json.buffers = [{ byteLength: 0 }];
  }

  const binParts = [glb.bin];
  const append = makeAppender(json, binParts, glb.bin.length);

  for (const [ourName, clipName] of Object.entries(model.clips)) {
    if (!clipCache.has(clipName)) {
      clipCache.set(clipName, (await fetchOk(`${cdn}anim-${slug(clipName)}.json`)).json());
    }
    const clip = await clipCache.get(clipName);
    const input = append(clip.times, 'SCALAR', true);
    const samplers = [];
    const channels = [];
    const addChannel = (node, path, floats, type) => {
      samplers.push({ input, output: append(floats, type, false), interpolation: 'LINEAR' });
      channels.push({ sampler: samplers.length - 1, target: { node, path } });
    };

    for (const [bone, values] of Object.entries(clip.tracks)) {
      if (bones[bone] !== undefined && values.length) {
        addChannel(bones[bone], 'rotation', values, 'VEC4');
      }
    }

    const position = [];
    for (let i = 0; i < clip.hips.length; i += 3) {
      position.push(rest[0], rest[1] + clip.hips[i + 1] * ratio, rest[2]);
    }
    addChannel(hips, 'translation', position, 'VEC3');
    json.animations.push({ name: ourName, samplers, channels });
  }

  const bin = concat(binParts);
  json.buffers[0].byteLength = bin.length;
  await writeFile(join(outDir, `${model.name}.glb`), writeGlb(json, bin));

  const info = await (await fetchOk(`${api}${model.id}`)).json();
  return { model, title: info.title, credit: info.credit, page: info.page, bytes: bin.length };
}

async function main() {
  const { models } = JSON.parse(await readFile(join(here, 'models.json'), 'utf8'));
  const only = process.argv[2];
  const targets = only ? models.filter((model) => model.name === only) : models;
  if (!targets.length) {
    throw new Error(`models.json 에 ${only} 가 없다`);
  }

  const clipCache = new Map();
  const results = [];
  for (const model of targets) {
    const result = await buildModel(model, clipCache);
    console.log(`${model.name.padEnd(16)} ${result.title} (${(result.bytes / 1048576).toFixed(1)}MB) clips=${Object.keys(model.clips).join(',')}`);
    results.push(result);
  }

  if (only) {
    return;   // 하나만 다시 만들 때는 출처 목록을 덮지 않는다
  }

  const clipNames = [...new Set(models.flatMap((model) => Object.values(model.clips)))].sort();
  const lines = [
    '# 모델 출처',
    '',
    '`Tools/Polyfork/build-models.mjs` 가 만든다(손으로 고치지 않는다).',
    '',
    '## 메시: CC BY 4.0',
    '',
    ...results.map((result) => `- \`${result.model.name}.glb\`: ${result.credit ?? `${result.title} by Polyfork (${result.page}), CC BY 4.0`}`),
    '',
    'https://creativecommons.org/licenses/by/4.0/ -- 클립을 넣으려고 애니메이션을 바꿨다(메시는 그대로).',
    '',
    '## 애니메이션: CC0 1.0',
    '',
    `Quaternius, Universal Animation Library (polyfork 배포본): ${clipNames.join(', ')}`,
    '',
  ];
  await writeFile(join(outDir, 'LICENSE.md'), lines.join('\n'));
}

await main();
