#pragma once

#include "App/BotConfig.h"
#include "Data/BotGameData.h"
#include "Server/Common/Src/Packet/Wire.h"
#include "Server/Tests/SessionTap.h"

// BotServer 테스트 공용: 작은 데이터 표와 "보낸 패킷 꺼내 보기".
namespace BotTest
{
    // 존 2개(가로로 붙음, 한 변 200). 존 1 = x 0~200, 존 2 = x 200~400.
    inline BotGameData MakeData()
    {
        return BotGameData::Parse(
            "id,name,column,row,size,max_monsters\n1,a,0,0,200,8\n2,b,1,0,200,8\n",
            "id,key,name,model,hp,move_speed,skills\n1,knight,k,knight,150,30,1|2\n2,mage,m,mage,90,27,4\n",
            "id,key,name,shape,origin,range,size,angle,width,cast_ms,cooldown_ms,damage,projectile_speed,max_targets,effect,duration_ms,mp_cost\n"
            "1,s,s,single,target,5,0,0,0,0,600,20,0,1,none,0,0\n2,c,c,fan,self,6,7,120,0,300,4000,24,0,5,none,0,2\n"
            "4,b,b,single,target,20,0,0,0,0,1000,15,40,1,none,0,0\n",
            "id,name,model,height,hp,speed,aggro,leash,range,cooldown_ms,damage,gold,drop_item,ai,area_skill,exp\n"
            "1,g,g,1,40,20,8,25,4,1200,4,3,1,melee,0,10\n10,t,t,1,200,1,0,1,0.5,60000,0,0,,dummy,0,0\n",
            "level,exp_to_next,hp_pct,attack_pct\n1,100,100,100\n2,200,110,105\n5,0,140,120\n");
    }

    template <typename TPacket>
    [[nodiscard]] std::vector<TPacket> SentOf(const std::vector<TestSupport::SentFrame>& frames)
    {
        std::vector<TPacket> found;
        for (const auto& frame : frames)
        {
            if (frame.packetId == TPacket::kPacketId)
            {
                TPacket packet{};
                if (Common::FromBytes(packet, frame.payload))
                {
                    found.push_back(std::move(packet));
                }
            }
        }
        return found;
    }

    template <typename TPacket>
    void Deliver(Core::IPacketHandler& handler, const Core::Session::SPtr& session, const TPacket& packet)
    {
        const auto bytes = Common::ToBytes(packet);
        handler.OnPacket(session, Core::PacketHeader{static_cast<uint32_t>(bytes.size()), static_cast<uint16_t>(TPacket::kPacketId)}, bytes);
    }
}
