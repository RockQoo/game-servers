// 잠금 패턴 검사(QA). C++ 소스에서 "한 식 안에 잠금 두 개"를 찾는다.
//
// RwLocked 의 RLock()/WLock()/-> 는 잠금 임시 객체를 만들고, 임시 객체는 **식이 끝날 때까지** 산다. 그래서
//   a.RLock()->F(b.WLock()->G());        a 를 쥔 채 b 를 잠근다(겹침, 데드락 여지)
//   a->X() && b->Y()                     조건식 전체가 한 식이라 마찬가지
//   S{ .x = a->F(), .y = b->G() }        중괄호 초기화도 한 식이다
//   x->GetHp() / x->GetMaxHp()           같은 칸을 여러 번 잠근다(값끼리 시점이 다르다 -> 묶어 읽기 함수로)
// 또 C++23 은 범위 for 의 범위 식 임시 객체를 루프 끝까지 살리므로
//   for (auto& u : a.RLock()->Items()) { ... }   루프 본문 내내 a 를 쥔다
// 도 잡는다. 일부러 그렇게 쓴 식은 식이 시작하는 줄 바로 위에 주석 한 줄 `// lock-ok: 이유` 를 단다
// (줄 끝 주석은 rule-keeper 의 줄 끝 주석 금지에 걸린다).
//
// 글자로만 보는 검사라 `x->F()` 의 x 가 RwLocked 인지는 선언으로 안다: 검사하는 파일들에서 `RwLocked<...> 이름` /
// `RwLocked& 함수()` 로 선언된 이름과 `auto& 이름 = x.Get<T>();` 별칭을 먼저 모으고, 그 이름의 `->`·`()->` 와 `(*...)->`(shared_ptr<RwLocked>) 를 잠금으로 센다.
// 못 잡는 것: 람다 본문(바깥 식과 다른 조각으로 본다 -- 바깥 잠금을 쥔 채 람다가 불리는 경우), 선언이 검사 범위 밖에 있는 이름.
//
// 사용: node Scripts/check-locks.mjs [폴더...]   (기본 Src/Server). 찾으면 종료 코드 1.
//       node Scripts/check-locks.mjs --self-test  Scripts/check-locks-test 의 고정 입력으로 검사기 자체를 확인한다
//       (catch.cpp 의 `// expect-lock` 줄만 걸리고 pass.cpp 는 0건이어야 통과). QA 가 둘 다 돌린다.
import fs from 'node:fs';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const selfTest = process.argv.includes('--self-test');
const args = process.argv.slice(2).filter(arg => arg !== '--self-test' && arg !== '');   // qa.ps1 이 빈 인자를 넘길 수 있다
const dirs = selfTest ? ['Scripts/check-locks-test'] : args.length > 0 ? args : ['Src/Server'];

// 잠금 임시 객체를 만드는 모양. 이름으로 받은 잠금(auto lock = x.WLock(); lock->F())은 새로 잠그지 않으므로 세지 않는다.
const kFixedLockMakers = [
    /\b(?:R|W)Lock\(\)/g,                          // x.RLock()  x.WLock()  x->WLock()
    /\b(?:Get|Find)<[\w:]+(?:<[\w:,\s]+>)?\s*>\(\)\s*->/g,   // owner.Get<CombatComponent>()->F()  Get<Slot<T>>()->F()
    /\(\s*\*\s*[\w.:]+(?:\(\))?\s*\)\s*->/g,       // (*combat)->F()  (*player.GetMailBox())->F()
];

// RwLocked 로 선언된 변수·멤버·매개변수 이름과, RwLocked 참조를 돌려주는 함수 이름. 템플릿 인자는 세 겹까지 본다.
const kDeclaration = /RwLocked\s*(?:<(?:[^<>;]|<(?:[^<>;]|<[^<>;]*>)*>)*>)?\s*(?:const\s*)?[&*]?\s*(\w+)\s*(\()?/g;
const kNotNames = new Set(['const', 'operator', 'final', 'override', 'noexcept']);
// 칸을 auto 별칭으로 받은 이름(`auto& mailBox = player.Get<MailModel>();`, 리뷰 C1-07). Get<T>() 는 잠금 칸이면 RwLocked&
// 를 돌려주므로 그 이름의 -> 는 잠금이다. 잠금 없는 모델(T&)은 . 으로만 쓰므로 -> 를 세도 걸리지 않는다.
const kGetAlias = /\bauto\s*&\s*(\w+)\s*=\s*[\w.>-]*\bGet<[\w:]+(?:<[\w:,\s]+>)?\s*>\(\)\s*;/g;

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
// 원시 문자열 R"구분자(...)구분자" 를 먼저 본다. 숫자 구분자(1'000, 0xFF'FF)는 문자 리터럴이 아니다 -- 앞이 숫자·16진 글자면 건너뛴다.
function blank(text)
{
    return text.replace(/\bR"([^(\s"\\]{0,16})\([\s\S]*?\)\1"|\/\/[^\n]*|\/\*[\s\S]*?\*\/|"(?:\\.|[^"\\\n])*"|(?<![0-9A-Fa-f_])'(?:\\.|[^'\\\n])*'/g,
        match => match.replace(/[^\n]/g, ' '));
}

