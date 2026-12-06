#pragma once

// 콘텐츠 값 목록(Common::ECurrencyType 재화 종류, Common::EItemType 아이템 종류)은 Shared/Schema/item.yml 이 원본이고 Gen/Item.h 로 생성된다.
// 클라이언트 C# 의 CurrencyType·ItemType 도 같은 원본이다. 값을 늘리거나 고칠 때는 yml 을 고치고 Scripts/codegen.ps1 을 돌린 뒤 구현한다.
// 값을 지워도 번호를 재사용하지 않는다 -- DB/로그에 남은 옛 값이 다른 뜻이 된다.
// 전역 노출(`using Common::ECurrencyType;`, `using Common::EItemType;`)도 생성물에 있다. 이 헤더는 기존 include 자리를 지키려고 남겼다.
#include "Server/Common/Gen/Item.h"
