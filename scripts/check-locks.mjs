// 잠금 패턴 검사(QA). C++ 소스에서 "한 식 안에 잠금 두 개"를 찾는다.
//
// RwLocked 의 RLock()/WLock()/-> 는 잠금 임시 객체를 만들고, 임시 객체는 **식이 끝날 때까지** 산다. 그래서
//   a.RLock()->F(b.WLock()->G());        a 를 쥔 채 b 를 잠근다(겹침, 데드락 여지)
//   a->X() && b->Y()                     조건식 전체가 한 식이라 마찬가지
//   x->GetHp() / x->GetMaxHp()           같은 칸을 여러 번 잠근다(값끼리 시점이 다르다 -> 묶어 읽기 함수로)
// 또 C++23 은 범위 for 의 범위 식 임시 객체를 루프 끝까지 살리므로
//   for (auto& u : a.RLock()->Items()) { ... }   루프 본문 내내 a 를 쥔다
// 도 잡는다. 일부러 그렇게 쓴 줄은 그 줄 끝에 `// lock-ok: 이유` 를 단다.
//
// 사용: node scripts/check-locks.mjs [폴더...]   (기본 Server). 찾으면 종료 코드 1.
import fs from 'node:fs';
import path from 'node:path';

const root = path.resolve(path.dirname(new URL(import.meta.url).pathname.replace(/^\/(\w:)/, '$1')), '..');
const dirs = process.argv.slice(2).length > 0 ? process.argv.slice(2) : ['Server'];

// 잠금 임시 객체를 만드는 모양. 이름으로 받은 잠금(auto lock = x.WLock(); lock->F())은 새로 잠그지 않으므로 세지 않는다.
const kLockMakers = [
    /\b(?:R|W)Lock\(\)/g,                    // x.RLock()  x.WLock()  x->WLock()
    /\b(?:Get|Find)<[\w:]+>\(\)\s*->/g,      // owner.Get<CombatComponent>()->F()
    /\(\s*\*\s*\w+\s*\)\s*->/g,              // (*combat)->F()   Find<T>() 로 받은 포인터
];

function* sourceFiles(dir)
{
    for (const entry of fs.readdirSync(dir, {withFileTypes: true}))
    {
        const full = path.join(dir, entry.name);
        if (entry.isDirectory())
        {
            yield* sourceFiles(full);
        }
        else if (/\.(cpp|h)$/.test(entry.name))
        {
            yield full;
        }
    }
}

// 주석·문자열을 같은 길이의 공백으로 지운다(줄 번호를 지키려고 줄바꿈은 남긴다). lock-ok 표시는 따로 읽는다.
function blank(text)
{
    return text.replace(/\/\/[^\n]*|\/\*[\s\S]*?\*\/|"(?:\\.|[^"\\\n])*"|'(?:\\.|[^'\\\n])*'/g,
        match => match.replace(/[^\n]/g, ' '));
}

function countLocks(code)
{
    return kLockMakers.reduce((sum, pattern) => sum + (code.match(pattern)?.length ?? 0), 0);
}

const findings = [];
for (const dir of dirs)
{
    for (const file of sourceFiles(path.resolve(root, dir)))
    {
        const original = fs.readFileSync(file, 'utf8');
        const lines = original.split('\n');
        const code = blank(original);
        const lineOf = offset => code.slice(0, offset).split('\n').length;
        const allowed = from => lines[lineOf(from) - 1]?.includes('lock-ok:');

        // 식 하나 = ; { } 사이. 조건식(if/while)과 범위 for 의 머리는 { 앞에서 끝난다.
        const pieces = code.matchAll(/[^;{}]+/g);
        for (const piece of pieces)
        {
            const text = piece[0];
            const at = piece.index + text.search(/\S|$/);
            const where = `${path.relative(root, file).replaceAll('\\', '/')}:${lineOf(at)}`;
            const rangeFor = /\bfor\s*\(([^;]*?[^:]):([^:][\s\S]*)\)\s*$/.exec(text);
            if (rangeFor && countLocks(rangeFor[2]) > 0 && !allowed(at))
            {
                findings.push(`${where} 범위 for 의 범위 식에서 잠근다(루프 끝까지 쥔다): ${text.trim().replace(/\s+/g, ' ')}`);
                continue;
            }
            if (countLocks(text) >= 2 && !allowed(at))
            {
                findings.push(`${where} 한 식에서 잠금 ${countLocks(text)}개: ${text.trim().replace(/\s+/g, ' ')}`);
            }
        }
    }
}

for (const finding of findings)
{
    console.log(finding);
}
console.log(`잠금 검사: ${findings.length}건`);
process.exit(findings.length > 0 ? 1 : 0);
