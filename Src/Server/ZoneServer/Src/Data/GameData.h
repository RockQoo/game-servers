#pragma once

#include "Data/Gen/GameData.h"

// 표 코드는 Shared/Schema/game-data.yml 에서 생성되고(Data/Gen), 사람 코드는 표마다 Data/<표 클래스>.cpp 의 OnLoaded·PostLoad 훅이다.
// 틀리면 파일:줄과 함께 던지고 전역은 바꾸지 않는다(재현: GameDataTest.AFailedLoadKeepsThePreviousData).
// 전제: 서버 스레드가 뜨기 전에 다 읽고 그 뒤로 바뀌지 않아 잠금 없이 여러 스레드가 읽는다.
// MonsterSpawner 가 몬스터 행 주소를 들므로 존보다 오래 산다(프로세스 끝까지, 테스트만 Unload).
