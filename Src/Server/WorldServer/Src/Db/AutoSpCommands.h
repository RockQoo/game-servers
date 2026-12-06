#pragma once

#include "Server/Core/Src/Db/AutoSpCommands.h"
#include "Processor/DbProcessor.h"

// World 의 SP 모음은 DbProcessor(World DB 레인)로 넘어간다. 클래스 본체와 규칙은 Core::AutoSpCommands 주석.
//
// **World 에서 쓰는 법.**
//   - 존이 보낸 UnitOfWork 하나는 트랜잭션 하나다. 그 경로(BasicProcessor::HandleUnitOfWorkStream)는 SP 목록을 직접 만들어
//     DbProcessor::Execute 로 넘긴다(결과를 받지 않아 이 홀더를 쓰지 않는다). 여러 UnitOfWork 를 모으지 않고, ownerId 가 playerId 라
//     같은 사람의 UnitOfWork 들 사이 순서는 DB 스레드 어피니티가 보장한다.
//   - 로그인 전에는 playerId 가 없어 clientSessionId 가 ownerId 다(LoginProcessor). 그래서 이름·비밀번호·직업처럼 ownerId 로 되찾을 수
//     없는 값을 묶어 보낸다: `AutoSpCommands autoSpCommands(clientSessionId, false, this, &LoginProcessor::OnPlayerSelected, playerName, password, characterClass);`
//     -- 비밀번호는 패킷에만 있고 어디에도 저장되지 않는다.
using AutoSpCommands = Core::AutoSpCommands<DbProcessor>;
