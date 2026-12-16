using GameClient.Net;
using GameClient.Ui;
using Godot;

namespace GameClient.Game;

public partial class WorldScreen
{
    private sealed class Remote(CharacterView view, UnitKind kind, string name, NameplateSettings nameplates)
    {
        private readonly NameplateSettings _nameplates = nameplates;

        public CharacterView View { get; } = view;
        public UnitKind Kind { get; } = kind;
        public string Name { get; } = name;
        public BotKind BotKind { get; private set; }
        public BotState BotState { get; private set; }
        public float X { get; set; }
        public float Y { get; set; }
        public Int32 Hp { get; private set; }
        public Int32 MaxHp { get; private set; }

        /// <summary>내 존과 다르면 옆 존이 넘겨 준 고스트다.</summary>
        public UInt32 Zone { get; private set; }

        private string _zoneTag = string.Empty;
        private string _levelTag = string.Empty;

        public void SetLevel(Byte level) => _levelTag = LevelTag(level);

        /// <summary>머리 위 이름표 위 줄에 "[오프라인] 사냥 중"을 단다. 바뀌면 이름표를 다시 쓴다.</summary>
        public void SetBot(BotKind kind, BotState state)
        {
            if ((kind, state) == (BotKind, BotState))
            {
                return;
            }

            (BotKind, BotState) = (kind, state);
            SetHp(Hp, MaxHp);
        }

        public void SetHp(Int32 hp, Int32 maxHp)
        {
            (Hp, MaxHp) = (hp, maxHp);
            var mode = _nameplates.For(Kind);
            View.DisplayName = mode == NameplateMode.All ? FullLabel(hp, maxHp) : $"{_zoneTag}{Name}";
            View.ShowOverhead(NameplateSettings.IsNameShown(mode), NameplateSettings.IsBarShown(mode));
            View.SetFade(hp > 0 ? 1f : DeadFade);
            View.SetHp(hp, maxHp);
        }

        public void RefreshNameplate() => SetHp(Hp, MaxHp);

        /// <summary>값만 바꾸고 화면은 나중에(<see cref="RefreshNameplate"/>) 그린다: 맞는 순간까지 HP 막대를 남긴다.</summary>
        public void StoreHp(Int32 hp, Int32 maxHp) => (Hp, MaxHp) = (hp, maxHp);

        private string FullLabel(Int32 hp, Int32 maxHp)
        {
            var botLine = BotDisplay.HeadLine(BotKind, BotState);
            var top = botLine.Length > 0 ? $"{botLine}\n" : string.Empty;
            return hp > 0 ? $"{top}{_zoneTag}{Name}{_levelTag}  HP {hp}/{maxHp}"
                : $"{top}{_zoneTag}{Name}{_levelTag}  (쓰러짐)";
        }

        public void SetZone(UInt32 zone, UInt32 myZone)
        {
            Zone = zone;
            var tag = zone == myZone ? string.Empty : $"[존 {zone}] ";
            if (tag != _zoneTag)
            {
                _zoneTag = tag;
                SetHp(Hp, MaxHp);
            }
        }
    }
}
