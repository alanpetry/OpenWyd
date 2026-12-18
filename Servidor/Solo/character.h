#pragma once
#include "Basedef.h"
#include "ItemEffect.h"
#include <cstdio>
#include <cstring>

namespace {
// TransKnight. Soul + 7 Confidence + 8 Trans + 7 Magic Sword.
// _MSG_ApplyBonus.cpp makes the final skills mutually exclusive.
constexpr unsigned transSkills = (1u << 30) | 0x7f | (0xff << 8) | (0x7f << 16);
constexpr int firstReserve = 5;
constexpr unsigned char reserveSlots[] = {6, 6, 6, 8, 11, 2, 3, 4, 5, 9, 14, 14};

STRUCT_ITEM refined(short id, int rank, unsigned char first = 0, unsigned char value = 0,
                    unsigned char second = 0, unsigned char other = 0) {
    STRUCT_ITEM item{};
    item.sIndex = id;
    item.stEffect[0].cEffect = EF_SANC;
    BASE_SetItemSanc(&item, rank, 0);
    item.stEffect[1].cEffect = first;
    item.stEffect[1].cValue = value;
    item.stEffect[2].cEffect = second;
    item.stEffect[2].cValue = other;
    return item;
}

STRUCT_ITEM mount(short id, short hp) {
    STRUCT_ITEM item{};
    item.sIndex = id;
    item.stEffect[0].sValue = hp;
    item.stEffect[1].cEffect = 120;
    item.stEffect[1].cValue = 60;
    item.stEffect[2].cEffect = 100;
    item.stEffect[2].cValue = 1;
    return item;
}

void equipKnight(STRUCT_MOB &mob) {
    auto &gear = mob.Equip;
    gear[0].sIndex = 6;         // Arch TK. Login adds the celestial face effects.
    gear[1] = refined(3507, 9); // Cythera Arcana
    gear[2] = refined(1230, 15, EF_DAMAGE, 30, EF_CRITICAL, 28);
    gear[3] = refined(1231, 15, EF_DAMAGE, 30, EF_CRITICAL, 28);
    gear[4] = refined(1232, 15, EF_DAMAGE, 30, EF_AC, 30);
    gear[5] = refined(1233, 15, EF_DAMAGE, 30, EF_ATTSPEED, 18);
    gear[6] = refined(3786, 15, EF_DAMAGE, 72, EF_ATTSPEED, 18); // Kaumodaki, two-handed
    gear[8] = refined(592, 9);                                   // Constitution earring
    gear[9] = refined(569, 9, EF_DAMAGE, 24);                    // Arcane amulet, Trans
    gear[10] = refined(631, 9, EF_CRITICAL, 32);                 // Spiritual stone
    gear[11] = refined(663, 9);                                  // Ankh of Glory
    gear[14] = mount(2380, 25000);                               // Red dragon
    gear[15] = refined(3199, 9);                                 // Neutral kingdom mantle

    auto &bag = mob.Carry;
    const short supplies[] = {404, 409, 404, 409, 404};
    for (int i = 0; i < firstReserve; ++i) {
        bag[i].sIndex = supplies[i];
        BASE_SetItemAmount(&bag[i], 120);
    }
    bag[5] = refined(3766, 15, EF_DAMAGE, 72, EF_ATTSPEED, 18); // Hrotti
    bag[6] = refined(3606, 15, EF_DAMAGE, 72, EF_ATTSPEED, 18); // Gaoth
    bag[7] = refined(2937, 15, EF_DAMAGE, 72, EF_ATTSPEED, 18); // Basileus
    bag[8] = refined(595, 9);
    bag[9] = refined(662, 9);
    bag[10] = refined(1238, 15, EF_DAMAGE, 24, EF_CRITICAL, 28);
    bag[11] = refined(1239, 15, EF_DAMAGE, 24, EF_CRITICAL, 28);
    bag[12] = refined(1240, 15, EF_DAMAGE, 24, EF_AC, 30);
    bag[13] = refined(1241, 15, EF_DAMAGE, 24, EF_ATTSPEED, 18);
    bag[14] = refined(567, 9, EF_DAMAGE, 24);
    bag[15] = mount(2379, 23000); // Fire tiger
    bag[16] = mount(2388, 25000); // Sleipnir
}

// Start with the actual class minimums and ask the server for the budget.
// No persisted characters or external account files participate in solo.
bool createKnight(MSG_CNFCharacterLogin &login, STRUCT_MOBExtra &extra) {
    extra.MortalFace = 1;
    auto &q = extra.QuestInfo;
    q.Arch.MortalLevel = 99;
    q.Arch.Level355 = q.Arch.Level370 = 1;
    q.Arch.Cristal = 4;
    q.Celestial.ArchLevel = 5;
    q.Celestial.CelestialLevel = q.Celestial.SubCelestialLevel = MAX_CLEVEL;
    q.Celestial.Lv40 = q.Celestial.Lv90 = 1;
    q.Celestial.Add120 = q.Celestial.Add150 = q.Celestial.Add180 = q.Celestial.Add200 = 1;
    q.Circle = q.Celestial.Arcana = 1;
    q.Celestial.Reset = 3;
    const unsigned char bar[] = {0, 10, 3, 5, 6, 8, 11, 12, 1, 4, 2, 13};
    memset(login.ShortSkill, -1, sizeof login.ShortSkill);
    memcpy(login.ShortSkill, bar + 4, sizeof bar - 4);

    // Both evolutions use TK so their gear and active shortcuts remain valid.
    for (int sub : {1, 0}) {
        extra.ClassMaster = sub ? SCELESTIAL : CELESTIALCS;
        STRUCT_MOB mob{};
        strcpy(mob.MobName, "Valen");
        mob.Class = 0;
        mob.Coin = 15000000;
        mob.Exp = g_pNextLevel_2[MAX_CLEVEL];
        mob.LearnedSkill = transSkills;
        memcpy(mob.SkillBar, bar, sizeof mob.SkillBar);
        auto &base = mob.BaseScore;
        const int *start = BaseSIDCHM[mob.Class];
        base.Level = MAX_CLEVEL;
        // Evolution constants in _MSG_Use_Item plus one AC per celestial level.
        base.Ac = (sub ? 230 : 1004) + base.Level;
        base.Damage = sub ? 0 : 400;
        base.Str = start[0];
        base.Int = start[1];
        base.Dex = start[2];
        base.Con = start[3];
        mob.CurrentScore = base;
        BASE_GetBonusScorePoint(&mob, &extra);
        const int budget = mob.ScoreBonus;
        if (budget != 6392)
            return false;
        base.Str = sub ? 3200 : 2000;
        base.Con = 1500;
        base.Dex += budget - (base.Str - start[0]) - (base.Con - start[3]);
        base.Special[0] = base.Special[1] = base.Special[3] = 200;
        base.Special[2] = 255;
        mob.CurrentScore = base;
        BASE_GetBonusScorePoint(&mob, &extra);
        BASE_GetBonusSkillPoint(&mob, &extra);
        BASE_GetHpMp(&mob, &extra);
        if (mob.ScoreBonus || mob.SkillBonus < 0)
            return false;
        base.Hp = base.MaxHp;
        base.Mp = base.MaxMp;
        mob.CurrentScore = base;
        auto &save = extra.SaveCelestial[sub];
        save.Class = mob.Class;
        save.Exp = mob.Exp;
        save.BaseScore = base;
        save.LearnedSkill = mob.LearnedSkill;
        save.SkillBonus = mob.SkillBonus;
        memcpy(save.SkillBar1, mob.SkillBar, sizeof save.SkillBar1);
        memcpy(save.SkillBar2, login.ShortSkill, sizeof save.SkillBar2);
        if (!sub)
            login.MOB = mob;
    }
    equipKnight(login.MOB);
    return true;
}

bool validateKnight(STRUCT_MOB &mob, STRUCT_MOBExtra &extra) {
    const auto &base = mob.BaseScore;
    int spent = 0;
    for (int i = 0; i < MAX_SKILL; ++i)
        if (mob.LearnedSkill & (1u << i))
            spent += g_pSpell[i].SkillPoint;
    if (mob.Class || extra.ClassMaster != CELESTIALCS || extra.MortalFace != 1 ||
        base.Level != MAX_CLEVEL || mob.Exp != g_pNextLevel_2[MAX_CLEVEL] || base.Str != 2000 ||
        base.Int != 4 || base.Dex != 2913 || base.Con != 1500 || mob.ScoreBonus || mob.SpecialBonus ||
        mob.LearnedSkill != transSkills || spent <= 0 ||
        spent + mob.SkillBonus != 1500 + 3 * MAX_CLEVEL ||
        base.Special[0] + base.Special[1] + base.Special[2] + base.Special[3] != 855 ||
        mob.Equip[0].sIndex != 6 || mob.Equip[7].sIndex || mob.Equip[15].sIndex != 3199)
        return false;
    auto compatible = [&](STRUCT_ITEM &item, int slot) {
        int rank = slot >= 2 && slot <= 6 ? REF_15 : 9;
        return BASE_CanEquip(&item, &mob.CurrentScore, slot, mob.Class, mob.Equip, &extra) &&
               (BASE_GetItemAbility(&item, EF_CLASS) & (1 << mob.Class)) &&
               (slot == 14 ? item.stEffect[0].sValue > 0 : BASE_GetItemSanc(&item) == rank);
    };
    for (int i : {1, 2, 3, 4, 5, 6, 8, 9, 10, 11, 14})
        if (!compatible(mob.Equip[i], i))
            return false;
    for (int i = 0; i < firstReserve; ++i) {
        auto &item = mob.Carry[i];
        if (BASE_GetItemAmount(&item) != 120 || BASE_GetItemAbility(&item, EF_VOLATILE) != 1 ||
            !(BASE_GetItemAbility(&item, EF_HP) || BASE_GetItemAbility(&item, EF_MP)))
            return false;
    }
    int index = firstReserve;
    for (int slot : reserveSlots)
        if (!compatible(mob.Carry[index++], slot))
            return false;
    return true;
}
} // namespace