// 식 하나 = ; 와 블록 중괄호 사이. 중괄호 초기화(`Box{...}`, `= {...}`, 지정 초기화)는 식을 끝내지 않으므로 나누지 않는다.
// 블록 중괄호: 앞 글자가 ) ; { } ] : 이거나 맨 앞, 앞 낱말이 else·do·try·const 같은 것, 또는 class·struct·namespace·enum 머리.
const kBlockWords = new Set(['else', 'do', 'try', 'const', 'noexcept', 'override', 'final', 'mutable']);
function* expressions(code)
{
    const kinds = [];
    let start = 0;
    for (let i = 0; i < code.length; ++i)
    {
        const c = code[i];
        let boundary = c === ';';
        if (c === '{')
        {
            const before = code.slice(start, i);
            const prev = before.trimEnd();
            const word = /(\w+)$/.exec(prev)?.[1];
            const block = prev === '' || /[);{}\]:]$/.test(prev) || kBlockWords.has(word)
                || /^\s*(?:template\s*<[\s\S]*>\s*)?(?:class|struct|namespace|enum|union)\b/.test(before);
            kinds.push(block);
            boundary = block;
        }
        else if (c === '}')
        {
            boundary = kinds.pop() ?? true;
        }
        if (boundary)
        {
            if (i > start)
            {
                yield {text: code.slice(start, i), index: start};
            }
            start = i + 1;
        }
    }
    if (start < code.length)
    {
        yield {text: code.slice(start), index: start};
    }
}

const sources = dirs.flatMap(dir => [...sourceFiles(path.resolve(root, dir))])
    .map(file => ({file, original: fs.readFileSync(file, 'utf8')}))
    .map(source => ({...source, code: blank(source.original)}));

// 함수 이름(GetBag, Aoi)은 모든 파일에서 모은다. 변수 이름(a, _bag, first)은 흔한 이름이 겹치므로 **그 파일과 같은 이름의 헤더**
// (Zone.cpp 면 Zone.h -- 멤버 선언 자리)에서 나온 것만 쓴다.
const lockGetters = new Set();
const variablesByFile = new Map();
for (const {file, code} of sources)
{
    const variables = new Set();
    for (const [, name, call] of code.matchAll(kDeclaration))
    {
        if (!kNotNames.has(name))
        {
            (call ? lockGetters : variables).add(name);
        }
    }
    for (const [, name] of code.matchAll(kGetAlias))
    {
        variables.add(name);
    }
    variablesByFile.set(file, variables);
}
const stem = file => file.replace(/\.(cpp|h)$/, '');
const alternatives = names => [...names].join('|');
function lockMakersFor(file)
{
    const variables = new Set(sources.filter(other => stem(other.file) === stem(file))
        .flatMap(other => [...variablesByFile.get(other.file)]));
    return [
        ...kFixedLockMakers,
        ...(variables.size > 0 ? [new RegExp(`(?<![\\w.])(?:${alternatives(variables)})\\s*->`, 'g')] : []),       // a->F()  _bag->F()
        ...(lockGetters.size > 0 ? [new RegExp(`\\b(?:${alternatives(lockGetters)})\\(\\)\\s*->`, 'g')] : []),   // player.GetBag()->F()
    ];
}

function countLocks(makers, code)
{
    return makers.reduce((sum, pattern) => sum + (code.match(pattern)?.length ?? 0), 0);
}

const findings = [];
for (const {file, original, code} of sources)
{
    const makers = lockMakersFor(file);
    const lines = original.split('\n');
    const lineOf = offset => code.slice(0, offset).split('\n').length;
    // lock-ok 는 식이 시작하는 줄 바로 위의 주석 한 줄이다(lineOf 는 1부터 세므로 위 줄은 lines[lineOf - 2]).
    const allowed = from => /^\s*\/\/\s*lock-ok:/.test(lines[lineOf(from) - 2] ?? '');

    // 조건식(if/while)과 범위 for 의 머리는 블록 { 앞에서 끝난다.
    for (const piece of expressions(code))
    {
        const text = piece.text;
        const at = piece.index + text.search(/\S|$/);
        const where = `${path.relative(root, file).replaceAll('\\', '/')}:${lineOf(at)}`;
        const rangeFor = /\bfor\s*\(([^;]*?[^:]):([^:][\s\S]*)\)\s*$/.exec(text);
        if (rangeFor && countLocks(makers, rangeFor[2]) > 0 && !allowed(at))
        {
            findings.push(`${where} 범위 for 의 범위 식에서 잠근다(루프 끝까지 쥔다): ${text.trim().replace(/\s+/g, ' ')}`);
            continue;
        }
        if (countLocks(makers, text) >= 2 && !allowed(at))
        {
            findings.push(`${where} 한 식에서 잠금 ${countLocks(makers, text)}개: ${text.trim().replace(/\s+/g, ' ')}`);
        }
    }
}

if (selfTest)
{
    // 걸린 줄 = catch.cpp 의 expect-lock 줄 전부, 그 밖은 하나도 없어야 한다.
    const catchFile = sources.find(({file}) => file.endsWith('catch.cpp'));
    const expected = catchFile.original.split('\n')
        .flatMap((line, index) => /\/\/ expect-lock\s*$/.test(line) ? [`Scripts/check-locks-test/catch.cpp:${index + 1}`] : []);
    const got = findings.map(finding => finding.split(' ')[0]);
    const missed = expected.filter(where => !got.includes(where));
    const extra = got.filter(where => !expected.includes(where));
    for (const where of missed)
    {
        console.log(`못 잡음: ${where}`);
    }
    for (const where of extra)
    {
        console.log(`잘못 잡음: ${where}`);
    }
    console.log(`잠금 검사 자기 시험: 기대 ${expected.length}건, 못 잡음 ${missed.length}, 잘못 잡음 ${extra.length}`);
    process.exit(missed.length + extra.length > 0 ? 1 : 0);
}

for (const finding of findings)
{
    console.log(finding);
}
console.log(`잠금 검사: ${findings.length}건`);
process.exit(findings.length > 0 ? 1 : 0);
