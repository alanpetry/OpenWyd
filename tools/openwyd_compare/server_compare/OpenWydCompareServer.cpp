#if defined(OPENWYD_COMPARE) && defined(_DEBUG)

#include "OpenWydCompareServer.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <deque>
#include <string>
#include <vector>

#include "..\Basedef.h"
#include "..\CPSock.h"
#include "CUser.h"
#include "ProcessClientMessage.h"
#include "Server.h"

namespace
{
enum CompareState
{
    CompareDisabled,
    CompareArmed,
    CompareWaitingForCharacters,
    CompareActive,
    CompareClosing,
    CompareFaulted
};

enum CompareRole
{
    CompareNotPaired,
    CompareMaster,
    CompareShadow
};

struct PendingPacket
{
    std::vector<unsigned char> bytes;
    DWORD receivedAt;
};

CompareState g_state = CompareDisabled;
bool g_initialized = false;
bool g_reenteringClient = false;
bool g_reenteringDb = false;
bool g_closingPair = false;
bool g_cleanupPending = false;
bool g_cleanupExpectedShadowNoNeedSave = false;
bool g_activatingPair = false;
HANDLE g_compareLog = INVALID_HANDLE_VALUE;
std::string g_masterAccount;
std::string g_shadowAccount;
int g_masterConn = 0;
int g_shadowConn = 0;
int g_masterSlot = -1;
int g_shadowSlot = -1;
DWORD g_waitStartedAt = 0;
DWORD g_cleanupStartedAt = 0;
DWORD g_pairTimeoutMs = 10000;
unsigned int g_shadowKeywordSeed = 0x4F575944u;
unsigned int g_shadowClientKeywordState = 0x4F575944u;
unsigned int g_shadowDbKeywordState = 0x0B150A16u;
unsigned int g_shadowClientKeywordCounter = 0;
unsigned int g_shadowDbKeywordCounter = 0;
unsigned int g_shadowCleanupNoNeedSaveCounter = 0;
unsigned int g_completedPairCounter = 0;
int g_shadowReleasedBytes = 0;
int g_shadowAwaitingMasterBytes = 0;
__declspec(thread) int g_dbKeywordScopeDepth = 0;
__declspec(thread) int g_dbKeywordScopeRole = CompareNotPaired;
__declspec(thread) int g_dbKeywordScopeConsumed = 0;
std::vector<unsigned char> g_masterCharacter;
std::vector<unsigned char> g_shadowCharacter;
std::vector<unsigned char> g_masterRanking;
std::vector<unsigned char> g_shadowRanking;
std::deque<PendingPacket> g_masterInput;
std::deque<PendingPacket> g_shadowInput;

// The official client wire packet appends SecretCode[16] to the server's
// legacy Header + Slot + Force definition. TMSrv deliberately forwards only
// its legacy structure to DBSrv, where CPSock::AddMessage rewrites Size.
const int kClientCharacterLoginSecretCodeBytes = 16;
const int kServerCharacterLoginPacketSize =
    static_cast<int>(sizeof(MSG_CharacterLogin));
const int kClientCharacterLoginWireSize =
    kServerCharacterLoginPacketSize +
    kClientCharacterLoginSecretCodeBytes;
typedef char CompareServerCharacterLoginLayoutMustBeHeaderAndTwoInts[
    sizeof(MSG_CharacterLogin) ==
        sizeof(MSG_STANDARD) + sizeof(int) * 2
        ? 1
        : -1];

BOOL CompareBeforeAddMessage(CPSock* socket, char* message, int size);
BOOL CompareAfterAddMessage(CPSock* socket, int encryptedOffset, int size);
BOOL CompareSendMessage(CPSock* socket);
BOOL CompareChooseKeyword(
    CPSock* socket,
    char* message,
    int size,
    unsigned char* keyword,
    BOOL* useOverride);

enum EnvironmentReadResult
{
    EnvironmentMissing,
    EnvironmentPresent,
    EnvironmentTooLong,
    EnvironmentReadError
};

void FailCompareLog(const char* operation, DWORD error)
{
    char line[512] = { 0 };
    sprintf_s(
        line,
        sizeof(line),
        "OPENWYD_COMPARE fatal logging failure operation=%s error=%lu\r\n",
        operation != NULL ? operation : "unknown",
        static_cast<unsigned long>(error));
    OutputDebugStringA(line);
    fprintf(stderr, "%s", line);
    fflush(stderr);
    ExitProcess(ERROR_OPEN_FAILED);
}

void OpenCompareLog()
{
    char path[MAX_PATH] = { 0 };
    DWORD length = GetEnvironmentVariableA(
        "OPENWYD_COMPARE_LOG",
        path,
        static_cast<DWORD>(sizeof(path)));
    if (length == 0)
        strcpy_s(path, sizeof(path), "Log\\openwyd-compare.log");
    else if (length >= sizeof(path))
        FailCompareLog("OPENWYD_COMPARE_LOG-too-long", ERROR_BUFFER_OVERFLOW);

    g_compareLog = CreateFileA(
        path,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        NULL);
    if (g_compareLog == INVALID_HANDLE_VALUE)
        FailCompareLog("CreateFileA", GetLastError());
}

void CompareLog(const char* eventName, const char* detail)
{
    char line[768] = { 0 };
    SYSTEMTIME now;
    GetSystemTime(&now);
    sprintf_s(
        line,
        sizeof(line),
        "OPENWYD_COMPARE utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ "
        "pid=%lu shadow event=%s state=%d master=%d shadow=%d detail=%s\r\n",
        now.wYear,
        now.wMonth,
        now.wDay,
        now.wHour,
        now.wMinute,
        now.wSecond,
        now.wMilliseconds,
        static_cast<unsigned long>(GetCurrentProcessId()),
        eventName,
        static_cast<int>(g_state),
        g_masterConn,
        g_shadowConn,
        detail != NULL ? detail : "");
    DWORD written = 0;
    DWORD size = static_cast<DWORD>(strlen(line));
    if (g_compareLog == INVALID_HANDLE_VALUE ||
        !WriteFile(g_compareLog, line, size, &written, NULL) ||
        written != size ||
        !FlushFileBuffers(g_compareLog))
    {
        FailCompareLog("WriteFile/FlushFileBuffers", GetLastError());
    }
    Log(line, "-compare", 0);
}

EnvironmentReadResult ReadEnvironment(
    const char* name,
    std::string* value,
    DWORD* error)
{
    *value = std::string();
    *error = ERROR_SUCCESS;
    char buffer[256] = { 0 };
    SetLastError(ERROR_SUCCESS);
    DWORD size = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
    if (size == 0)
    {
        DWORD readError = GetLastError();
        if (readError == ERROR_ENVVAR_NOT_FOUND)
            return EnvironmentMissing;
        if (readError == ERROR_SUCCESS)
            return EnvironmentPresent;
        *error = readError;
        return EnvironmentReadError;
    }
    if (size >= sizeof(buffer))
        return EnvironmentTooLong;
    value->assign(buffer, size);
    return EnvironmentPresent;
}

std::string UpperAccount(const std::string& value)
{
    std::string result(value);
    for (size_t i = 0; i < result.size(); ++i)
    {
        if (result[i] >= 'a' && result[i] <= 'z')
            result[i] = static_cast<char>(result[i] - ('a' - 'A'));
    }
    return result;
}

bool ValidConnection(int conn)
{
    return conn > 0 && conn < MAX_USER;
}

void ClearPairData()
{
    g_masterConn = 0;
    g_shadowConn = 0;
    g_masterSlot = -1;
    g_shadowSlot = -1;
    g_waitStartedAt = 0;
    g_cleanupStartedAt = 0;
    g_cleanupPending = false;
    g_shadowClientKeywordState = g_shadowKeywordSeed;
    g_shadowDbKeywordState = g_shadowKeywordSeed ^ 0x44425352u;
    g_shadowClientKeywordCounter = 0;
    g_shadowDbKeywordCounter = 0;
    g_shadowCleanupNoNeedSaveCounter = 0;
    g_cleanupExpectedShadowNoNeedSave = false;
    g_shadowReleasedBytes = 0;
    g_shadowAwaitingMasterBytes = 0;
    g_masterCharacter.clear();
    g_shadowCharacter.clear();
    g_masterRanking.clear();
    g_shadowRanking.clear();
    g_masterInput.clear();
    g_shadowInput.clear();
}

void CloseConfiguredConnections()
{
    int master = g_masterConn;
    int shadow = g_shadowConn;

    if (!ValidConnection(master))
    {
        for (int conn = 1; conn < MAX_USER; ++conn)
        {
            if (_stricmp(pUser[conn].AccountName, g_masterAccount.c_str()) == 0)
            {
                master = conn;
                break;
            }
        }
    }
    if (!ValidConnection(shadow))
    {
        for (int conn = 1; conn < MAX_USER; ++conn)
        {
            if (_stricmp(pUser[conn].AccountName, g_shadowAccount.c_str()) == 0)
            {
                shadow = conn;
                break;
            }
        }
    }

    g_closingPair = true;
    if (ValidConnection(shadow) && pUser[shadow].cSock.Sock != 0)
        CloseUser(shadow);
    if (ValidConnection(master) && master != shadow && pUser[master].cSock.Sock != 0)
        CloseUser(master);
    g_closingPair = false;
}

void CompareFault(const char* reason)
{
    if (g_state == CompareFaulted)
        return;

    g_state = CompareFaulted;
    CPSock_SetCompareHooks(NULL, NULL, NULL, NULL);
    CompareLog("fault", reason);
    CloseConfiguredConnections();
    ClearPairData();
}

void FinalizePairCleanup()
{
    if (!g_cleanupPending || g_closingPair)
        return;
    if (g_state != CompareClosing)
    {
        CompareFault("pair cleanup completed outside closing state");
        return;
    }

    bool masterEmpty =
        !ValidConnection(g_masterConn) ||
        pUser[g_masterConn].Mode == USER_EMPTY;
    bool shadowEmpty =
        !ValidConnection(g_shadowConn) ||
        pUser[g_shadowConn].Mode == USER_EMPTY;
    if (!masterEmpty || !shadowEmpty)
    {
        if (g_cleanupStartedAt != 0 &&
            static_cast<DWORD>(
                GetTickCount() - g_cleanupStartedAt) > g_pairTimeoutMs)
        {
            CompareFault(
                "timed out waiting for official pair logout completion");
        }
        return;
    }

    unsigned int expectedNoNeedSave =
        g_cleanupExpectedShadowNoNeedSave ? 1u : 0u;
    if (g_shadowCleanupNoNeedSaveCounter != expectedNoNeedSave)
    {
        CompareFault(
            "shadow cleanup did not isolate exactly its expected DBNoNeedSave");
        return;
    }

    ++g_completedPairCounter;
    char detail[224] = { 0 };
    sprintf_s(
        detail,
        sizeof(detail),
        "cleanup complete pair=%u clientSeed=0x%08X dbSeed=0x%08X "
        "clientCounter=%u dbCounter=%u shadowNoNeedSave=%u",
        g_completedPairCounter,
        g_shadowKeywordSeed,
        g_shadowKeywordSeed ^ 0x44425352u,
        g_shadowClientKeywordCounter,
        g_shadowDbKeywordCounter,
        g_shadowCleanupNoNeedSaveCounter);
    CompareLog("pair-closed", detail);

    g_cleanupPending = false;
    ClearPairData();
    g_state = CompareArmed;
}

void EnsureInitialized()
{
    if (g_initialized)
        return;

    g_initialized = true;
    std::string enabled;
    DWORD environmentError = ERROR_SUCCESS;
    EnvironmentReadResult enabledResult = ReadEnvironment(
        "OPENWYD_COMPARE_SHADOW",
        &enabled,
        &environmentError);
    if (enabledResult == EnvironmentMissing)
    {
        g_state = CompareDisabled;
        return;
    }

    OpenCompareLog();
    if (enabledResult != EnvironmentPresent)
    {
        g_state = CompareFaulted;
        CompareLog(
            "configuration-error",
            enabledResult == EnvironmentTooLong
                ? "OPENWYD_COMPARE_SHADOW exceeds 255 bytes"
                : "OPENWYD_COMPARE_SHADOW could not be read");
        return;
    }
    if (enabled != "1")
    {
        g_state = CompareFaulted;
        CompareLog("configuration-error", "OPENWYD_COMPARE_SHADOW must be exactly 1");
        return;
    }

    std::string masterAccount;
    std::string shadowAccount;
    EnvironmentReadResult masterResult = ReadEnvironment(
        "OPENWYD_COMPARE_MASTER_ACCOUNT",
        &masterAccount,
        &environmentError);
    EnvironmentReadResult shadowResult = ReadEnvironment(
        "OPENWYD_COMPARE_SHADOW_ACCOUNT",
        &shadowAccount,
        &environmentError);
    if ((masterResult != EnvironmentMissing &&
            masterResult != EnvironmentPresent) ||
        (shadowResult != EnvironmentMissing &&
            shadowResult != EnvironmentPresent))
    {
        g_state = CompareFaulted;
        CompareLog(
            "configuration-error",
            "paired account environment value exceeds 255 bytes or could not be read");
        return;
    }
    g_masterAccount = UpperAccount(masterAccount);
    g_shadowAccount = UpperAccount(shadowAccount);
    if (g_masterAccount.empty() || g_shadowAccount.empty() ||
        g_masterAccount.size() >= ACCOUNTNAME_LENGTH ||
        g_shadowAccount.size() >= ACCOUNTNAME_LENGTH ||
        g_masterAccount == g_shadowAccount)
    {
        g_state = CompareFaulted;
        CompareLog("configuration-error", "paired account names are missing, too long, or equal");
        return;
    }

    std::string timeout;
    EnvironmentReadResult timeoutResult = ReadEnvironment(
        "OPENWYD_COMPARE_PAIR_TIMEOUT_MS",
        &timeout,
        &environmentError);
    if (timeoutResult != EnvironmentMissing &&
        timeoutResult != EnvironmentPresent)
    {
        g_state = CompareFaulted;
        CompareLog(
            "configuration-error",
            "OPENWYD_COMPARE_PAIR_TIMEOUT_MS exceeds 255 bytes or could not be read");
        return;
    }
    if (timeoutResult == EnvironmentPresent && !timeout.empty())
    {
        char* end = NULL;
        unsigned long parsed = strtoul(timeout.c_str(), &end, 10);
        if (end == NULL || *end != 0 || parsed < 1000 || parsed > 60000)
        {
            g_state = CompareFaulted;
            CompareLog("configuration-error", "OPENWYD_COMPARE_PAIR_TIMEOUT_MS must be 1000..60000");
            return;
        }
        g_pairTimeoutMs = static_cast<DWORD>(parsed);
    }

    std::string keywordSeed;
    EnvironmentReadResult seedResult = ReadEnvironment(
        "OPENWYD_COMPARE_SHADOW_KEYWORD_SEED",
        &keywordSeed,
        &environmentError);
    if (seedResult != EnvironmentMissing &&
        seedResult != EnvironmentPresent)
    {
        g_state = CompareFaulted;
        CompareLog(
            "configuration-error",
            "OPENWYD_COMPARE_SHADOW_KEYWORD_SEED exceeds 255 bytes or could not be read");
        return;
    }
    if (seedResult == EnvironmentPresent && !keywordSeed.empty())
    {
        char* end = NULL;
        unsigned long parsed = strtoul(keywordSeed.c_str(), &end, 0);
        if (end == NULL || end == keywordSeed.c_str() || *end != 0)
        {
            g_state = CompareFaulted;
            CompareLog(
                "configuration-error",
                "OPENWYD_COMPARE_SHADOW_KEYWORD_SEED must be a 32-bit integer");
            return;
        }
        g_shadowKeywordSeed = static_cast<unsigned int>(parsed);
    }
    g_shadowClientKeywordState = g_shadowKeywordSeed;
    g_shadowDbKeywordState = g_shadowKeywordSeed ^ 0x44425352u;
    g_shadowClientKeywordCounter = 0;
    g_shadowDbKeywordCounter = 0;

    g_state = CompareArmed;
    CPSock_SetCompareHooks(
        CompareBeforeAddMessage,
        CompareAfterAddMessage,
        CompareSendMessage,
        CompareChooseKeyword);
    char detail[160] = { 0 };
    sprintf_s(
        detail,
        sizeof(detail),
        "waiting for pair clientSeed=0x%08X dbSeed=0x%08X "
        "clientCounter=0 dbCounter=0",
        g_shadowKeywordSeed,
        g_shadowKeywordSeed ^ 0x44425352u);
    CompareLog("armed", detail);
}

CompareRole RoleForAccount(const char* account)
{
    if (account == NULL || account[0] == 0)
        return CompareNotPaired;
    if (_stricmp(account, g_masterAccount.c_str()) == 0)
        return CompareMaster;
    if (_stricmp(account, g_shadowAccount.c_str()) == 0)
        return CompareShadow;
    return CompareNotPaired;
}

CompareRole RoleForConnection(int conn)
{
    if (!ValidConnection(conn))
        return CompareNotPaired;
    if (conn == g_masterConn)
        return CompareMaster;
    if (conn == g_shadowConn)
        return CompareShadow;
    return CompareNotPaired;
}

void RememberConnection(CompareRole role, int conn)
{
    if (role == CompareMaster)
    {
        if (ValidConnection(g_masterConn) && g_masterConn != conn)
        {
            CompareFault("master account appeared on two connections");
            return;
        }
        g_masterConn = conn;
    }
    else if (role == CompareShadow)
    {
        if (ValidConnection(g_shadowConn) && g_shadowConn != conn)
        {
            CompareFault("shadow account appeared on two connections");
            return;
        }
        g_shadowConn = conn;
    }
}

bool IsElapsed(DWORD startedAt, DWORD timeout)
{
    return startedAt != 0 && static_cast<DWORD>(GetTickCount() - startedAt) > timeout;
}

void NormalizeHeader(MSG_STANDARD* message)
{
    message->KeyWord = 0;
    message->CheckSum = 0;
    message->ID = 0;
    message->ClientTick = 0;
}

bool EquivalentCharacterPackets(
    const std::vector<unsigned char>& masterBytes,
    const std::vector<unsigned char>& shadowBytes,
    size_t* firstDifference)
{
    if (masterBytes.size() != sizeof(MSG_CNFCharacterLogin) ||
        shadowBytes.size() != sizeof(MSG_CNFCharacterLogin))
    {
        *firstDifference = 0;
        return false;
    }

    MSG_CNFCharacterLogin master;
    MSG_CNFCharacterLogin shadow;
    memcpy(&master, &masterBytes[0], sizeof(master));
    memcpy(&shadow, &shadowBytes[0], sizeof(shadow));

    NormalizeHeader(reinterpret_cast<MSG_STANDARD*>(&master));
    NormalizeHeader(reinterpret_cast<MSG_STANDARD*>(&shadow));
    memset(master.MOB.MobName, 0, sizeof(master.MOB.MobName));
    memset(shadow.MOB.MobName, 0, sizeof(shadow.MOB.MobName));

    const unsigned char* left = reinterpret_cast<const unsigned char*>(&master);
    const unsigned char* right = reinterpret_cast<const unsigned char*>(&shadow);
    for (size_t i = 0; i < sizeof(master); ++i)
    {
        if (left[i] != right[i])
        {
            *firstDifference = i;
            return false;
        }
    }
    return true;
}

void CanonicalizeRankingEntry(STRUCT_RANKING* entry, bool hideName)
{
    if (entry->Name[0] == 0)
    {
        memset(entry, 0, sizeof(*entry));
        return;
    }

    char* terminator = reinterpret_cast<char*>(
        memchr(entry->Name, 0, sizeof(entry->Name)));
    if (terminator != NULL)
    {
        memset(
            terminator,
            0,
            sizeof(entry->Name) -
                static_cast<size_t>(terminator - entry->Name));
    }
    if (hideName)
        memset(entry->Name, 0, sizeof(entry->Name));
}

bool EquivalentRankingPackets(
    const std::vector<unsigned char>& masterBytes,
    const std::vector<unsigned char>& shadowBytes,
    size_t* firstDifference)
{
    if (masterBytes.size() != sizeof(MSG_SendExpRanking) ||
        shadowBytes.size() != sizeof(MSG_SendExpRanking))
    {
        *firstDifference = 0;
        return false;
    }

    MSG_SendExpRanking master(0);
    MSG_SendExpRanking shadow(0);
    memcpy(&master, &masterBytes[0], sizeof(master));
    memcpy(&shadow, &shadowBytes[0], sizeof(shadow));

    NormalizeHeader(reinterpret_cast<MSG_STANDARD*>(&master));
    NormalizeHeader(reinterpret_cast<MSG_STANDARD*>(&shadow));
    CanonicalizeRankingEntry(&master.PlayerAbove, false);
    CanonicalizeRankingEntry(&shadow.PlayerAbove, false);
    CanonicalizeRankingEntry(&master.PlayerRank, true);
    CanonicalizeRankingEntry(&shadow.PlayerRank, true);
    CanonicalizeRankingEntry(&master.PlayerUnder, false);
    CanonicalizeRankingEntry(&shadow.PlayerUnder, false);

    const unsigned char* left = reinterpret_cast<const unsigned char*>(&master);
    const unsigned char* right = reinterpret_cast<const unsigned char*>(&shadow);
    for (size_t i = 0; i < sizeof(master); ++i)
    {
        if (left[i] != right[i])
        {
            *firstDifference = i;
            return false;
        }
    }
    return true;
}

// TMSrv's legacy MSG_MessageWhisper has String[100], while this checkout's
// official client wire structure has MobName[16], String[128], Color, and
// two ABI tail-padding bytes (160 bytes total on Win32). Keep the diagnostic
// layout explicit instead of casting the client packet to the server struct.
typedef char CompareWhisperHeaderMustBeTwelveBytes[
    sizeof(MSG_STANDARD) == 12 ? 1 : -1];
const size_t kClientWhisperMobNameOffset = sizeof(MSG_STANDARD);
const size_t kClientWhisperMobNameBytes = 16;
const size_t kClientWhisperStringOffset =
    kClientWhisperMobNameOffset + kClientWhisperMobNameBytes;
const size_t kClientWhisperStringBytes = 128;
const size_t kClientWhisperColorOffset =
    kClientWhisperStringOffset + kClientWhisperStringBytes;
const size_t kClientWhisperColorBytes = sizeof(short);
const size_t kClientWhisperWireBytes = 160;

unsigned int HashPacketRange(
    const std::vector<unsigned char>& bytes,
    size_t offset,
    size_t count)
{
    unsigned int hash = 2166136261u;
    if (offset >= bytes.size())
        return hash;

    size_t available = bytes.size() - offset;
    if (count > available)
        count = available;
    for (size_t i = 0; i < count; ++i)
    {
        hash ^= bytes[offset + i];
        hash *= 16777619u;
    }
    return hash;
}

size_t BoundedPacketStringLength(
    const std::vector<unsigned char>& bytes,
    size_t offset,
    size_t capacity)
{
    if (offset >= bytes.size())
        return 0;

    size_t available = bytes.size() - offset;
    if (capacity > available)
        capacity = available;
    for (size_t i = 0; i < capacity; ++i)
    {
        if (bytes[offset + i] == 0)
            return i;
    }
    return capacity;
}

bool PacketStringEquals(
    const std::vector<unsigned char>& bytes,
    size_t offset,
    size_t capacity,
    const char* expected)
{
    size_t expectedLength = strlen(expected);
    if (expectedLength >= capacity ||
        offset > bytes.size() ||
        expectedLength + 1 > bytes.size() - offset)
    {
        return false;
    }
    return memcmp(&bytes[offset], expected, expectedLength) == 0 &&
        bytes[offset + expectedLength] == 0;
}

const char* KnownWhisperTarget(
    const std::vector<unsigned char>& bytes)
{
    if (PacketStringEquals(
        bytes,
        kClientWhisperMobNameOffset,
        kClientWhisperMobNameBytes,
        "day"))
    {
        return "day";
    }
    if (PacketStringEquals(
        bytes,
        kClientWhisperMobNameOffset,
        kClientWhisperMobNameBytes,
        "tab"))
    {
        return "tab";
    }
    if (PacketStringEquals(
        bytes,
        kClientWhisperMobNameOffset,
        kClientWhisperMobNameBytes,
        "time"))
    {
        return "time";
    }
    return "other";
}

const char* ClientPacketRegion(size_t offset)
{
    if (offset < sizeof(MSG_STANDARD))
        return "header";
    if (offset < kClientWhisperStringOffset)
        return "whisper-mob-name";
    if (offset < kClientWhisperColorOffset)
        return "whisper-string";
    if (offset < kClientWhisperColorOffset + kClientWhisperColorBytes)
        return "whisper-color";
    return "whisper-tail-padding";
}

void FormatClientPacketMismatch(
    const std::vector<unsigned char>& master,
    const std::vector<unsigned char>& shadow,
    size_t firstDifference,
    char* detail,
    size_t detailSize)
{
    const MSG_STANDARD* masterHeader =
        reinterpret_cast<const MSG_STANDARD*>(&master[0]);
    const MSG_STANDARD* shadowHeader =
        reinterpret_cast<const MSG_STANDARD*>(&shadow[0]);

    if (masterHeader->Type != _MSG_MessageWhisper ||
        shadowHeader->Type != _MSG_MessageWhisper)
    {
        sprintf_s(
            detail,
            detailSize,
            "input mismatch masterType=0x%04X shadowType=0x%04X "
            "masterSize=%u shadowSize=%u byte=%u "
            "masterHash=%08X shadowHash=%08X",
            static_cast<unsigned short>(masterHeader->Type),
            static_cast<unsigned short>(shadowHeader->Type),
            static_cast<unsigned int>(master.size()),
            static_cast<unsigned int>(shadow.size()),
            static_cast<unsigned int>(firstDifference),
            HashPacketRange(master, 0, master.size()),
            HashPacketRange(shadow, 0, shadow.size()));
        return;
    }

    size_t masterMobLength = BoundedPacketStringLength(
        master,
        kClientWhisperMobNameOffset,
        kClientWhisperMobNameBytes);
    size_t shadowMobLength = BoundedPacketStringLength(
        shadow,
        kClientWhisperMobNameOffset,
        kClientWhisperMobNameBytes);
    size_t masterStringLength = BoundedPacketStringLength(
        master,
        kClientWhisperStringOffset,
        kClientWhisperStringBytes);
    size_t shadowStringLength = BoundedPacketStringLength(
        shadow,
        kClientWhisperStringOffset,
        kClientWhisperStringBytes);

    // Do not put arbitrary chat or character text in the persistent log.
    // Full fixed-field hashes retain byte-level evidence, including bytes after
    // the first NUL, while known automatic control targets are safe to name.
    sprintf_s(
        detail,
        detailSize,
        "input mismatch masterType=0x%04X shadowType=0x%04X "
        "masterSize=%u shadowSize=%u expectedWhisperWire=%u byte=%u "
        "region=%s whisperTarget=%s/%s "
        "mobLen=%u/%u mobHash=%08X/%08X textLen=%u/%u "
        "textHash=%08X/%08X",
        static_cast<unsigned short>(masterHeader->Type),
        static_cast<unsigned short>(shadowHeader->Type),
        static_cast<unsigned int>(master.size()),
        static_cast<unsigned int>(shadow.size()),
        static_cast<unsigned int>(kClientWhisperWireBytes),
        static_cast<unsigned int>(firstDifference),
        ClientPacketRegion(firstDifference),
        KnownWhisperTarget(master),
        KnownWhisperTarget(shadow),
        static_cast<unsigned int>(masterMobLength),
        static_cast<unsigned int>(shadowMobLength),
        HashPacketRange(
            master,
            kClientWhisperMobNameOffset,
            kClientWhisperMobNameBytes),
        HashPacketRange(
            shadow,
            kClientWhisperMobNameOffset,
            kClientWhisperMobNameBytes),
        static_cast<unsigned int>(masterStringLength),
        static_cast<unsigned int>(shadowStringLength),
        HashPacketRange(
            master,
            kClientWhisperStringOffset,
            kClientWhisperStringBytes),
        HashPacketRange(
            shadow,
            kClientWhisperStringOffset,
            kClientWhisperStringBytes));
}

bool EquivalentClientPackets(
    const std::vector<unsigned char>& master,
    const std::vector<unsigned char>& shadow,
    size_t* firstDifference)
{
    if (master.size() != shadow.size())
    {
        *firstDifference = 0;
        return false;
    }

    for (size_t i = 0; i < master.size(); ++i)
    {
        // Keyword and checksum are transport randomness. ReadMessage has
        // already decrypted every byte from offset four onwards.
        if (i == 2 || i == 3)
            continue;
        if (master[i] != shadow[i])
        {
            *firstDifference = i;
            return false;
        }
    }
    return true;
}

int ConnectionForSocket(CPSock* socket)
{
    if (socket == NULL)
        return 0;
    if (ValidConnection(g_masterConn) &&
        socket == &pUser[g_masterConn].cSock)
    {
        return g_masterConn;
    }
    if (ValidConnection(g_shadowConn) &&
        socket == &pUser[g_shadowConn].cSock)
    {
        return g_shadowConn;
    }
    if (g_state == CompareActive ||
        (ValidConnection(g_masterConn) && ValidConnection(g_shadowConn)))
    {
        return 0;
    }
    for (int conn = 1; conn < MAX_USER; ++conn)
    {
        if (socket == &pUser[conn].cSock)
            return conn;
    }
    return 0;
}

void GenerateShadowKeyword(
    bool dbDomain,
    unsigned char* keyword)
{
    unsigned int* state = dbDomain
        ? &g_shadowDbKeywordState
        : &g_shadowClientKeywordState;
    unsigned int* counter = dbDomain
        ? &g_shadowDbKeywordCounter
        : &g_shadowClientKeywordCounter;
    *state = *state * 1664525u + 1013904223u;
    ++(*counter);
    *keyword = static_cast<unsigned char>(*state >> 24);

    char detail[192] = { 0 };
    sprintf_s(
        detail,
        sizeof(detail),
        "domain=%s seed=0x%08X clientCounter=%u dbCounter=%u keyword=%u",
        dbDomain ? "tm-to-db" : "tm-to-client",
        dbDomain
            ? (g_shadowKeywordSeed ^ 0x44425352u)
            : g_shadowKeywordSeed,
        g_shadowClientKeywordCounter,
        g_shadowDbKeywordCounter,
        static_cast<unsigned int>(*keyword));
    CompareLog("shadow-keyword", detail);
}

BOOL CompareChooseKeyword(
    CPSock* socket,
    char* message,
    int size,
    unsigned char* keyword,
    BOOL* useOverride)
{
    if (keyword == NULL || useOverride == NULL)
    {
        CompareFault("keyword hook received an invalid output pointer");
        return FALSE;
    }
    *keyword = 0;
    *useOverride = FALSE;

    if (socket == &DBServerSocket)
    {
        if (g_dbKeywordScopeDepth == 0)
        {
            if (g_state != CompareClosing)
                return TRUE;
            if (!g_cleanupPending ||
                message == NULL ||
                size < static_cast<int>(sizeof(MSG_STANDARD)))
            {
                CompareFault(
                    "closing DB keyword arrived outside valid pair cleanup");
                return FALSE;
            }

            MSG_STANDARD* cleanup =
                reinterpret_cast<MSG_STANDARD*>(message);
            if (cleanup->ID != g_shadowConn)
                return TRUE;
            if (cleanup->Type != _MSG_DBNoNeedSave ||
                size != static_cast<int>(sizeof(MSG_STANDARD)) ||
                g_shadowCleanupNoNeedSaveCounter != 0)
            {
                CompareFault(
                    "shadow cleanup emitted an unexpected DB packet");
                return FALSE;
            }

            GenerateShadowKeyword(true, keyword);
            ++g_shadowCleanupNoNeedSaveCounter;
            *useOverride = TRUE;
            return TRUE;
        }
        if (g_dbKeywordScopeDepth != 1 ||
            g_dbKeywordScopeConsumed != 0)
        {
            CompareFault(
                "DB keyword scope was nested or consumed more than once");
            return FALSE;
        }
        ++g_dbKeywordScopeConsumed;
        CompareRole dbRole =
            static_cast<CompareRole>(g_dbKeywordScopeRole);
        if (dbRole == CompareShadow)
        {
            if (g_state != CompareArmed &&
                g_state != CompareWaitingForCharacters)
            {
                CompareFault(
                    "shadow DB keyword requested outside pre-pair state");
                return FALSE;
            }
            GenerateShadowKeyword(true, keyword);
            *useOverride = TRUE;
        }
        return TRUE;
    }

    int conn = ConnectionForSocket(socket);
    if (!ValidConnection(conn))
        return TRUE;

    if (memchr(
            pUser[conn].AccountName,
            0,
            sizeof(pUser[conn].AccountName)) == NULL)
    {
        CompareFault("output account name is not NUL terminated");
        return FALSE;
    }

    CompareRole role = RoleForConnection(conn);
    if (role == CompareShadow)
    {
        if (g_state != CompareArmed &&
            g_state != CompareWaitingForCharacters)
        {
            CompareFault("shadow keyword requested outside pre-pair state");
            return FALSE;
        }

        GenerateShadowKeyword(false, keyword);
        *useOverride = TRUE;
        return TRUE;
    }
    if (role == CompareMaster)
        return TRUE;

    if (RoleForAccount(pUser[conn].AccountName) != CompareNotPaired)
    {
        CompareFault(
            "configured-account output occurred before authenticated role binding");
        return FALSE;
    }
    return TRUE;
}

bool NormalizeShadowSendBuffer()
{
    CPSock* shadow = &pUser[g_shadowConn].cSock;
    if (shadow->nSentPosition > 0)
        shadow->RefreshSendBuffer();
    if (shadow->nSentPosition != 0 ||
        shadow->nSendPosition < 0 ||
        shadow->nSendPosition !=
            g_shadowReleasedBytes + g_shadowAwaitingMasterBytes)
    {
        CompareFault("shadow send-buffer accounting invariant failed");
        return false;
    }
    return true;
}

BOOL SendReleasedShadowBytes()
{
    if (!NormalizeShadowSendBuffer())
        return FALSE;
    if (g_shadowReleasedBytes == 0)
        return TRUE;

    CPSock* shadow = &pUser[g_shadowConn].cSock;
    int sentBytes = 0;
    int socketError = 0;
    BOOL result = shadow->SendMessageARaw(
        g_shadowReleasedBytes,
        &sentBytes,
        &socketError);
    if (!result ||
        (socketError != 0 && socketError != WSAEWOULDBLOCK) ||
        sentBytes < 0 ||
        sentBytes > g_shadowReleasedBytes)
    {
        CompareFault("shadow raw send failed while draining released bytes");
        return FALSE;
    }
    if (sentBytes == 0 && socketError == 0)
    {
        CompareFault("shadow raw send made no progress without WSAEWOULDBLOCK");
        return FALSE;
    }

    g_shadowReleasedBytes -= sentBytes;
    if (shadow->nSentPosition > 0)
        shadow->RefreshSendBuffer();
    if (!NormalizeShadowSendBuffer())
        return FALSE;
    return TRUE;
}

BOOL CompareBeforeAddMessage(CPSock* socket, char*, int)
{
    if (g_state != CompareActive)
        return TRUE;
    if (socket == &pUser[g_shadowConn].cSock)
    {
        CompareFault("server attempted a direct shadow output before encryption");
        return FALSE;
    }
    return TRUE;
}

BOOL CompareAfterAddMessage(CPSock* socket, int encryptedOffset, int size)
{
    if (g_state != CompareActive || socket != &pUser[g_masterConn].cSock)
        return TRUE;

    CPSock* shadow = &pUser[g_shadowConn].cSock;
    int masterPending = socket->nSendPosition - socket->nSentPosition;
    if (shadow->Sock == 0 ||
        encryptedOffset < 0 ||
        size < static_cast<int>(sizeof(HEADER)) ||
        encryptedOffset != socket->nSendPosition ||
        masterPending != g_shadowAwaitingMasterBytes ||
        !NormalizeShadowSendBuffer() ||
        shadow->nSendPosition + size >= SEND_BUFFER_SIZE)
    {
        if (g_state == CompareActive)
            CompareFault("cannot append encrypted master output to the shadow buffer");
        return FALSE;
    }

    memcpy(
        shadow->pSendBuffer + shadow->nSendPosition,
        socket->pSendBuffer + encryptedOffset,
        size);
    shadow->nSendPosition += size;
    g_shadowAwaitingMasterBytes += size;
    return TRUE;
}

BOOL CompareSendMessage(CPSock* socket)
{
    if (g_state != CompareActive)
        return socket->SendMessageARaw(0, NULL, NULL);
    if (socket == &pUser[g_shadowConn].cSock)
    {
        // Periodic/global flush loops may retry only the prefix that a real
        // master send() call has already transmitted.
        return SendReleasedShadowBytes();
    }
    if (socket != &pUser[g_masterConn].cSock)
        return socket->SendMessageARaw(0, NULL, NULL);

    CPSock* shadow = &pUser[g_shadowConn].cSock;
    if (shadow->Sock == 0)
    {
        CompareFault("cannot mirror master SendMessageA to a closed shadow socket");
        return FALSE;
    }

    int masterPending = socket->nSendPosition - socket->nSentPosition;
    if (masterPending < 0 ||
        masterPending != g_shadowAwaitingMasterBytes ||
        !NormalizeShadowSendBuffer())
    {
        if (g_state == CompareActive)
            CompareFault("master/shadow send-buffer accounting diverged");
        return FALSE;
    }

    int masterSentBytes = 0;
    int masterSocketError = 0;
    BOOL masterResult = socket->SendMessageARaw(
        0,
        &masterSentBytes,
        &masterSocketError);
    if (!masterResult ||
        (masterSocketError != 0 &&
            masterSocketError != WSAEWOULDBLOCK) ||
        masterSentBytes < 0 ||
        masterSentBytes > g_shadowAwaitingMasterBytes)
    {
        CompareFault("master raw send failed");
        return FALSE;
    }
    if (masterSentBytes == 0 &&
        masterSocketError == 0 &&
        masterPending != 0)
    {
        CompareFault("master raw send made no progress without WSAEWOULDBLOCK");
        return FALSE;
    }

    g_shadowAwaitingMasterBytes -= masterSentBytes;
    g_shadowReleasedBytes += masterSentBytes;
    return SendReleasedShadowBytes();
}

bool FlushPrePairOutput(CPSock* socket, const char* roleName)
{
    int pending = socket->nSendPosition - socket->nSentPosition;
    if (pending < 0)
    {
        CompareFault("pre-pair send-buffer accounting is invalid");
        return false;
    }
    if (pending == 0)
        return true;

    int sentBytes = 0;
    int socketError = 0;
    BOOL result = socket->SendMessageARaw(0, &sentBytes, &socketError);
    if (!result ||
        (socketError != 0 && socketError != WSAEWOULDBLOCK) ||
        sentBytes < 0 ||
        sentBytes > pending)
    {
        char detail[160] = { 0 };
        sprintf_s(
            detail,
            sizeof(detail),
            "pre-pair %s raw send failed",
            roleName);
        CompareFault(detail);
        return false;
    }
    if (sentBytes == 0 && socketError == 0)
    {
        CompareFault(
            "pre-pair raw send made no progress without WSAEWOULDBLOCK");
        return false;
    }
    return socket->nSendPosition - socket->nSentPosition == 0;
}

void ActivatePair()
{
    size_t firstDifference = 0;
    if (g_masterCharacter.empty() || g_shadowCharacter.empty() ||
        g_masterRanking.empty() || g_shadowRanking.empty())
    {
        CompareFault("activation attempted before both character/ranking pairs arrived");
        return;
    }
    if (g_masterSlot < 0 || g_masterSlot != g_shadowSlot)
    {
        CompareFault("character slots differ");
        return;
    }
    if (!EquivalentCharacterPackets(g_masterCharacter, g_shadowCharacter, &firstDifference))
    {
        char detail[128] = { 0 };
        sprintf_s(detail, sizeof(detail), "character DB snapshots differ at byte %u",
            static_cast<unsigned int>(firstDifference));
        CompareFault(detail);
        return;
    }
    if (!EquivalentRankingPackets(g_masterRanking, g_shadowRanking, &firstDifference))
    {
        char detail[128] = { 0 };
        sprintf_s(detail, sizeof(detail), "ranking DB snapshots differ at byte %u",
            static_cast<unsigned int>(firstDifference));
        CompareFault(detail);
        return;
    }
    if (!ValidConnection(g_masterConn) || !ValidConnection(g_shadowConn) ||
        pUser[g_masterConn].Mode != USER_CHARWAIT ||
        pUser[g_shadowConn].Mode != USER_CHARWAIT)
    {
        CompareFault("character DB responses arrived in an invalid user mode");
        return;
    }

    bool masterOutputReady = FlushPrePairOutput(
        &pUser[g_masterConn].cSock,
        "master");
    bool shadowOutputReady = FlushPrePairOutput(
        &pUser[g_shadowConn].cSock,
        "shadow");
    if (g_state == CompareFaulted ||
        !masterOutputReady ||
        !shadowOutputReady)
        return;

    // The shadow DB record was loaded and validated, but it must never become
    // a simulated mob or own a pMobGrid cell.
    pMob[g_shadowConn].Mode = MOB_EMPTY;
    g_masterInput.clear();
    g_shadowInput.clear();
    g_shadowReleasedBytes = 0;
    g_shadowAwaitingMasterBytes = 0;
    g_state = CompareActive;
    g_activatingPair = true;
    CPSock_SetCompareHooks(
        CompareBeforeAddMessage,
        CompareAfterAddMessage,
        CompareSendMessage,
        CompareChooseKeyword);
    char pairedDetail[192] = { 0 };
    sprintf_s(
        pairedDetail,
        sizeof(pairedDetail),
        "DB character/ranking snapshots equal; clientSeed=0x%08X "
        "dbSeed=0x%08X clientCounter=%u dbCounter=%u",
        g_shadowKeywordSeed,
        g_shadowKeywordSeed ^ 0x44425352u,
        g_shadowClientKeywordCounter,
        g_shadowDbKeywordCounter);
    CompareLog(
        "paired",
        pairedDetail);

    std::vector<unsigned char> masterResponse = g_masterCharacter;
    std::vector<unsigned char> masterRanking = g_masterRanking;
    g_masterCharacter.clear();
    g_shadowCharacter.clear();
    g_masterRanking.clear();
    g_shadowRanking.clear();
    g_reenteringDb = true;
    ProcessDBMessage(reinterpret_cast<char*>(&masterResponse[0]));
    if (g_state == CompareActive)
        ProcessDBMessage(reinterpret_cast<char*>(&masterRanking[0]));
    g_reenteringDb = false;
    g_activatingPair = false;

    if (g_state != CompareActive)
        return;
    if (pUser[g_masterConn].Mode != USER_PLAY ||
        pUser[g_shadowConn].Mode == USER_PLAY ||
        pMob[g_shadowConn].Mode != MOB_EMPTY)
    {
        CompareFault("post-activation USER_PLAY invariant failed");
        return;
    }

    int x = pMob[g_masterConn].TargetX;
    int y = pMob[g_masterConn].TargetY;
    if (x < 0 || x >= MAX_GRIDX || y < 0 || y >= MAX_GRIDY ||
        pMobGrid[y][x] != g_masterConn)
    {
        CompareFault("master does not exclusively own its pMobGrid cell");
        return;
    }
}

void DrainPairedInput()
{
    while (g_state == CompareActive &&
        !g_masterInput.empty() &&
        !g_shadowInput.empty())
    {
        PendingPacket master = g_masterInput.front();
        PendingPacket shadow = g_shadowInput.front();
        g_masterInput.pop_front();
        g_shadowInput.pop_front();

        size_t firstDifference = 0;
        if (!EquivalentClientPackets(master.bytes, shadow.bytes, &firstDifference))
        {
            char detail[512] = { 0 };
            FormatClientPacketMismatch(
                master.bytes,
                shadow.bytes,
                firstDifference,
                detail,
                sizeof(detail));
            CompareFault(detail);
            return;
        }

        g_reenteringClient = true;
        ProcessClientMessage(
            g_masterConn,
            reinterpret_cast<char*>(&master.bytes[0]),
            FALSE);
        g_reenteringClient = false;
    }
}

void QueueInput(CompareRole role, char* message)
{
    MSG_STANDARD* header = reinterpret_cast<MSG_STANDARD*>(message);
    if (header->Size < static_cast<int>(sizeof(MSG_STANDARD)) ||
        header->Size > MAX_MESSAGE_SIZE)
    {
        CompareFault("paired client packet has an invalid size");
        return;
    }

    PendingPacket pending;
    pending.bytes.assign(
        reinterpret_cast<unsigned char*>(message),
        reinterpret_cast<unsigned char*>(message) + header->Size);
    pending.receivedAt = GetTickCount();

    std::deque<PendingPacket>& queue =
        role == CompareMaster ? g_masterInput : g_shadowInput;
    if (queue.size() >= 128)
    {
        CompareFault("paired input queue exceeded 128 packets");
        return;
    }
    queue.push_back(pending);
    DrainPairedInput();
}
}

