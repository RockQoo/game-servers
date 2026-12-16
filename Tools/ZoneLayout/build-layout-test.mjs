// build-layout.mjs 시험. 실행: node --test Tools/ZoneLayout/build-layout-test.mjs (QA 가 돌린다)
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';
import { fileURLToPath } from 'node:url';

import { buildLayout } from './build-layout.mjs';

const dataDir = join(dirname(fileURLToPath(import.meta.url)), '..', '..', 'Shared', 'Data');
const read = async (name) => (await readFile(join(dataDir, name), 'utf8')).replace(/\r\n/g, '\n');
const zonesText = await read('zones.csv');
const monstersText = await read('monsters.csv');

const DUMMY = 10;

// 존마다 몬스터 수(테스트 몹 포함 여부 선택).
function countsByZone(spawnsText, withDummies) {
  const counts = new Map();
  for (const line of spawnsText.split('\n')) {
    if (line === '' || line.startsWith('#') || line.startsWith('zone,')) {
      continue;
    }
    const [zone, monster, count] = line.split(',').map(Number);
    if (!withDummies && monster === DUMMY) {
      continue;
    }
    counts.set(zone, (counts.get(zone) ?? 0) + count);
  }
  return counts;
}

test('커밋된 spawns.csv·props.csv·npcs.csv·npc_shop_items.csv·training_areas.csv 는 생성기 결과와 같다(손으로 고치지 않았다)', async () => {
  const { spawnsText, propsText, npcsText, shopText, trainingText } = buildLayout(zonesText, monstersText);
  assert.equal(spawnsText, await read('spawns.csv'));
  assert.equal(propsText, await read('props.csv'));
  assert.equal(npcsText, await read('npcs.csv'));
  assert.equal(shopText, await read('npc_shop_items.csv'));
  assert.equal(trainingText, await read('training_areas.csv'));
});

// 재현 시험: 지금 생성기는 정렬을 쓰지 않는다. 무작위 비교 정렬(sort(() => r() - 0.5))을 다시 쓰면 이 시험이 실패한다.
// ECMAScript 는 일관되지 않은 비교 함수의 정렬 순서를 구현에 맡겨, 다른 Node 에서 배치가 달라진다.
test('정렬을 다시 쓰더라도 결과가 Array.prototype.sort 구현에 달리지 않는다', () => {
  const expected = buildLayout(zonesText, monstersText);
  const original = Array.prototype.sort;
  // 규격에 맞는 다른 정렬(뒤에서부터 끼워 넣기).
  Array.prototype.sort = function insertionSort(compare = (a, b) => (String(a) < String(b) ? -1 : String(a) > String(b) ? 1 : 0)) {
    for (let i = 1; i < this.length; i++) {
      for (let j = i; j > 0 && compare(this[j - 1], this[j]) > 0; j--) {
        [this[j - 1], this[j]] = [this[j], this[j - 1]];
      }
    }
    return this;
  };
  let actual;
  try {
    actual = buildLayout(zonesText, monstersText);
  } finally {
    Array.prototype.sort = original;
  }
  assert.equal(actual.spawnsText, expected.spawnsText);
  assert.equal(actual.propsText, expected.propsText);
});

// 서버(BuildZoneSpawnList)는 테스트 몹까지 합쳐 max_monsters 를 본다. 생성기가 통과시키고 서버 기동이 멈추면 안 된다.
test('max_monsters 검사는 테스트 몹까지 센다', () => {
  const { spawnsText } = buildLayout(zonesText, monstersText);
  const withoutDummies = countsByZone(spawnsText, false);
  const withDummies = countsByZone(spawnsText, true);
  const zone = [...withDummies.keys()].find((id) => withDummies.get(id) > (withoutDummies.get(id) ?? 0));
  assert.ok(zone, '테스트 몹이 선 존이 있다');

  // 그 존의 상한을 테스트 몹 뺀 합계와 딱 같게: 테스트 몹을 더하면 넘는다.
  const tight = zonesText.split('\n').map((line) => {
    const cells = line.split(',');
    if (cells[0] !== String(zone)) {
      return line;
    }
    cells[5] = String(withoutDummies.get(zone));
    return cells.join(',');
  }).join('\n');
  assert.notEqual(tight, zonesText);
  assert.throws(() => buildLayout(tight, monstersText), new RegExp(`존 ${zone} 몬스터 ${withDummies.get(zone)} 이 max_monsters`));
});
