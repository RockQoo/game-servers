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
// 소품(props: 나무 등)은 클립 없이 메시만 받는다. 둘 다 끝에 참조하지 않는 데이터를 뺀다(compact).
//
// 결과: Src/Client/Assets/Models/<name>.glb, 출처 목록 Src/Client/Assets/Models/LICENSE.md(메시 CC BY 4.0, 클립 CC0).
import { readFile, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const outDir = join(here, '..', '..', 'Src', 'Client', 'Assets', 'Models');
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

// 참조하는 데이터만 남기고 BIN 을 다시 쌓는다. 원본 애니메이션을 버리면 그 키 데이터(accessor·bufferView·바이트)가 그대로
// 남기 때문이다(사람형 모델마다 약 455KB). 메시·스킨·애니메이션·이미지가 가리키는 accessor 와 그 bufferView 만 남기고 번호를 다시 매긴다.
function compact(json, bin) {
  const blocked = (json.extensionsUsed ?? []).filter((name) => /draco|meshopt/i.test(name));
  if (blocked.length || (json.buffers ?? []).length > 1) {
    throw new Error(`정리할 수 없는 glb(${blocked.join(',') || '버퍼 여러 개'})`);
  }

  const usedAccessors = new Set();
  const use = (index) => index !== undefined && usedAccessors.add(index);
  const meshes = json.meshes ?? [];
  for (const primitive of meshes.flatMap((mesh) => mesh.primitives)) {
    Object.values(primitive.attributes).forEach(use);
    use(primitive.indices);
    (primitive.targets ?? []).forEach((target) => Object.values(target).forEach(use));
  }
  (json.skins ?? []).forEach((skin) => use(skin.inverseBindMatrices));
  (json.animations ?? []).flatMap((animation) => animation.samplers).forEach((sampler) => {
    use(sampler.input);
    use(sampler.output);
  });

  const accessorMap = new Map();
  const accessors = [...usedAccessors].sort((a, b) => a - b).map((old, index) => {
    accessorMap.set(old, index);
    return { ...json.accessors[old] };
  });

  const usedViews = new Set();
  for (const accessor of accessors) {
    if (accessor.bufferView !== undefined) {
      usedViews.add(accessor.bufferView);
    }
    if (accessor.sparse) {
      usedViews.add(accessor.sparse.indices.bufferView);
      usedViews.add(accessor.sparse.values.bufferView);
    }
  }
  (json.images ?? []).forEach((image) => image.bufferView !== undefined && usedViews.add(image.bufferView));

  const viewMap = new Map();
  const views = [];
  const parts = [];
  let length = 0;
  for (const old of [...usedViews].sort((a, b) => a - b)) {
    const view = { ...json.bufferViews[old], buffer: 0 };
    const padding = (4 - (length % 4)) % 4;   // accessor 성분 크기(최대 4바이트)에 맞춘다
    parts.push(new Uint8Array(padding));
    length += padding;
    const start = view.byteOffset ?? 0;
    parts.push(bin.subarray(start, start + view.byteLength));
    view.byteOffset = length;
    length += view.byteLength;
    viewMap.set(old, views.length);
    views.push(view);
  }

  for (const accessor of accessors) {
    if (accessor.bufferView !== undefined) {
      accessor.bufferView = viewMap.get(accessor.bufferView);
    }
    if (accessor.sparse) {
      accessor.sparse = {
        ...accessor.sparse,
        indices: { ...accessor.sparse.indices, bufferView: viewMap.get(accessor.sparse.indices.bufferView) },
        values: { ...accessor.sparse.values, bufferView: viewMap.get(accessor.sparse.values.bufferView) },
      };
    }
  }
  (json.images ?? []).forEach((image) => {
    if (image.bufferView !== undefined) {
      image.bufferView = viewMap.get(image.bufferView);
    }
  });

  const remap = (index) => (index === undefined ? undefined : accessorMap.get(index));
  for (const primitive of meshes.flatMap((mesh) => mesh.primitives)) {
    for (const key of Object.keys(primitive.attributes)) {
      primitive.attributes[key] = remap(primitive.attributes[key]);
    }
    if (primitive.indices !== undefined) {
      primitive.indices = remap(primitive.indices);
    }
    for (const target of primitive.targets ?? []) {
      for (const key of Object.keys(target)) {
        target[key] = remap(target[key]);
      }
    }
  }
  for (const skin of json.skins ?? []) {
    if (skin.inverseBindMatrices !== undefined) {
      skin.inverseBindMatrices = remap(skin.inverseBindMatrices);
    }
  }
  for (const sampler of (json.animations ?? []).flatMap((animation) => animation.samplers)) {
    sampler.input = remap(sampler.input);
    sampler.output = remap(sampler.output);
  }

  json.accessors = accessors;
  json.bufferViews = views;
  const out = concat(parts);
  json.buffers = [{ byteLength: out.length }];
  return out;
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

// glTF 는 matrix 로 적은 노드를 애니메이션할 수 없다: 그 뼈에 translation 채널을 걸면 쉬는 위치를 잃는다
// (Hips 높이가 0 이 되어 허리까지 땅에 묻혔다). matrix 를 translation·rotation·scale 로 풀어 둔다.
function matrixToTrs(m) {
  const column = (i) => [m[i], m[i + 1], m[i + 2]];
  const length = (v) => Math.hypot(v[0], v[1], v[2]);
  const scale = [length(column(0)), length(column(4)), length(column(8))];
  const [x, y, z] = [0, 4, 8].map((i, k) => column(i).map((value) => value / scale[k]));
  // 열 벡터 x·y·z 로 된 회전 행렬 -> 쿼터니언
  const trace = x[0] + y[1] + z[2];
  let q;
  if (trace > 0) {
    const s = Math.sqrt(trace + 1) * 2;
    q = [(y[2] - z[1]) / s, (z[0] - x[2]) / s, (x[1] - y[0]) / s, s / 4];
  } else if (x[0] > y[1] && x[0] > z[2]) {
    const s = Math.sqrt(1 + x[0] - y[1] - z[2]) * 2;
    q = [s / 4, (y[0] + x[1]) / s, (z[0] + x[2]) / s, (y[2] - z[1]) / s];
  } else if (y[1] > z[2]) {
    const s = Math.sqrt(1 + y[1] - x[0] - z[2]) * 2;
    q = [(y[0] + x[1]) / s, s / 4, (z[1] + y[2]) / s, (z[0] - x[2]) / s];
  } else {
    const s = Math.sqrt(1 + z[2] - x[0] - y[1]) * 2;
    q = [(z[0] + x[2]) / s, (z[1] + y[2]) / s, s / 4, (x[1] - y[0]) / s];
  }
  return { translation: [m[12], m[13], m[14]], rotation: q, scale };
}

function expandMatrices(json) {
  for (const node of json.nodes ?? []) {
    if (node.matrix) {
      Object.assign(node, matrixToTrs(node.matrix));
      delete node.matrix;
    }
  }
}

// 손에 든 물건 보정(models.json heldFix: node·pivot·clips = 클립 이름 -> [x, y, z]도, Godot 과 같은 YXZ 순서).
// 클립이 손목을 돌려 든 물건(활)이 누워 보이면 그 클립 동안만 노드를 pivot(노드 좌표, 손잡이) 둘레로 돌린다.
// 다른 클립에도 원래 자세(회전 0)를 적는다: 트랙이 없는 클립으로 바뀌면 Godot 은 앞 클립의 값을 그대로 남긴다.
function addHeldFix(model, clipName, json, frames, addChannel) {
  const fix = model.heldFix;
  if (!fix) {
    return;
  }
  const node = json.nodes.findIndex((item) => item.name === fix.node);
  if (node < 0) {
    throw new Error(`${model.name}: heldFix 노드 ${fix.node} 가 없다`);
  }
  const q = eulerYxzToQuat(fix.clips[clipName] ?? [0, 0, 0]);
  const turned = rotate(q, fix.pivot);
  const offset = fix.pivot.map((value, i) => value - turned[i]);
  addChannel(node, 'rotation', Array.from({ length: frames }, () => q).flat(), 'VEC4');
  addChannel(node, 'translation', Array.from({ length: frames }, () => offset).flat(), 'VEC3');
}

function multiply(a, b) {
  return [
    a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
    a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
    a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
    a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2],
  ];
}

function rotate(q, v) {
  const r = multiply(multiply(q, [...v, 0]), [-q[0], -q[1], -q[2], q[3]]);
  return [r[0], r[1], r[2]];
}

function eulerYxzToQuat([x, y, z]) {
  const half = (degrees) => (degrees * Math.PI) / 360;
  const axis = (i, degrees) => {
    const q = [0, 0, 0, Math.cos(half(degrees))];
    q[i] = Math.sin(half(degrees));
    return q;
  };
  return multiply(multiply(axis(1, y), axis(0, x)), axis(2, z));
}

async function buildModel(model, clipCache) {
  const glb = readGlb(new Uint8Array(await (await fetchOk(`${cdn}${model.id}.glb`)).arrayBuffer()));
  const { json } = glb;
  expandMatrices(json);
  const bones = boneNodes(json);
  const hips = bones.Hips;
  const rest = json.nodes[hips].translation ?? [0, 0, 0];
  const ratio = (rest[1] || bakedHip) / bakedHip;

  // polyfork 가 넣어 둔 Idle·Walk·Run 은 버리고 우리 이름으로 새로 넣는다(버린 데이터는 끝에 compact 가 뺀다).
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
    addHeldFix(model, ourName, json, clip.times.length, addChannel);
    json.animations.push({ name: ourName, samplers, channels });
  }

  const bin = compact(json, concat(binParts));
  await writeFile(join(outDir, `${model.name}.glb`), writeGlb(json, bin));

  const info = await (await fetchOk(`${api}${model.id}`)).json();
  return { model, title: info.title, credit: info.credit, page: info.page, bytes: bin.length };
}