OpenWydCompareServerDbKeywordScope::OpenWydCompareServerDbKeywordScope(
    int conn,
    char* message,
    int size)
    : active_(false),
      valid_(false)
{
    EnsureInitialized();
    if (g_state == CompareDisabled)
    {
        valid_ = true;
        return;
    }
    if (g_state == CompareFaulted)
        return;
    if (g_dbKeywordScopeDepth != 0)
    {
        CompareFault("nested DB keyword scope is not allowed");
        return;
    }
    if (!ValidConnection(conn) ||
        message == NULL ||
        size < static_cast<int>(sizeof(MSG_STANDARD)))
    {
        CompareFault("DB keyword scope received an invalid packet");
        return;
    }

    MSG_STANDARD* header = reinterpret_cast<MSG_STANDARD*>(message);
    bool characterForward =
        header->Type == _MSG_DBCharacterLogin;
    int expectedHeaderSize = characterForward
        ? kClientCharacterLoginWireSize
        : size;
    if ((characterForward &&
            size != kServerCharacterLoginPacketSize) ||
        header->ID != conn ||
        header->Size != expectedHeaderSize)
    {
        char detail[224] = { 0 };
        sprintf_s(
            detail,
            sizeof(detail),
            "DB keyword scope packet mismatch type=0x%04X "
            "actualID=%d expectedID=%d actualHeaderSize=%d "
            "expectedHeaderSize=%d forwardSize=%d expectedForwardSize=%d",
            static_cast<unsigned short>(header->Type),
            header->ID,
            conn,
            header->Size,
            expectedHeaderSize,
            size,
            characterForward
                ? kServerCharacterLoginPacketSize
                : size);
        CompareFault(detail);
        return;
    }

    CompareRole role = CompareNotPaired;
    if (header->Type == _MSG_DBAccountLogin &&
        size == static_cast<int>(sizeof(MSG_AccountLogin)))
    {
        MSG_AccountLogin* login =
            reinterpret_cast<MSG_AccountLogin*>(message);
        if (memchr(
                login->AccountName,
                0,
                sizeof(login->AccountName)) == NULL ||
            memchr(
                pUser[conn].AccountName,
                0,
                sizeof(pUser[conn].AccountName)) == NULL ||
            _stricmp(
                login->AccountName,
                pUser[conn].AccountName) != 0)
        {
            CompareFault(
                "DB account-login keyword scope could not classify the normalized account");
            return;
        }
        CompareRole packetRole = RoleForAccount(login->AccountName);
        CompareRole userRole = RoleForAccount(pUser[conn].AccountName);
        if (packetRole != userRole)
        {
            CompareFault(
                "DB account-login keyword scope classified conflicting roles");
            return;
        }
        // This classification selects only a transport PRNG. It deliberately
        // does not bind the connection before official authentication.
        role = packetRole;
    }
    else if (header->Type == _MSG_DBCharacterLogin &&
        size == static_cast<int>(sizeof(MSG_CharacterLogin)))
    {
        role = RoleForConnection(conn);
        if (role == CompareNotPaired ||
            pUser[conn].Mode != USER_CHARWAIT)
        {
            CompareFault(
                "DB character-login keyword scope lacks an authenticated role");
            return;
        }
    }
    else
    {
        CompareFault("DB keyword scope received an unexpected packet type");
        return;
    }

    g_dbKeywordScopeDepth = 1;
    g_dbKeywordScopeRole = static_cast<int>(role);
    g_dbKeywordScopeConsumed = 0;
    active_ = true;
    valid_ = true;
}

