// check-locks.mjs 자기 시험: 이 파일에서는 아무것도 걸리면 안 된다.
struct Box;
Core::RwLocked<Box>& GetLockedBox();

void OneLockPerExpression(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    const auto value = b.WLock()->G();
    (void)a.RLock()->F(value);
    (void)a->X();
}

void NamedLockAcrossObjects(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    auto lock = a.WLock();   // 두 객체에 걸친 원자 처리(이름으로 받은 잠금은 새로 잠그지 않는다)
    lock->Put(b.RLock()->Take());
}

void PointersAreNotLocks(Unit* first, Unit* second)
{
    (void)(first->Id() == second->Id());
}

void BlocksSplitStatements(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    if (a->X())
    {
        (void)b->Y();
    }
    const auto items = a.RLock()->Items();
    for (const auto& item : items)
    {
        (void)b->Z(item);
    }
}

void AllowedByLineAbove(Core::RwLocked<Box>& a, Core::RwLocked<Box>& b)
{
    // lock-ok: 자기 시험(여러 줄 식이 시작하는 줄 위에 단 표시)
    (void)a->F(
        b->G());
}

void AliasOneLockPerExpression(Player& player)
{
    auto& box = player.Get<MailModel>();   // 별칭 자체는 잠그지 않는다
    const auto count = box->Count();
    (void)box.WLock()->Add(count);
    auto& bag = player.Get<BagModel>();   // 잠금 없는 모델은 . 으로 쓴다
    (void)bag.AddItem(count);
}

void StringsAndComments(Core::RwLocked<Box>& a)
{
    // a->X() && a->Y() 는 주석이다
    const char* text = "a->X() && a->Y()";
    const char c = '{';
    (void)a->X();
}
