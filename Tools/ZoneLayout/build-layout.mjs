// 존 배치 생성기: zones.csv(존 크기·id)와 아래 테마 표로 Shared/Data/spawns.csv(몬스터 무리)·props.csv(소품)·npcs.csv(마을 NPC)·npc_shop_items.csv(상점 품목)·
// training_areas.csv(훈련장)를 같이 만든다.
//
//   node Tools/ZoneLayout/build-layout.mjs
//
// 같은 입력이면 같은 결과다(고정 시드). 단 좌표는 Math.cos·sin 값을 반올림한 것이라 규격이 정밀도를 엔진에 맡긴다:
// 다른 엔진·버전에서는 반올림 경계에서 달라질 수 있고, 그때는 커밋 csv 비교 시험이 실패해 알린다. 좌표를 손으로 고치지 말고 이 파일의 테마 표를 고친 뒤 다시 돌린다.
// 무리 하나 = 중심 한 점 + spawns.csv 한 줄(한 종류, 그 중심 둘레 작은 원) + 중심 둘레의 테마 소품.
// 마을(존 1) 구석에는 훈련장(허수아비 4 + 울타리, training_areas.csv)을 둔다.
// 자세히: Docs/zone-layout.html
import { readFile, writeFile } from 'node:fs/promises';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const dataDir = join(here, '..', '..', 'Shared', 'Data');

// ---- 테마 ----
// groups      무리 수 [최소, 최대]
// size        무리 한 개의 몬스터 수 [최소, 최대]. 2 이상이어야 zone.cfg spawn.scale 배수가 곱해진다(서버는 한 점 줄 count 1 에 곱하지 않는다)
// mix         종류 비율(monsters.csv id: 무게). 무리마다 한 종류를 무게대로 고른다
// spacing     무리 중심 사이 최소 거리(월드 단위). margin = 존 가장자리에서 띄우는 거리
// respawnMs·corpseMs  비우면 서버 기본(부활 5초, 시체 3초)
// camp        무리 중심 소품(테마 함수, 아래)
// 무리를 작고 드물게 둔다: 무리 하나를 끌어도 옆 무리가 따라오지 않고(어그로 16·동료 부르기 20 < 간격) 화면에서 하나하나 가려진다.
// 부하용 밀도는 zone.cfg spawn.scale 로 켠다(원 위 마리 수에 곱한다).
const HUNT = { size: [2, 3], spacing: 56, margin: 24, ring: 3 };
const THEMES = {
  // 마을: 몬스터는 훈련장 허수아비뿐. 소품(울타리·가판대·모닥불·상자·통).
  1: { kind: 'village' },
  2: { kind: 'hunt', ...HUNT, seed: 2, groups: [30, 34], mix: { 1: 4, 2: 3, 3: 2, 4: 2 }, camp: goblinCamp },
  3: { kind: 'hunt', ...HUNT, seed: 3, groups: [30, 34], mix: { 7: 3, 8: 4, 14: 1 }, camp: orcCamp },
  4: { kind: 'hunt', ...HUNT, seed: 4, groups: [30, 34], mix: { 11: 4, 5: 3, 13: 2, 12: 2, 6: 1 }, camp: graveyard },
  // 학살 숲: 가장 약한 몬스터. 반사 처치(Docs/farming.html)를 몰아서 보려면 spawn.scale 로 늘린다.
  5: { kind: 'hunt', ...HUNT, seed: 5, groups: [30, 34], mix: { 19: 1 }, camp: forest },
  // 골렘 바위: 가운데 보스 하나(둘레 비움) + 둘레 무리.
  6: { kind: 'hunt', ...HUNT, seed: 6, groups: [26, 30], mix: { 15: 3, 16: 2, 17: 2 }, camp: rocks, boss: { monster: 18, clear: 60 } },
};