OpenWydCompareServerDbKeywordScope::~OpenWydCompareServerDbKeywordScope()
{
    if (!active_)
        return;

    int consumed = g_dbKeywordScopeConsumed;
    g_dbKeywordScopeDepth = 0;
    g_dbKeywordScopeRole = CompareNotPaired;
    g_dbKeywordScopeConsumed = 0;
    active_ = false;
    if (g_state != CompareDisabled &&
        g_state != CompareFaulted &&
        consumed != 1)
    {
        CompareFault(
            "DB keyword scope did not wrap exactly one AddMessage call");
    }
}

bool OpenWydCompareServerDbKeywordScope::IsValid() const
{
    return valid_;
}

bool OpenWydCompareServerBeforeClientMessage(int conn, char* message, BOOL isServer)
{
    EnsureInitialized();
    if (g_state == CompareDisabled)
        return false;
    if (g_state == CompareFaulted)
    {
        if (!g_closingPair && ValidConnection(conn) && pUser[conn].cSock.Sock != 0)
            CloseUser(conn);
        return true;
    }
    if (g_state == CompareClosing)
        return true;
    if (g_reenteringClient)
        return false;
    if (!ValidConnection(conn) || message == NULL)
        return false;

    MSG_STANDARD* header = reinterpret_cast<MSG_STANDARD*>(message);
    if (header->Type == _MSG_AccountLogin)
    {
        if (header->Size != sizeof(MSG_AccountLogin))
        {
            CompareFault("account login packet size is invalid");
            return true;
        }
        MSG_AccountLogin* login = reinterpret_cast<MSG_AccountLogin*>(message);
        if (memchr(login->AccountName, 0, sizeof(login->AccountName)) == NULL)
        {
            CompareFault("account login name is not NUL terminated");
            return true;
        }
        // The request payload is not trusted for role binding. The connection
        // is remembered only after the official DBSrv success path has put it
        // in USER_SELCHAR.
        return false;
    }

    CompareRole role = RoleForConnection(conn);
    if (role == CompareNotPaired)
        return false;
    RememberConnection(role, conn);
    if (g_state == CompareFaulted)
        return true;

    if (g_state != CompareActive)
    {
        if (header->Type == _MSG_CharacterLogin)
        {
            if (header->Size != kClientCharacterLoginWireSize)
            {
                char detail[160] = { 0 };
                sprintf_s(
                    detail,
                    sizeof(detail),
                    "character login packet size is invalid "
                    "actual=%d expected=%d serverForward=%d",
                    header->Size,
                    kClientCharacterLoginWireSize,
                    kServerCharacterLoginPacketSize);
                CompareFault(detail);
                return true;
            }
            int slot = reinterpret_cast<MSG_CharacterLogin*>(message)->Slot;
            if (slot < 0 || slot >= MOB_PER_ACCOUNT ||
                pUser[conn].Mode != USER_SELCHAR)
            {
                CompareFault("character selection failed slot/mode validation");
                return true;
            }
            int& recordedSlot =
                role == CompareMaster ? g_masterSlot : g_shadowSlot;
            if (recordedSlot != -1)
            {
                CompareFault("duplicate character selection before pairing");
                return true;
            }
            recordedSlot = slot;
            if (g_waitStartedAt == 0)
                g_waitStartedAt = GetTickCount();
            g_state = CompareWaitingForCharacters;
            if (g_masterSlot != -1 && g_shadowSlot != -1 &&
                g_masterSlot != g_shadowSlot)
            {
                CompareFault("configured clients selected different slots");
                return true;
            }
        }
        return false;
    }

    pUser[conn].LastReceiveTime = SecCounter;
    if (isServer)
    {
        if (role == CompareShadow)
        {
            CompareFault("server attempted to execute an internal packet on shadow");
            return true;
        }
        return false;
    }

    if (header->Type == _MSG_Ping)
        return true;

    QueueInput(role, message);
    return true;
}