// 소품(나무 등): 클립 없이 메시만. 원본에 애니메이션이 있으면 버리고 정리한다.
async function buildProp(prop) {
  const glb = readGlb(new Uint8Array(await (await fetchOk(`${cdn}${prop.id}.glb`)).arrayBuffer()));
  const { json } = glb;
  delete json.animations;
  const bin = compact(json, glb.bin);
  await writeFile(join(outDir, `${prop.name}.glb`), writeGlb(json, bin));

  const info = await (await fetchOk(`${api}${prop.id}`)).json();
  return { model: prop, title: info.title, credit: info.credit, page: info.page, bytes: bin.length };
}

async function main() {
  const { models, props = [] } = JSON.parse(await readFile(join(here, 'models.json'), 'utf8'));
  const only = process.argv[2];
  const pick = (list) => (only ? list.filter((item) => item.name === only) : list);
  if (!pick(models).length && !pick(props).length) {
    throw new Error(`models.json 에 ${only} 가 없다`);
  }

  const clipCache = new Map();
  const results = [];
  for (const model of pick(models)) {
    const result = await buildModel(model, clipCache);
    console.log(`${model.name.padEnd(16)} ${result.title} (${(result.bytes / 1048576).toFixed(2)}MB) clips=${Object.keys(model.clips).join(',')}`);
    results.push(result);
  }
  for (const prop of pick(props)) {
    const result = await buildProp(prop);
    console.log(`${prop.name.padEnd(16)} ${result.title} (${(result.bytes / 1024).toFixed(0)}KB) 소품`);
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
    'https://creativecommons.org/licenses/by/4.0/ -- 캐릭터는 클립을 넣으려고 애니메이션을 바꿨다(메시는 그대로). 소품은 그대로.',
    '',
    '## 애니메이션: CC0 1.0',
    '',
    `Quaternius, Universal Animation Library (polyfork 배포본): ${clipNames.join(', ')}`,
    '',
  ];
  await writeFile(join(outDir, 'LICENSE.md'), lines.join('\n'));
}

await main();
