#pragma once

#include "Server/Core/Src/Db/AutoSpCommands.h"
#include "Processor/DbProcessor.h"

// World 의 SP 모음은 DbProcessor(World DB 레인)로 넘어간다. 클래스 본체와 규칙은 Core::AutoSpCommands 주석.
using AutoSpCommands = Core::AutoSpCommands<DbProcessor>;
