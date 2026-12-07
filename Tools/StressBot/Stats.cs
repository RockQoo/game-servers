namespace StressBot;

/// <summary>
/// 봇 전원이 같이 올리는 카운터. 봇마다 자기 Task 에서 Interlocked 로 더하고, 보고 루프가 주기마다 읽는다.
/// </summary>
public static class Stats
{
    public static long Connected;
    public static long LoggedIn;
    public static long Entered;
    public static long Handoffs;
    public static long HandoffsLost;   // handoff: 경계를 넘었는데 시한(--handoff-every) 안에 새 존 입장 통지가 없었거나 다음 넘기가 먼저 온 수(handoffMs 에서 뺐다)
    public static long Disconnected;
    public static long LoginRetries;   // 306(같은 계정의 앞선 접속이 남음) 뒤 다시 보낸 로그인 수(LoginRetry)
    public static long PickupsLost;   // 5초 넘게 결과가 없어 지연 짝에서 버린 줍기(0이 아니면 그 실행의 pickupMs 는 짧게 섞였을 수 있다)
    public static long PacketsIn;
    public static long PacketsOut;
    public static long PingsSent;       // 보낸 C2WPing 수(로비 3초·존 안 5초)
    public static long BytesIn;         // 서버에서 받은 프레임 크기 합(헤더 포함). 패킷 크기를 바꾼 전·후 비교에 쓴다
    public static long AttackNotifies;  // 받은 Z2CAttackNotify 수(남이 친 것 포함)
    public static long SkillNotifies;   // 받은 Z2CSkillNotify 수(시전 시작·취소·투사체 출발, 남의 것 포함)
    public static long CastsCanceled;   // 내 시전이 취소된 수(서버 통지)
    public static long OthersAttacks;   // 남의 공격 결과(Z2CAttackNotify) 수
    public static long WarnedAttacks;   // 그중 같은 시전자·기술의 예고(시전·투사체 통지)를 먼저 받은 수
    public static long LeadSumMs;       // 예고를 결과보다 얼마나 먼저 받았나(ms 합, WarnedAttacks 로 나눠 평균)
    public static long MovesSent;
    public static long Attacks;
    public static long Hits;
    public static long Kills;
    public static long Deaths;
    public static long AttackRejected;           // 서버가 거절한 공격(Cooldown 은 빼고 -- 아래)
    public static long AttackCooldownRejected;   // Cooldown 거절. 보낸 시각 기준 쿨다운이 지연 차이만큼 서버보다 먼저 끝난 것(잠시 뒤 다시 보낸다)
    public static long LootsSeen;
    public static long PickupsSent;
    public static long PickedGold;
    public static long PickedItems;
    public static long GrantedGold;    // 처치 즉시 지급(요청 번호 0 작업 결과)으로 받은 골드 횟수
    public static long GrantedItems;   // 같은 길로 받은 아이템 횟수
    public static long ExpGrants;      // 처치 경험치 태스크(LevelUpdate)를 받은 횟수
    public static long LevelUps;       // 내 레벨 업 통지(Z2CLevelUpNotify) 수
    public static long ReflectsUsed;   // 반사 처치를 켠 수(보낸 수가 아니라 서버 EffectStart 통지 수)
    public static long ReflectKills;   // 반사 처치로 쓰러뜨린 몬스터 수(내 공격 통지의 기술이 자기 효과이고 대상 HP 0)
    public static long Chats;
    public static long StampedChatsIn;   // 받은 남의 채팅 중 보낸 시각을 실은 것(--mode=gather)

    // 측정 모드 지연(ms). 받은 시각은 수신 Task 가 찍은 값이라 봇의 0.1초 처리 주기에 뭉툭해지지 않는다.
    public static readonly GameClient.Net.LatencyStats ChatLatency = new();      // gather: 남이 보낸 채팅 → 내가 받기
    public static readonly GameClient.Net.LatencyStats HandoffLatency = new();   // handoff: 경계를 넘는 이동을 보냄 → 새 존 입장 통지

    // 실행 중 본 이동 확인 공백의 최댓값(초). 보고 루프 하나만 쓴다.
    public static double MaxSilentSeconds;

    // 줍기 거절 이유(서버 EErrorCode) -> 수
    public static readonly System.Collections.Concurrent.ConcurrentDictionary<int, long> PickupRejected = new();

    // 로그인 결과로 서버가 알려 준 직업 -> 수(봇은 반반 고른다)
    public static readonly System.Collections.Concurrent.ConcurrentDictionary<string, long> Classes = new();

    // 연결이 끊긴 이유 -> 수
    public static readonly System.Collections.Concurrent.ConcurrentDictionary<string, long> CloseReasons = new();

    // 줍기 요청부터 결과(Z2CTaskResult)까지 걸린 시간. BASIC 레인이 멈추면 여기가 먼저 늘어난다.
    private static long s_pickupLatencyTotalUs;
    private static long s_pickupLatencyCount;
    private static long s_pickupLatencyMaxUs;

    public static void AddPickupLatency(TimeSpan elapsed)
    {
        var us = (long)elapsed.TotalMicroseconds;
        Interlocked.Add(ref s_pickupLatencyTotalUs, us);
        Interlocked.Increment(ref s_pickupLatencyCount);
        long max;
        while (us > (max = Interlocked.Read(ref s_pickupLatencyMaxUs))
               && Interlocked.CompareExchange(ref s_pickupLatencyMaxUs, us, max) != max)
        {
        }
    }

    /// <summary>지난 호출 이후의 평균·최대(ms). 읽으면 0으로 돌린다.</summary>
    public static (double AvgMs, double MaxMs, long Count) TakePickupLatency()
    {
        var total = Interlocked.Exchange(ref s_pickupLatencyTotalUs, 0);
        var count = Interlocked.Exchange(ref s_pickupLatencyCount, 0);
        var max = Interlocked.Exchange(ref s_pickupLatencyMaxUs, 0);
        return (count > 0 ? total / 1000.0 / count : 0, max / 1000.0, count);
    }

    public static void Count<TKey>(System.Collections.Concurrent.ConcurrentDictionary<TKey, long> map, TKey key)
        where TKey : notnull => map.AddOrUpdate(key, 1, (_, value) => value + 1);
}