bool OpenWydCompareServerBeforeAccountLoginResponse(
    int conn,
    const char* confirmedAccount)
{
    EnsureInitialized();
    if (g_state == CompareDisabled)
        return true;
    if (g_state == CompareFaulted)
        return false;
    if (!ValidConnection(conn) ||
        pUser[conn].cSock.Sock == 0 ||
        confirmedAccount == NULL ||
        memchr(confirmedAccount, 0, ACCOUNTNAME_LENGTH) == NULL ||
        memchr(
            pUser[conn].AccountName,
            0,
            sizeof(pUser[conn].AccountName)) == NULL ||
        _stricmp(confirmedAccount, pUser[conn].AccountName) != 0 ||
        (g_state != CompareArmed &&
            g_state != CompareWaitingForCharacters))
    {
        CompareFault(
            "official pre-response account-login invariant failed");
        return false;
    }

    CompareRole role = RoleForAccount(confirmedAccount);
    if (role == CompareNotPaired)
    {
        CompareFault("an authenticated account outside the configured pair logged in");
        return false;
    }
    RememberConnection(role, conn);
    if (g_state == CompareFaulted)
        return false;

    CompareLog(
        role == CompareMaster ? "master-prebound" : "shadow-prebound",
        "role bound after DBSrv success and before official login response");
    return true;
}