// 훈련장(마을 북서쪽, 위가 월드 끝). 허수아비(monsters.csv 20, 죽지 않는 과녁) 4개가 한 변 gap 인 사각형 꼭짓점에 서고,
// 둘레 half 사각형을 울타리로 두른다(아래쪽 가운데가 문). 그 사각형이 training_areas.csv 한 줄 -- 안에서 맞은 플레이어는 쓰러지지 않는다.
// 존 2 경계(x 0)에서 고스트 띠(50)보다 멀어 허수아비가 옆 존에 보이지 않는다.
const TRAINING = { zone: 1, x: 130, y: 342, gap: 22, half: 24, monster: 20 };

// 테스트 몹(monsters.csv 10, 죽지 않는 과녁): 존 2·4 경계(가로선) 양쪽에 한 마리씩. 경계 너머 타격을 눈으로 본다(Docs/zone-boundary-combat.html).
const DUMMIES = [
  { zone: 2, x: 330, y: 3 },
  { zone: 4, x: 330, y: 397 },
];

// ---- 난수(고정 시드, mulberry32) ----
function rng(seed) {
  let a = seed >>> 0;
  return () => {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = a;
    t = Math.imul(t ^ (t >>> 15), t | 1);
    t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
    return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
  };
}
const between = (r, lo, hi) => lo + r() * (hi - lo);
const pick = (r, list) => list[Math.floor(r() * list.length)];
const round1 = (v) => Math.round(v * 10) / 10;

// ---- 소품 ----
// put(model, dx, dy, angle) 은 무리 중심 기준. 반지름 ring 은 몬스터가 선 원.
function goblinCamp(put, r, ring) {
  put('fire_pit', 0, 0);
  put('firewood', 4, 3, between(r, 0, 360));
  const tents = 1 + Math.floor(r() * 2);
  for (let i = 0; i < tents; i++) {
    const a = between(r, 0, Math.PI * 2);
    put('tent_ridge', Math.cos(a) * (ring + 9), Math.sin(a) * (ring + 9), (a * 180) / Math.PI + 90);
  }
  if (r() < 0.5) {
    put('bone_totem', ring + 6, -(ring + 4), between(r, 0, 360));
  }
  // 목책: 무리 셋 중 하나 꼴로 반쯤 두른다(트인 쪽으로 들어간다).
  if (r() < 0.35) {
    palisadeArc(put, r, ring + 16, between(r, 0, 360), 200);
  }
}

function orcCamp(put, r, ring) {
  put('fire_pit', 0, 0);
  const a = between(r, 0, Math.PI * 2);
  if (r() < 0.3) {
    put('tent_commander', Math.cos(a) * (ring + 22), Math.sin(a) * (ring + 22), (a * 180) / Math.PI + 90);
  } else {
    put('tent_soldier', Math.cos(a) * (ring + 14), Math.sin(a) * (ring + 14), (a * 180) / Math.PI + 90);
    put('tent_soldier', Math.cos(a + 1.3) * (ring + 14), Math.sin(a + 1.3) * (ring + 14), (a * 180) / Math.PI + 160);
  }
  put('bone_totem', -(ring + 6), ring + 6, between(r, 0, 360));
  put('firewood', -4, -3, between(r, 0, 360));
  if (r() < 0.4) {
    palisadeArc(put, r, ring + 26, between(r, 0, 360), 160);
  }
}

function graveyard(put, r, ring) {
  put(r() < 0.5 ? 'broken_column' : 'dead_tree', 0, 0, between(r, 0, 360));
  const graves = 4 + Math.floor(r() * 4);
  for (let i = 0; i < graves; i++) {
    const a = between(r, 0, Math.PI * 2);
    const d = between(r, ring + 4, ring + 14);
    put('grave_markers', Math.cos(a) * d, Math.sin(a) * d, between(r, -20, 20));
  }
  if (r() < 0.6) {
    const a = between(r, 0, Math.PI * 2);
    put('dead_tree', Math.cos(a) * (ring + 16), Math.sin(a) * (ring + 16), between(r, 0, 360));
  }
}

