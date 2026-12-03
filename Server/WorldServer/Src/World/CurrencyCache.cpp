#include "pch.h"
#include "World/CurrencyCache.h"

#include "Server/Core/Src/Packet/BinaryReader.h"

bool CurrencyCache::LoadFrom(const Core::DbResultSet& rows)
{
    _currencies.clear();
    for (const auto& row : rows)
    {
        const auto type = Core::GetInt64(row, 0);
        const auto amount = Core::GetInt64(row, 1);
        if (!type || !amount)
        {
            LOG.Error(ELogCategory::Db, "재화 적재 컬럼 형태가 예상과 다르다");
            return false;
        }

        _currencies.emplace(static_cast<Common::ECurrencyType>(*type), *amount);
    }

    return true;
}

bool CurrencyCache::Verify(const std::span<const byte> taskPayload) const
{
    Core::BinaryReader binaryReader(taskPayload);
    Common::ECurrencyType currencyType{};
    int64_t newValue{};
    int64_t prevValue{};
    if (!binaryReader.Read(currencyType) || !binaryReader.Read(newValue) || !binaryReader.Read(prevValue))
    {
        return false;
    }

    // **없는 종류는 0으로 본다.** 존의 CurrencyModel 은 종류마다 고정 필드라 처음부터 0이고,
    // usp_players_load 는 행이 있는 것만 돌려준다 -- 그래서 첫 획득은 항상
    // "캐시에 키 없음 + Prev 0" 으로 온다. 없다고 버리면 그 사람의 첫 재화가 매번 버려진다.
    const auto it = _currencies.find(currencyType);
    const auto cachedValue = it != _currencies.end() ? it->second : 0;

    return cachedValue == prevValue;
}

void CurrencyCache::Apply(const std::span<const byte> taskPayload, const Common::PlayerId playerId,
                          std::vector<Core::DbCommand>& commands)
{
    Core::BinaryReader binaryReader(taskPayload);
    Common::ECurrencyType currencyType{};
    int64_t newValue{};
    int64_t oldValue{};
    if (!binaryReader.Read(currencyType) || !binaryReader.Read(newValue) || !binaryReader.Read(oldValue))
    {
        return;
    }

    _currencies.insert_or_assign(currencyType, newValue);

    // 이전 값은 감사/추적용이다 -- 지금 SP 는 새 값만 받으므로 로그로만 남긴다.
    commands.push_back(Core::DbCommand{"dbo.usp_currencies_upsert",
        {playerId.Value(), static_cast<uint8_t>(currencyType), newValue}});

    LOG.Debug(ELogCategory::Db, "Currency 태스크 반영")
        .KV("PlayerId", playerId)
        .KV("CurrencyType", static_cast<uint32_t>(currencyType))
        .KV("OldValue", oldValue).KV("NewValue", newValue);
}

void CurrencyCache::OutEnterZone(Common::W2ZEnterZone& packet) const
{
    packet.currencies.clear();
    packet.currencies.reserve(_currencies.size());
    for (const auto& [type, amount] : _currencies)
    {
        packet.currencies.push_back(Common::CurrencyInfo{type, amount});
    }
}
