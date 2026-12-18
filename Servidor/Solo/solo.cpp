// Dedicated instance for one tab. No accounts, listening sockets or external DB.
#include "ProcessClientMessage.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <emscripten.h>
#include <vector>
#include "character.h"

void ProcessDBMessage(char *);

namespace {
constexpr int player = 1;
alignas(16) char inbox[MAX_MESSAGE_SIZE];
std::vector<unsigned char> replies;
bool ready = false;
unsigned lastTick;
int spawned;
struct Destination {
    int x, y;
};
Destination routes[] = {{1122, 3800}, {1305, 1868}, {1512, 3778}, {3791, 2845}, {0, 0}, {1052, 1725}};
struct Entry {
    STRUCT_MOB mob;
    unsigned char shortcuts[16];
};
Entry entry;
void populate() {
    const auto &hero = pMob[player];
    for (int i = 1; i < mNPCGen.NumList; ++i) {
        const auto &row = mNPCGen.pList[i];
        if (row.Mode != MOB_USE || row.MinuteGenerate <= 0 || row.MinuteGenerate >= 500 ||
            row.CurrentNumMob >= row.MaxNumMob || row.Leader.CurrentScore.MaxHp <= 0 ||
            std::abs(row.SegmentListX[0] - hero.TargetX) > 96 ||
            std::abs(row.SegmentListY[0] - hero.TargetY) > 96)
            continue;
        GenerateMob(i, 0, 0);
    }
    spawned = 0;
    for (int i = MAX_USER; i < MAX_MOB; ++i)
        if (pMob[i].Mode)
            ++spawned;
}
} // namespace

CPSock::CPSock()
    : Sock(0), pSendBuffer(nullptr), pRecvBuffer(nullptr), nSendPosition(0), nRecvPosition(0),
      nProcPosition(0), nSentPosition(0), Init(0) {}
CPSock::~CPSock() = default;
BOOL CPSock::CloseSocket() {
    Sock = 0;
    return TRUE;
}
BOOL CPSock::SendMessageA() { return TRUE; }
BOOL CPSock::AddMessage(char *data, int size) {
    if (this != &pUser[player].cSock || !Sock)
        return TRUE;
    if (!data || size < (int)sizeof(HEADER) || size > MAX_MESSAGE_SIZE || replies.size() > 1048576)
        return FALSE;
    HEADER header;
    memcpy(&header, data, sizeof(header));
    header.Size = size;
    header.ClientTick = CurrentTime;
    size_t offset = replies.size();
    replies.resize(offset + size);
    memcpy(replies.data() + offset, &header, sizeof(header));
    memcpy(replies.data() + offset + sizeof(header), data + sizeof(header), size - sizeof(header));
    return TRUE;
}
BOOL CPSock::SendOneMessage(char *data, int size) { return AddMessage(data, size); }

