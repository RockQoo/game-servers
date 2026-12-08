#pragma once

#include "Server/Core/Src/Db/AutoSpCommands.h"
#include "Processor/DbProcessor.h"

// 규칙은 Core::AutoSpCommands. UnitOfWork 경로는 결과를 받지 않아 이 홀더 없이 DbProcessor::Execute 로 간다
// (ownerId = playerId 라 같은 사람의 UnitOfWork 순서는 DB 레인이 지킨다).
// 로그인 전에는 ownerId 가 clientSessionId 라 이름·비밀번호·직업처럼 ownerId 로 되찾을 수 없는 값을 묶어 보낸다
// (비밀번호는 패킷에만 있고 어디에도 저장하지 않는다).
using AutoSpCommands = Core::AutoSpCommands<DbProcessor>;
