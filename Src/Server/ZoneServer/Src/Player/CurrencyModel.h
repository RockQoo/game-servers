#pragma once

#include "Player/PlayerModel.h"

#include "Server/Common/Src/CurrencyInfo.h"
#include "Server/Common/Src/CurrencyType.h"
#include "Server/Common/Src/ErrorCode.h"

namespace Core
{
    class UnitOfWork;
}

// 잠그지 않는다: 그 사람 BASIC 레인만 만진다(우편 만료처럼 TICK 에서 도는 일이 없다). 다른 레인에서 만지게 되면 kLocked 를 적는다.
class CurrencyModel
{
public:
    static constexpr EPlayerModel kSlot = EPlayerModel::Currency;

    // 시작 상태는 생성자로만 받는다: SetCurrency 로 넣으면 태스크가 남아 방금 읽은 값을 도로 DB 에 쓰고 클라이언트에 통지한다.
    explicit CurrencyModel(const std::vector<Common::CurrencyInfo>& initial) noexcept;


    [[nodiscard]] int64_t Get(const Common::ECurrencyType type) const noexcept;

    [[nodiscard]] std::vector<Common::CurrencyInfo> Snapshot() const;
    // 부분 적용을 하지 않는다: 골드 50에 100 차감이면 0으로 깎지 말고 오류로 끊는다(클라이언트는 100, 서버는 50 쓴 것이 돼 갈린다).
    // 실패는 반환값으로만 알리고(SetError 는 호출부) 상태를 바꾸지 않는다.
    [[nodiscard]] EErrorCode AddCurrency(const Common::ECurrencyType type, const int64_t amount,
                                         Core::UnitOfWork& unitOfWork);
    [[nodiscard]] EErrorCode DecCurrency(const Common::ECurrencyType type, const int64_t amount,
                                         Core::UnitOfWork& unitOfWork);

    // 롤백(CurrencyUpdateTask 의 Prev)이 절대값으로 되돌릴 때 쓴다.
    [[nodiscard]] EErrorCode SetCurrency(const Common::ECurrencyType type, const int64_t value,
                                         Core::UnitOfWork& unitOfWork);

private:
    [[nodiscard]] int64_t* Field(const Common::ECurrencyType type) noexcept;

    // 값을 바꾸는 유일한 통로다: 이전 값 포착과 태스크 기록을 한 자리에 둬 롤백할 값을 빠뜨릴 수 없다.
    [[nodiscard]] EErrorCode SetTracked(const Common::ECurrencyType type, const int64_t newValue,
                                        Core::UnitOfWork& unitOfWork);

    int64_t _gold{0};
};
