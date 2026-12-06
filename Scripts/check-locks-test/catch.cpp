// check-locks.mjs 자기 시험: 이 파일의 `expect-lock` 줄은 모두 걸려야 하고, 그 밖의 줄은 걸리면 안 된다.
// 컴파일하지 않는다(글자 모양만 본다).
struct Box;
struct Holder { Core::RwLocked<Box> _box; Core::RwLocked<std::vector<std::pair<int, int>>> _pairs; };
Core::RwLocked<Box>& GetLockedBox();
BagModel::RwLocked& GetBag();

void ExplicitInsideArgument(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    (void)a.RLock()->F(b.WLock()->G());   // expect-lock
}

void ImplicitReadLocks(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    if (a->X() && b->Y())   // expect-lock
    {
    }
    (void)a->F(b.WLock()->G());   // expect-lock
}

void BraceInit(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b, Player& player)
{
    (void)a.RLock()->F(Box{b.WLock()->G()});   // expect-lock
    Snapshot snapshot{ .items = player.GetBag()->Snapshot(), .mails = (*player.GetMailBox())->Snapshot() };   // expect-lock
}

void SameCellTwice(Core::RwLocked<Box>& a)
{
    const float ratio = a->GetHp() / a->GetMaxHp();   // expect-lock
}

void Getters(Unit& owner, Player& player)
{
    (void)(owner.Get<Combat>()->IsDead() || GetLockedBox()->Empty());   // expect-lock
    (void)(owner.Get<Slot<Combat>>()->IsDead() || GetLockedBox()->Empty());   // expect-lock
}

void RangeFor(Zone& zone, Core::RwLocked<Box>& a)
{
    for (const auto& unit : a.RLock()->Items())   // expect-lock
    {
    }
}

void DigitSeparator(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    (void)a->F(1'000, b->G(), 2'000);   // expect-lock
}

void RawString(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    const char* text = R"(")"; (void)a->F(b->G()); const char* other = "z";   // expect-lock
}

void AutoAlias(Player& player, Core::RwLocked<Box>& other)
{
    auto& box = player.Get<MailModel>();   // 잠금 칸을 auto 별칭으로 받는다(리뷰 C1-07)
    (void)box->Count(other.WLock()->G());   // expect-lock
    const auto& readBox = context.player.Get<MailModel>();
    (void)(readBox->Count() + box->Count());   // expect-lock
}