bool OpenWydCompareServerAfterAccountLogin(int conn)
{
    EnsureInitialized();
    if (g_state == CompareDisabled)
        return true;
    if (g_state == CompareFaulted)
        return false;
    if (!ValidConnection(conn) ||
        pUser[conn].cSock.Sock == 0 ||
        pUser[conn].Mode != USER_SELCHAR ||
        memchr(
            pUser[conn].AccountName,
            0,
            sizeof(pUser[conn].AccountName)) == NULL)
    {
        CompareFault("official account-login success invariant failed");
        return false;
    }

    CompareRole configuredRole = RoleForAccount(pUser[conn].AccountName);
    CompareRole boundRole = RoleForConnection(conn);
    if (configuredRole == CompareNotPaired || boundRole != configuredRole)
    {
        CompareFault(
            "post-response account role does not match authenticated pre-bind");
        return false;
    }

    CompareLog(
        configuredRole == CompareMaster
            ? "master-authenticated"
            : "shadow-authenticated",
        "USER_SELCHAR confirmed after official account-login response");
    return true;
}

bool OpenWydCompareServerBeforeDbMessage(char* message)
{
    EnsureInitialized();
    if (g_state == CompareDisabled || g_reenteringDb || message == NULL)
        return false;
    if (g_state == CompareFaulted)
        return true;

    MSG_STANDARD* header = reinterpret_cast<MSG_STANDARD*>(message);
    bool isCharacter = header->Type == _MSG_DBCNFCharacterLogin;
    bool isRanking = header->Type == _MSG_GrindRankingData;
    if (!isCharacter && !isRanking)
        return false;
    if (!ValidConnection(header->ID))
        return false;

    CompareRole role = RoleForConnection(header->ID);
    if (role == CompareNotPaired)
        return false;
    if (g_state == CompareActive && isRanking && role == CompareMaster)
        return false;
    if (g_state != CompareWaitingForCharacters)
    {
        CompareFault("unexpected configured-account character/ranking DB response");
        return true;
    }

    int expectedSize = isCharacter
        ? static_cast<int>(sizeof(MSG_CNFCharacterLogin))
        : static_cast<int>(sizeof(MSG_SendExpRanking));
    if (header->Size != expectedSize)
    {
        CompareFault("configured-account character/ranking DB response has invalid size");
        return true;
    }

    std::vector<unsigned char>& character =
        role == CompareMaster ? g_masterCharacter : g_shadowCharacter;
    std::vector<unsigned char>& ranking =
        role == CompareMaster ? g_masterRanking : g_shadowRanking;
    if (isRanking && character.empty())
    {
        CompareFault("ranking DB response arrived before its character response");
        return true;
    }
    std::vector<unsigned char>& destination = isCharacter ? character : ranking;
    if (!destination.empty())
    {
        CompareFault("duplicate character/ranking DB response");
        return true;
    }
    destination.assign(
        reinterpret_cast<unsigned char*>(message),
        reinterpret_cast<unsigned char*>(message) + header->Size);

    if (!g_masterCharacter.empty() && !g_shadowCharacter.empty() &&
        !g_masterRanking.empty() && !g_shadowRanking.empty())
        ActivatePair();
    return true;
}