extern "C" {
EMSCRIPTEN_KEEPALIVE const Entry *solo_start() {
    static_assert(sizeof(STRUCT_MOB) == 1040 && sizeof(Entry) == 1056);
    if (ready)
        return &entry;
    if (chdir("/TMSRV/Run"))
        return nullptr;
    ServerGroup = ServerIndex = 0;
    CurrentTime = timeGetTime();
    srand(CurrentTime);
    BASE_InitializeHitRate();
    ReadConfig();
    BASE_InitializeSkill();
    BASE_InitializeEffectName();
    BASE_InitializeItemList();
    BASE_InitializeInitItem();
    if (!BASE_InitializeAttribute())
        return nullptr;
    FILE *height = fopen("HeightMap.dat", "rb");
    if (!height)
        return nullptr;
    const auto bytes = fread(pHeightGrid, 1, sizeof(pHeightGrid), height);
    fclose(height);
    if (bytes != sizeof(pHeightGrid))
        return nullptr;
    BASE_ApplyAttribute((char *)pHeightGrid, MAX_GRIDX);
    BASE_InitializeMessage("Language.txt");
    if (!mNPCGen.ReadNPCGenerator())
        return nullptr;
    mSummon.Initialize();
    for (int i = 0; i < g_dwInitItem; ++i) {
        STRUCT_ITEM item{};
        item.sIndex = g_pInitItem[i].ItemIndex;
        CreateItem(g_pInitItem[i].PosX, g_pInitItem[i].PosY, &item, g_pInitItem[i].Rotate, 1);
    }
    auto &actor = pMob[player];
    auto &user = pUser[player];
    strcpy(user.AccountName, "SOLO");
    user.cSock.Sock = 1;
    user.Mode = USER_CHARWAIT;
    MSG_CNFCharacterLogin login{};
    login.Type = _MSG_DBCNFCharacterLogin;
    login.Size = sizeof login;
    login.ID = player;
    if (!createKnight(login, actor.Extra))
        return nullptr;
    ProcessDBMessage(reinterpret_cast<char *>(&login));
    auto &mob = actor.MOB;
    auto &score = mob.CurrentScore;
    if (user.Mode != USER_PLAY || !validateKnight(mob, actor.Extra))
        return nullptr;
    routes[4] = {actor.TargetX, actor.TargetY}; // official city roll
    DoTeleport(player, routes[0].x, routes[0].y);
    populate();
    // The client starts directly in Field. Skip the account and city packets.
    replies.clear();
    score.Hp = score.MaxHp;
    score.Mp = score.MaxMp;
    entry.mob = mob;
    entry.mob.SPX = actor.TargetX;
    entry.mob.SPY = actor.TargetY;
    memcpy(entry.shortcuts, user.CharShortSkill, sizeof entry.shortcuts);
    user.LastAction = _MSG_Action;
    user.LastActionTick = user.LastAttackTick = user.LastIllusionTick = SKIPCHECKTICK;
    SendCreateMob(player, player, 1);
    SendGridMob(player);
    lastTick = CurrentTime = timeGetTime();
    ready = true;
    return &entry;
}
EMSCRIPTEN_KEEPALIVE char *solo_inbox() { return inbox; }
EMSCRIPTEN_KEEPALIVE int solo_send(int length) {
    if (!ready || length < (int)sizeof(HEADER) || length > MAX_MESSAGE_SIZE)
        return 0;
    auto &h = *reinterpret_cast<HEADER *>(inbox);
    h.Size = length;
    h.ID = player;
    h.ClientTick = CurrentTime = timeGetTime();
    memset(inbox + length, 0, sizeof(inbox) - length);
    ProcessClientMessage(player, inbox, FALSE);
    return h.Type;
}
EMSCRIPTEN_KEEPALIVE unsigned solo_tick() {
    if (!ready)
        return 0;
    CurrentTime = timeGetTime();
    if (CurrentTime - lastTick >= 500) {
        lastTick = CurrentTime;
        ProcessSecTimer();
        if (SecCounter % 2 == 0) {
            auto &score = pMob[player].MOB.CurrentScore;
            auto &user = pUser[player];
            if (score.Hp > 0 && (user.HP > 0 || user.MP > 0 || SecCounter % 20 == 0)) {
                const int regen = SecCounter % 20 == 0 ? score.Level + 30 : 0;
                score.Hp = std::min(score.MaxHp, score.Hp + std::max(user.HP, 0) + regen);
                score.Mp = std::min(score.MaxMp, score.Mp + std::max(user.MP, 0) + regen);
                user.HP = user.MP = 0;
                SendHpMp(player);
            }
        }
        if (SecCounter % 20 == 0) {
            populate();
            ProcessDecayItem();
        }
    }
    return SecCounter;
}
EMSCRIPTEN_KEEPALIVE int solo_travel(unsigned place) {
    if (!ready || place >= sizeof(routes) / sizeof(routes[0]))
        return 0;
    CurrentTime = timeGetTime();
    DoTeleport(player, routes[place].x, routes[place].y);
    populate();
    return 1;
}
EMSCRIPTEN_KEEPALIVE int solo_item(int bag, unsigned index) {
    auto &mob = pMob[player].MOB;
    if (index >= (bag ? 30 : 16))
        return 0;
    auto &item = bag ? mob.Carry[index] : mob.Equip[index];
    return item.sIndex | (BASE_GetItemAmount(&item) << 16);
}
EMSCRIPTEN_KEEPALIVE int solo_count() { return spawned; }
EMSCRIPTEN_KEEPALIVE int solo_x() { return pMob[player].TargetX; }
EMSCRIPTEN_KEEPALIVE int solo_y() { return pMob[player].TargetY; }
EMSCRIPTEN_KEEPALIVE int solo_size() { return replies.size(); }
EMSCRIPTEN_KEEPALIVE unsigned char *solo_output() { return replies.data(); }
EMSCRIPTEN_KEEPALIVE void solo_drain() { replies.clear(); }
}