function rocks(put, r, ring) {
  put('boulder', 0, 0, between(r, 0, 360));
  for (let i = 0; i < 2; i++) {
    const a = between(r, 0, Math.PI * 2);
    put('rock_spire', Math.cos(a) * (ring + 8), Math.sin(a) * (ring + 8), between(r, 0, 360));
  }
  for (let i = 0; i < 2; i++) {
    const a = between(r, 0, Math.PI * 2);
    put('rock_medium', Math.cos(a) * (ring + 5), Math.sin(a) * (ring + 5), between(r, 0, 360));
  }
}

function forest(put, r, ring) {
  put(pick(r, ['tree_oak', 'tree_pine', 'tree_birch']), 0, 0, between(r, 0, 360));
  for (let i = 0; i < 3; i++) {
    const a = between(r, 0, Math.PI * 2);
    const d = between(r, ring + 4, ring + 12);
    put(pick(r, ['bush', 'fern', 'fern', 'tree_pine_young', 'rock_small']), Math.cos(a) * d, Math.sin(a) * d, between(r, 0, 360));
  }
}

// 목책 한 장 = 3m = 월드 12. 호 span(도)만 두른다.
function palisadeArc(put, r, radius, startDeg, spanDeg) {
  const count = Math.max(2, Math.round(((2 * Math.PI * radius) * (spanDeg / 360)) / 12));
  for (let i = 0; i < count; i++) {
    const deg = startDeg + (spanDeg * (i + 0.5)) / count;
    const a = (deg * Math.PI) / 180;
    // 판의 긴 쪽(x)이 원의 접선을 따라가게: 반지름 방향 + 90도.
    put('palisade', Math.cos(a) * radius, Math.sin(a) * radius, deg + 90);
  }
}

// 마을: 가운데(입장 지점)를 비운 광장, 가판대 고리, 모닥불, 상자·통 무더기, 울타리 사각형(네 방향 문).
function village(put, r, size, training) {
  const c = size / 2;
  const at = (model, x, y, angle = 0) => put(model, c + x, c + y, angle);
  at('fire_pit', 0, -22);
  for (let i = 0; i < 8; i++) {
    const a = (i / 8) * Math.PI * 2 + Math.PI / 8;
    at('market_stall', Math.cos(a) * 42, Math.sin(a) * 42, (a * 180) / Math.PI - 90);   // 앞(+Z)이 광장 가운데를 본다
  }
  const piles = [[-30, 30], [30, 30], [-30, -30], [30, -30], [0, 58], [58, 0], [-58, 0]];
  for (const [x, y] of piles) {
    at('crate', x, y, between(r, 0, 360));
    at('barrel', x + 4, y + 2, between(r, 0, 360));
    at(r() < 0.5 ? 'grain_sack' : 'barrel', x - 3, y + 4, between(r, 0, 360));
    if (r() < 0.5) {
      at('crate', x + 1, y - 4, between(r, 0, 360));
    }
  }
  // 울타리 한 칸 = 2m = 월드 8. 한 변 160, 가운데 24 를 문으로 비운다.
  const half = 80;
  for (let s = -half + 4; s < half; s += 8) {
    if (Math.abs(s) < 12) {
      continue;
    }
    at('fence', s, half, 0);
    at('fence', s, -half, 0);
    at('fence', half, s, 90);
    at('fence', -half, s, 90);
  }
  // 울타리 밖 나무 몇 그루(마을 테두리).
  // 훈련장 자리(울타리 + 6)에 떨어진 것은 버린다. 난수는 그대로 쓰므로 다른 나무 자리는 바뀌지 않는다.
  const isInTraining = (x, y) => training
    && Math.abs(c + x - training.x) < training.half + 6 && Math.abs(c + y - training.y) < training.half + 6;
  for (let i = 0; i < 26; i++) {
    const a = between(r, 0, Math.PI * 2);
    const d = between(r, 100, 170);
    const model = pick(r, ['tree_oak', 'tree_birch', 'bush', 'bush', 'rock_field']);
    const angle = between(r, 0, 360);
    if (!isInTraining(Math.cos(a) * d, Math.sin(a) * d)) {
      at(model, Math.cos(a) * d, Math.sin(a) * d, angle);
    }
  }
}