void OpenWydCompareServerTick()
{
    EnsureInitialized();
    if (g_state == CompareDisabled || g_state == CompareFaulted)
        return;
    if (g_state == CompareClosing)
    {
        FinalizePairCleanup();
        return;
    }

    if (g_state == CompareWaitingForCharacters &&
        IsElapsed(g_waitStartedAt, g_pairTimeoutMs))
    {
        CompareFault(
            "timed out waiting for paired character/ranking DB responses");
        return;
    }
    if (g_state == CompareWaitingForCharacters &&
        !g_masterCharacter.empty() &&
        !g_shadowCharacter.empty() &&
        !g_masterRanking.empty() &&
        !g_shadowRanking.empty())
    {
        ActivatePair();
    }
    if (g_state != CompareActive || g_activatingPair)
        return;

    if (pUser[g_masterConn].Mode != USER_PLAY ||
        pUser[g_shadowConn].Mode == USER_PLAY ||
        pMob[g_shadowConn].Mode != MOB_EMPTY)
    {
        CompareFault("runtime USER_PLAY invariant failed");
        return;
    }

    int x = pMob[g_masterConn].TargetX;
    int y = pMob[g_masterConn].TargetY;
    if (x < 0 || x >= MAX_GRIDX || y < 0 || y >= MAX_GRIDY ||
        pMobGrid[y][x] != g_masterConn)
    {
        CompareFault("runtime master pMobGrid ownership invariant failed");
        return;
    }

    int masterPending =
        pUser[g_masterConn].cSock.nSendPosition -
        pUser[g_masterConn].cSock.nSentPosition;
    if (masterPending != g_shadowAwaitingMasterBytes ||
        !NormalizeShadowSendBuffer())
    {
        if (g_state == CompareActive)
            CompareFault("runtime paired send-buffer accounting diverged");
        return;
    }
    if (g_shadowReleasedBytes > 0 && !SendReleasedShadowBytes())
        return;

    if ((!g_masterInput.empty() &&
        IsElapsed(g_masterInput.front().receivedAt, g_pairTimeoutMs)) ||
        (!g_shadowInput.empty() &&
        IsElapsed(g_shadowInput.front().receivedAt, g_pairTimeoutMs)))
    {
        CompareFault("timed out waiting for matching paired input");
    }
}