// 훈련장 울타리(한 칸 = 월드 8, 아래쪽 가운데 16 을 문으로 비운다)와 문 옆 무기 걸이.
function trainingGround(put, training) {
  const { x, y, half } = training;
  for (let s = -half + 4; s < half; s += 8) {
    put('fence', x + s, y + half, 0);
    if (Math.abs(s) > 8) {
      put('fence', x + s, y - half, 0);
    }
    put('fence', x + half, y + s, 90);
    put('fence', x - half, y + s, 90);
  }
  put('weapon_rack', x - 14, y - half - 4, 0);
}

// 마을 NPC(npcs.csv). 상점 주인은 첫 가판대(위 고리의 i = 0) 앞, 광장 쪽으로 6 들어선 자리에서 가판대와 같은 쪽(광장 가운데)을 본다.
// 마을 사람은 클라이언트만 그리는 연출이다(wander = 둘레를 걷는 반지름). 상점 품목은 SHOP_ITEMS.
const SHOP_ITEMS = { 1: [4, 5] };   // npc id: items.csv id(HP 물약·MP 물약)
function villageNpcs(size) {
  const c = size / 2;
  const a = Math.PI / 8;   // 첫 가판대의 각
  const facing = (a * 180) / Math.PI - 90;
  return [
    { id: 1, x: c + Math.cos(a) * 36, y: c + Math.sin(a) * 36, angle: facing, role: 'shop', name: '잡화상 브론', model: 'merchant', wander: 0 },
    { id: 2, x: c - 25, y: c + 10, angle: 90, role: 'villager', name: '마을 사람', model: 'villager', wander: 14 },
    { id: 3, x: c + 20, y: c - 35, angle: 0, role: 'villager', name: '마을 사람', model: 'villager', wander: 10 },
    { id: 4, x: c - 36, y: c - 20, angle: 45, role: 'villager', name: '행상', model: 'tradesman', wander: 8 },
    { id: 5, x: c + 8, y: c + 74, angle: 180, role: 'villager', name: '경비병', model: 'village_guard', wander: 0 },
    { id: 6, x: c - 8, y: c - 74, angle: 0, role: 'villager', name: '경비병', model: 'village_guard', wander: 0 },
  ];
}

// ---- csv ----
function parseCsv(text) {
  const lines = text.split(/\r?\n/).filter((line) => line && !line.startsWith('#'));
  const head = lines[0].split(',');
  return lines.slice(1).map((line) => Object.fromEntries(line.split(',').map((v, i) => [head[i], v])));
}

function centers(r, theme, size) {
  const found = [];
  const want = Math.round(between(r, theme.groups[0], theme.groups[1] + 1) - 0.5);
  const clear = theme.boss ? theme.boss.clear : 0;
  for (let tries = 0; found.length < want && tries < 20000; tries++) {
    const x = between(r, theme.margin, size - theme.margin);
    const y = between(r, theme.margin, size - theme.margin);
    if (clear && Math.hypot(x - size / 2, y - size / 2) < clear) {
      continue;
    }
    if (found.every(([ox, oy]) => Math.hypot(ox - x, oy - y) >= theme.spacing)) {
      found.push([x, y]);
    }
  }
  if (found.length < theme.groups[0]) {
    throw new Error(`무리 중심을 ${theme.groups[0]}개 못 찾았다(${found.length}): spacing·margin 을 줄인다`);
  }
  return found;
}

// mix 무게대로 한 종류. 키 순서(Object.keys = 정수 키 오름차순)만 따르고 정렬을 쓰지 않는다.
function pickWeighted(r, mix) {
  const ids = Object.keys(mix).map(Number);
  const total = ids.reduce((sum, id) => sum + mix[id], 0);
  let roll = r() * total;
  for (const id of ids) {
    roll -= mix[id];
    if (roll < 0) {
      return id;
    }
  }
  return ids[ids.length - 1];
}

// zones.csv·monsters.csv 글을 받아 spawns.csv·props.csv 글을 돌려준다(파일은 쓰지 않는다 -- 시험 build-layout-test.mjs).
export function buildLayout(zonesText, monstersText) {
  const zones = parseCsv(zonesText);
  const monsters = new Set(parseCsv(monstersText).map((m) => Number(m.id)));
  const spawnRows = [];
  const propRows = [];
  const trainingRows = [];
  const summary = [];

  for (const zone of zones) {
    const id = Number(zone.id);
    const size = Number(zone.size);
    const theme = THEMES[id];
    if (!theme) {
      throw new Error(`존 ${id} 의 테마가 없다(THEMES)`);
    }
    const r = rng(1000 + (theme.seed ?? id));
    const put = (model, x, y, angle = 0) => {
      if (x < 1 || y < 1 || x >= size - 1 || y >= size - 1) {
        return;   // 존 밖으로 나가는 소품은 버린다(경계 너머는 다른 존)
      }
      propRows.push([id, model, round1(x), round1(y), round1(((angle % 360) + 360) % 360)]);
    };

    if (theme.kind === 'village') {
      const training = TRAINING.zone === id ? TRAINING : null;
      village(put, r, size, training);
      if (training) {
        if (!monsters.has(training.monster)) {
          throw new Error(`monsters.csv 에 없는 허수아비 id ${training.monster}`);
        }
        trainingGround(put, training);
        const d = training.gap / 2;
        for (const [dx, dy] of [[-d, -d], [d, -d], [-d, d], [d, d]]) {
          spawnRows.push([id, training.monster, 1, round1(training.x + dx), round1(training.y + dy), '', '', '']);
        }
        trainingRows.push([id, training.x, training.y, training.half, training.half]);
        if (4 > Number(zone.max_monsters)) {
          throw new Error(`존 ${id} 허수아비 4 가 max_monsters ${zone.max_monsters} 를 넘는다`);
        }
      }
      summary.push(`존 ${id} ${zone.name}: 허수아비 ${training ? 4 : 0}, 소품 ${propRows.filter((p) => p[0] === id).length}`);
      continue;
    }

    // 서버(BuildZoneSpawnList)는 테스트 몹까지 합쳐 max_monsters 를 본다.
    const dummies = DUMMIES.filter((dummy) => dummy.zone === id).length;
    let total = dummies;
    const timing = [theme.respawnMs ?? '', theme.corpseMs ?? ''];
    const list = centers(r, theme, size);
    if (theme.size[0] < 2) {
      throw new Error(`존 ${id} 무리 크기는 2 이상(한 점 줄은 spawn.scale 이 곱해지지 않는다)`);
    }
    for (const [cx, cy] of list) {
      const count = Math.round(between(r, theme.size[0], theme.size[1] + 1) - 0.5);
      const monster = pickWeighted(r, theme.mix);
      if (!monsters.has(monster)) {
        throw new Error(`monsters.csv 에 없는 id ${monster}`);
      }
      spawnRows.push([id, monster, count, round1(cx), round1(cy), theme.ring, ...timing]);
      total += count;
      theme.camp((model, x, y, angle) => put(model, cx + x, cy + y, angle), r, theme.ring);
    }
    if (theme.boss) {
      const c = size / 2;
      spawnRows.push([id, theme.boss.monster, 1, c, c, '', '', '']);
      total += 1;
      for (let i = 0; i < 8; i++) {
        const a = (i / 8) * Math.PI * 2;
        put('rock_spire', c + Math.cos(a) * 30, c + Math.sin(a) * 30, (i * 45) % 360);
      }
    }
    const max = Number(zone.max_monsters);
    if (total > max) {
      throw new Error(`존 ${id} 몬스터 ${total} 이 max_monsters ${max} 를 넘는다`);
    }
    summary.push(`존 ${id} ${zone.name}: 무리 ${list.length}${theme.boss ? ' + 보스 1' : ''}, 몬스터 ${total - dummies}${dummies ? ` (+ 테스트 몹 ${dummies})` : ""}, 소품 ${propRows.filter((p) => p[0] === id).length}`);
  }

  for (const dummy of DUMMIES) {
    spawnRows.push([dummy.zone, 10, 1, dummy.x, dummy.y, '', '', '']);
  }

  const spawnsHead = [
    '# 존마다 세울 몬스터. 서버만 읽는다. **Tools/ZoneLayout/build-layout.mjs 가 만든다(손으로 고치지 않는다)** -- 바꾸려면 그 파일의 테마 표를 고치고 다시 돌린다.',
    '# 존 하나 합계는 zones.csv max_monsters 까지(zone.cfg spawn.scale 배로 늘릴 수 있다). 자세히: Docs/zone-layout.html',
    '#   x·y  비우면 격자 배치(존 전체에 흩어 서고 종류는 번갈아). 적으면 그 자리(존 왼쪽 아래에서 잰 거리, 0 이상 한 변 미만)에 count 1 이면 한 마리',
    '#   radius      x·y 줄에서 count 가 1 보다 크면 필수, 그 점 둘레 반지름 radius 원 위에 고르게 count 마리(무리·몰이 스폰). count 1 이면 비운다(적으면 기동 오류)',
    '#   respawn_ms  x·y 줄만. 그 자리가 다시 서기까지(시체가 사라진 뒤부터). 비우면 기본 5초',
    '#   corpse_ms   x·y 줄만. 죽은 뒤 시체로 남는 시간. 비우면 기본 3초, 0 이면 다음 틱에 치운다',
    '# 무리 하나 = 한 줄(한 종류 2~3마리, 반지름 3 원). 같은 중심에 props.csv 의 테마 소품이 선다. 부하용 밀도는 spawn.scale 로 켠다(원 위 마리 수에 곱한다).',
    '# 마을(존 1)의 몬스터는 훈련장 허수아비(20) 4마리뿐이다(죽지 않음, training_areas.csv 사각형 안).',
    '# 골렘 바위(존 6) 가운데(200,200)는 보스(18) 하나. monster 10 두 줄은 존 2·4 경계(가로선) 양쪽에 선 테스트 몹(죽지 않음)이다.',
    'zone,monster,count,x,y,radius,respawn_ms,corpse_ms',
  ];
  const spawnsText = [...spawnsHead, ...spawnRows.map((row) => row.join(','))].join('\n') + '\n';

  const propsHead = [
    '# 존 바닥 소품. 클라이언트만 읽는다(서버는 모른다 -- 길을 막지 않는다). **Tools/ZoneLayout/build-layout.mjs 가 만든다(손으로 고치지 않는다)**.',
    '#   id     줄 번호(1부터)',
    '#   model  Src/Client/Assets/Models/<model>.glb (Tools/Polyfork/models.json 의 props, 실제 크기 그대로 세운다)',
    '#   x·y    존 왼쪽 아래에서 잰 거리(spawns.csv 와 같은 기준), angle 세로축 회전(도)',
    'id,zone,model,x,y,angle',
  ];
  const propsText = [...propsHead, ...propRows.map((row, index) => [index + 1, ...row].join(','))].join('\n') + '\n';
  summary.push(`spawns.csv ${spawnRows.length}줄, props.csv ${propRows.length}줄`);

  // NPC 는 마을(테마 kind village) 존에만 선다.
  const npcRows = [];
  for (const zone of zones) {
    if (THEMES[Number(zone.id)]?.kind === 'village') {
      for (const npc of villageNpcs(Number(zone.size))) {
        npcRows.push([npc.id, zone.id, round1(npc.x), round1(npc.y), round1(((npc.angle % 360) + 360) % 360), npc.role, npc.name, npc.model, npc.wander]);
      }
    }
  }
  const npcsHead = [
    '# NPC. 서버(ZoneServer NpcTable -- 상점의 거리 검사)와 클라이언트(그리기·상점 창)가 **같은 파일**을 읽는다. **Tools/ZoneLayout/build-layout.mjs 가 만든다(손으로 고치지 않는다)**. 자세히: Docs/npc-shop.html',
    '#   id     C2ZNpcShopBuy 의 npcId. zone·x·y = 존과 존 왼쪽 아래에서 잰 거리(spawns.csv·props.csv 와 같은 기준), angle = 보는 방향(도)',
    '#   role   shop(상점 주인 -- 클릭하면 상점 창, 서버가 거리 Common::kNpcShopRange 를 본다)·villager(마을 사람 -- 클라이언트 연출만, 서버 유닛이 아니다)',
    '#   name·model·wander  머리 위 이름, Src/Client/Assets/Models/<model>.glb, 둘레를 걷는 반지름(0 = 제자리)',
    'id,zone,x,y,angle,role,name,model,wander',
  ];
  const npcsText = [...npcsHead, ...npcRows.map((row) => row.join(','))].join('\n') + '\n';
  const shopHead = [
    '# 상점 품목(한 줄 = 품목 하나). 서버(사기 검사)와 클라이언트(상점 창 목록)가 같이 읽는다. **Tools/ZoneLayout/build-layout.mjs 가 만든다**.',
    '#   id = 줄 번호, npc_id = npcs.csv 의 상점(role shop), item_id = items.csv id(buy_price 가 있어야 한다). 값은 items.csv 의 buy_price·sell_price',
    'id,npc_id,item_id',
  ];
  const shopRows = Object.entries(SHOP_ITEMS).flatMap(([npc, items]) => items.map((item) => [npc, item]));
  const shopText = [...shopHead, ...shopRows.map((row, index) => [index + 1, ...row].join(','))].join('\n') + '\n';
  summary.push(`npcs.csv ${npcRows.length}줄, npc_shop_items.csv ${shopRows.length}줄`);
  const trainingHead = [
    '# 훈련장. 서버(ZoneServer -- 이 사각형 안에서 맞은 플레이어는 HP 가 바닥나도 쓰러지지 않고 다시 찬다)와 클라이언트(바닥 표시)가 같이 읽는다.',
    '# **Tools/ZoneLayout/build-layout.mjs 가 만든다(손으로 고치지 않는다)**.',
    '#   id = 줄 번호, x·y = 가운데(존 왼쪽 아래에서 잰 거리, spawns.csv 와 같은 기준), half_width·half_height = 가운데에서 끝까지',
    'id,zone,x,y,half_width,half_height',
  ];
  const trainingText = [...trainingHead, ...trainingRows.map((row, index) => [index + 1, ...row].join(','))].join('\n') + '\n';
  summary.push(`training_areas.csv ${trainingRows.length}줄`);
  return { spawnsText, propsText, npcsText, shopText, trainingText, summary };
}

async function main() {
  const { spawnsText, propsText, npcsText, shopText, trainingText, summary } = buildLayout(
    await readFile(join(dataDir, 'zones.csv'), 'utf8'), await readFile(join(dataDir, 'monsters.csv'), 'utf8'));
  await writeFile(join(dataDir, 'spawns.csv'), spawnsText);
  await writeFile(join(dataDir, 'props.csv'), propsText);
  await writeFile(join(dataDir, 'npcs.csv'), npcsText);
  await writeFile(join(dataDir, 'npc_shop_items.csv'), shopText);
  await writeFile(join(dataDir, 'training_areas.csv'), trainingText);
  for (const line of summary) {
    console.log(line);
  }
}

// 시험(build-layout-test.mjs)이 import 할 때는 파일을 쓰지 않는다.
if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  await main();
}