void OpenWydCompareServerBeforeCloseUser(int conn)
{
    EnsureInitialized();
    if (g_closingPair || g_state == CompareDisabled ||
        g_state == CompareFaulted ||
        (conn != g_masterConn && conn != g_shadowConn))
    {
        return;
    }
    if (g_state == CompareClosing || g_cleanupPending)
    {
        if (g_state == CompareClosing &&
            g_cleanupPending &&
            conn == g_masterConn &&
            pUser[conn].cSock.Sock == 0 &&
            pUser[conn].Mode == USER_ACCEPT)
        {
            // The official DBSrv logout confirmation changes the active
            // master to USER_ACCEPT and calls CloseUser a second time. Let
            // that call finish the original lifecycle before rearming.
            return;
        }
        CompareFault("pair cleanup was entered more than once");
        return;
    }

    int peer = conn == g_masterConn ? g_shadowConn : g_masterConn;
    bool peerWillClose =
        ValidConnection(peer) && pUser[peer].cSock.Sock != 0;
    bool shadowWillClose =
        conn == g_shadowConn ||
        (peer == g_shadowConn && peerWillClose);
    int shadowMode = ValidConnection(g_shadowConn)
        ? pUser[g_shadowConn].Mode
        : USER_EMPTY;
    g_cleanupExpectedShadowNoNeedSave =
        shadowWillClose &&
        shadowMode != USER_EMPTY &&
        shadowMode != USER_ACCEPT &&
        shadowMode != USER_PLAY &&
        shadowMode != USER_SAVING4QUIT;
    g_shadowCleanupNoNeedSaveCounter = 0;
    g_cleanupPending = true;
    g_cleanupStartedAt = GetTickCount();
    g_state = CompareClosing;

    char detail[192] = { 0 };
    sprintf_s(
        detail,
        sizeof(detail),
        "closing peer; clientSeed=0x%08X dbSeed=0x%08X "
        "clientCounter=%u dbCounter=%u expectShadowNoNeedSave=%d",
        g_shadowKeywordSeed,
        g_shadowKeywordSeed ^ 0x44425352u,
        g_shadowClientKeywordCounter,
        g_shadowDbKeywordCounter,
        g_cleanupExpectedShadowNoNeedSave ? 1 : 0);
    CompareLog("pair-closing", detail);

    g_closingPair = true;
    if (peerWillClose)
        CloseUser(peer);
    g_closingPair = false;
}

#endif
