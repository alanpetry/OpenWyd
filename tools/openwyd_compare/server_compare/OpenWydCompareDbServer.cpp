#if defined(OPENWYD_COMPARE) && defined(_DEBUG)

#include "OpenWydCompareDbServer.h"

#include <cstdio>
#include <cstring>
#include <string>

#include "..\Basedef.h"
#include "..\CPSock.h"
#include "CUser.h"
#include "Server.h"

namespace
{
enum DbCompareRole
{
    DbCompareNotPaired,
    DbCompareMaster,
    DbCompareShadow
};

enum EnvironmentReadResult
{
    EnvironmentMissing,
    EnvironmentPresent,
    EnvironmentTooLong,
    EnvironmentReadError
};

bool g_initialized = false;
bool g_enabled = false;
HANDLE g_compareLog = INVALID_HANDLE_VALUE;
std::string g_masterAccount;
std::string g_shadowAccount;
unsigned int g_keywordSeed = 0x0B150A12u;
unsigned int g_keywordState = 0x0B150A12u;
unsigned int g_masterTransportKeywordCounter = 0;
unsigned int g_shadowTransportKeywordCounter = 0;

__declspec(thread) int g_requestDepth = 0;
__declspec(thread) int g_requestServerConn = -1;
__declspec(thread) int g_requestPlayerId = -1;
__declspec(thread) int g_requestType = 0;
__declspec(thread) int g_requestRole = DbCompareNotPaired;
__declspec(thread) int g_requestOutputCount = 0;
__declspec(thread) int g_requestAuthenticated = 0;

void FailLog(const char* operation, DWORD error)
{
    char line[512] = { 0 };
    sprintf_s(
        line,
        sizeof(line),
        "OPENWYD_COMPARE_DB fatal logging failure operation=%s error=%lu\r\n",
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
        "OPENWYD_COMPARE_DB_LOG",
        path,
        static_cast<DWORD>(sizeof(path)));
    if (length == 0)
        strcpy_s(path, sizeof(path), "Log\\openwyd-compare-db.log");
    else if (length >= sizeof(path))
        FailLog("OPENWYD_COMPARE_DB_LOG-too-long", ERROR_BUFFER_OVERFLOW);

    g_compareLog = CreateFileA(
        path,
        FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH,
        NULL);
    if (g_compareLog == INVALID_HANDLE_VALUE)
        FailLog("CreateFileA", GetLastError());
}

void CompareLog(const char* eventName, const char* detail)
{
    char line[768] = { 0 };
    SYSTEMTIME now;
    GetSystemTime(&now);
    sprintf_s(
        line,
        sizeof(line),
        "OPENWYD_COMPARE_DB utc=%04u-%02u-%02uT%02u:%02u:%02u.%03uZ "
        "pid=%lu event=%s requestRole=%d player=%d "
        "masterKeywords=%u shadowKeywords=%u detail=%s\r\n",
        now.wYear,
        now.wMonth,
        now.wDay,
        now.wHour,
        now.wMinute,
        now.wSecond,
        now.wMilliseconds,
        static_cast<unsigned long>(GetCurrentProcessId()),
        eventName,
        g_requestRole,
        g_requestPlayerId,
        g_masterTransportKeywordCounter,
        g_shadowTransportKeywordCounter,
        detail != NULL ? detail : "");
    DWORD written = 0;
    DWORD size = static_cast<DWORD>(strlen(line));
    if (g_compareLog == INVALID_HANDLE_VALUE ||
        !WriteFile(g_compareLog, line, size, &written, NULL) ||
        written != size ||
        !FlushFileBuffers(g_compareLog))
    {
        FailLog("WriteFile/FlushFileBuffers", GetLastError());
    }
    Log(line, "-compare-db", 0);
}

void CompareFault(const char* reason)
{
    if (g_enabled)
        CompareLog("fault", reason);
    CPSock_SetCompareHooks(NULL, NULL, NULL, NULL);
    ExitProcess(ERROR_INVALID_DATA);
}

EnvironmentReadResult ReadEnvironment(
    const char* name,
    std::string* value)
{
    value->clear();
    char buffer[256] = { 0 };
    SetLastError(ERROR_SUCCESS);
    DWORD size = GetEnvironmentVariableA(name, buffer, sizeof(buffer));
    if (size == 0)
    {
        DWORD error = GetLastError();
        if (error == ERROR_ENVVAR_NOT_FOUND)
            return EnvironmentMissing;
        if (error == ERROR_SUCCESS)
            return EnvironmentPresent;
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
            result[i] = static_cast<char>(
                result[i] - ('a' - 'A'));
    }
    return result;
}

DbCompareRole RoleForAccount(const char* account)
{
    if (account == NULL || account[0] == 0)
        return DbCompareNotPaired;
    if (_stricmp(account, g_masterAccount.c_str()) == 0)
        return DbCompareMaster;
    if (_stricmp(account, g_shadowAccount.c_str()) == 0)
        return DbCompareShadow;
    return DbCompareNotPaired;
}

DbCompareRole RoleForOfficialAccountRoute(
    int serverConn,
    int playerId)
{
    int index = cFileDB.GetIndex(serverConn, playerId);
    if (index < 0 || index >= MAX_DBACCOUNT)
    {
        CompareFault("official DB account index is out of range");
        return DbCompareNotPaired;
    }
    STRUCT_ACCOUNTLIST* account = &cFileDB.pAccountList[index];
    if (account->Login != TRUE)
        return DbCompareNotPaired;
    if (memchr(
            account->File.Info.AccountName,
            0,
            sizeof(account->File.Info.AccountName)) == NULL)
    {
        CompareFault("official DB account route is not NUL terminated");
        return DbCompareNotPaired;
    }
    return RoleForAccount(account->File.Info.AccountName);
}

int ServerSocketIndex(CPSock* socket)
{
    if (socket == NULL)
        return -1;
    if (g_requestDepth == 1 &&
        g_requestServerConn >= 0 &&
        g_requestServerConn < MAX_SERVER &&
        socket == &pUser[g_requestServerConn].cSock)
    {
        return g_requestServerConn;
    }
    for (int index = 0; index < MAX_SERVER; ++index)
    {
        if (socket == &pUser[index].cSock)
            return index;
    }
    return -1;
}

void GenerateShadowKeyword(unsigned char* keyword)
{
    g_keywordState =
        g_keywordState * 1664525u + 1013904223u;
    ++g_shadowTransportKeywordCounter;
    *keyword = static_cast<unsigned char>(g_keywordState >> 24);
}

BOOL CompareChooseKeyword(
    CPSock* socket,
    char* message,
    int size,
    unsigned char* keyword,
    BOOL* useOverride)
{
    if (keyword == NULL || useOverride == NULL)
        CompareFault("DB keyword hook received invalid output pointers");
    *keyword = 0;
    *useOverride = FALSE;

    if (g_requestDepth == 0)
        return TRUE;
    int targetServer = ServerSocketIndex(socket);
    if (g_requestDepth != 1 ||
        socket == NULL ||
        message == NULL ||
        size < static_cast<int>(sizeof(MSG_STANDARD)))
    {
        CompareFault("DB response escaped a valid request scope");
        return FALSE;
    }

    ++g_requestOutputCount;
    DbCompareRole role =
        static_cast<DbCompareRole>(g_requestRole);
    MSG_STANDARD* header =
        reinterpret_cast<MSG_STANDARD*>(message);
    if (g_requestType == _MSG_DBAccountLogin &&
        targetServer == g_requestServerConn &&
        header->Type == _MSG_DBCNFAccountLogin)
    {
        if (size != static_cast<int>(sizeof(MSG_DBCNFAccountLogin)))
        {
            CompareFault("official DB account success response has invalid size");
            return FALSE;
        }
        MSG_DBCNFAccountLogin* response =
            reinterpret_cast<MSG_DBCNFAccountLogin*>(message);
        if (header->ID != g_requestPlayerId ||
            memchr(
                response->AccountName,
                0,
                sizeof(response->AccountName)) == NULL ||
            RoleForAccount(response->AccountName) != role)
        {
            CompareFault(
                "official DB account success response does not match its request");
            return FALSE;
        }
        if (RoleForOfficialAccountRoute(
                g_requestServerConn,
                g_requestPlayerId) != role)
        {
            CompareFault(
                "official DB account table does not own its success response");
            return FALSE;
        }
        g_requestAuthenticated = 1;
    }

    if (role == DbCompareMaster)
    {
        ++g_masterTransportKeywordCounter;
        return TRUE;
    }
    if (role == DbCompareShadow)
    {
        GenerateShadowKeyword(keyword);
        *useOverride = TRUE;
        char detail[160] = { 0 };
        sprintf_s(
            detail,
            sizeof(detail),
            "dbSeed=0x%08X requestType=0x%04X outputType=0x%04X "
            "outputIndex=%d keyword=%u",
            g_keywordSeed,
            static_cast<unsigned short>(g_requestType),
            static_cast<unsigned short>(header->Type),
            g_requestOutputCount,
            static_cast<unsigned int>(*keyword));
        CompareLog("shadow-keyword", detail);
    }
    return TRUE;
}
}

void OpenWydCompareDbServerEnsureInitialized()
{
    if (g_initialized)
        return;
    g_initialized = true;

    std::string enabled;
    EnvironmentReadResult enabledResult = ReadEnvironment(
        "OPENWYD_COMPARE_SHADOW",
        &enabled);
    if (enabledResult == EnvironmentMissing)
        return;

    OpenCompareLog();
    g_enabled = true;
    if (enabledResult != EnvironmentPresent || enabled != "1")
        CompareFault("OPENWYD_COMPARE_SHADOW must be exactly 1");

    std::string master;
    std::string shadow;
    EnvironmentReadResult masterResult = ReadEnvironment(
        "OPENWYD_COMPARE_MASTER_ACCOUNT",
        &master);
    EnvironmentReadResult shadowResult = ReadEnvironment(
        "OPENWYD_COMPARE_SHADOW_ACCOUNT",
        &shadow);
    if (masterResult != EnvironmentPresent ||
        shadowResult != EnvironmentPresent)
    {
        CompareFault("configured DB account environment is missing or invalid");
    }
    g_masterAccount = UpperAccount(master);
    g_shadowAccount = UpperAccount(shadow);
    if (g_masterAccount.empty() ||
        g_shadowAccount.empty() ||
        g_masterAccount.size() >= ACCOUNTNAME_LENGTH ||
        g_shadowAccount.size() >= ACCOUNTNAME_LENGTH ||
        g_masterAccount == g_shadowAccount)
    {
        CompareFault("configured DB account names are invalid");
    }

    std::string seed;
    EnvironmentReadResult seedResult = ReadEnvironment(
        "OPENWYD_COMPARE_SHADOW_KEYWORD_SEED",
        &seed);
    unsigned int baseSeed = 0x4F575944u;
    if (seedResult != EnvironmentMissing &&
        seedResult != EnvironmentPresent)
    {
        CompareFault("DB keyword seed environment is too long or unreadable");
    }
    if (seedResult == EnvironmentPresent && !seed.empty())
    {
        char* end = NULL;
        unsigned long parsed = strtoul(seed.c_str(), &end, 0);
        if (end == NULL || end == seed.c_str() || *end != 0)
            CompareFault("DB keyword seed must be a 32-bit integer");
        baseSeed = static_cast<unsigned int>(parsed);
    }
    // Must match the TMSrv DB transport domain exactly ("DBSR").
    g_keywordSeed = baseSeed ^ 0x44425352u;
    g_keywordState = g_keywordSeed;

    CPSock_SetCompareHooks(
        NULL,
        NULL,
        NULL,
        CompareChooseKeyword);
    char detail[128] = { 0 };
    sprintf_s(
        detail,
        sizeof(detail),
        "dbSeed=0x%08X masterKeywords=0 shadowKeywords=0",
        g_keywordSeed);
    CompareLog("armed", detail);
}

OpenWydCompareDbServerRequestScope::
OpenWydCompareDbServerRequestScope(
    int serverConn,
    char* message)
    : active_(false),
      valid_(false)
{
    OpenWydCompareDbServerEnsureInitialized();
    if (!g_enabled)
    {
        valid_ = true;
        return;
    }
    if (g_requestDepth != 0)
        CompareFault("nested CFileDB request scope is not allowed");
    if (serverConn < 0 ||
        serverConn >= MAX_SERVER ||
        message == NULL)
    {
        CompareFault("CFileDB request scope received invalid input");
    }

    MSG_STANDARD* header =
        reinterpret_cast<MSG_STANDARD*>(message);

    DbCompareRole role = DbCompareNotPaired;
    if (header->Type == _MSG_DBAccountLogin)
    {
        if (header->ID <= 0 || header->ID >= MAX_USER)
            CompareFault("DB account request has an invalid player ID");
        if (header->Size != sizeof(MSG_AccountLogin))
            CompareFault("DB account request has an invalid size");
        MSG_AccountLogin* login =
            reinterpret_cast<MSG_AccountLogin*>(message);
        if (memchr(
                login->AccountName,
                0,
                sizeof(login->AccountName)) == NULL)
        {
            CompareFault("DB account request is not NUL terminated");
        }
        role = RoleForAccount(login->AccountName);
    }
    else if (header->Type == _MSG_DBCharacterLogin)
    {
        if (header->ID <= 0 || header->ID >= MAX_USER)
            CompareFault("DB character request has an invalid player ID");
        if (header->Size != sizeof(MSG_CharacterLogin))
            CompareFault("DB character request has an invalid size");
        role = RoleForOfficialAccountRoute(serverConn, header->ID);
    }
    else if (header->Type == _MSG_DBNoNeedSave)
    {
        if (header->ID <= 0 || header->ID >= MAX_USER)
            CompareFault("DB no-need-save request has an invalid player ID");
        if (header->Size != sizeof(MSG_STANDARD))
            CompareFault("DB no-need-save request has an invalid size");
        role = RoleForOfficialAccountRoute(serverConn, header->ID);
    }

    if (role == DbCompareNotPaired)
    {
        valid_ = true;
        return;
    }

    g_requestDepth = 1;
    g_requestServerConn = serverConn;
    g_requestPlayerId = header->ID;
    g_requestType = header->Type;
    g_requestRole = role;
    g_requestOutputCount = 0;
    g_requestAuthenticated = 0;
    active_ = true;
    valid_ = true;
}

OpenWydCompareDbServerRequestScope::
~OpenWydCompareDbServerRequestScope()
{
    if (!active_)
        return;

    int requestType = g_requestType;
    int role = g_requestRole;
    int outputCount = g_requestOutputCount;
    int authenticated = g_requestAuthenticated;
    int minimumOutputs = requestType == _MSG_DBCharacterLogin
        ? 2
        : (requestType == _MSG_DBNoNeedSave ? 0 : 1);

    g_requestDepth = 0;
    g_requestServerConn = -1;
    g_requestPlayerId = -1;
    g_requestType = 0;
    g_requestRole = DbCompareNotPaired;
    g_requestOutputCount = 0;
    g_requestAuthenticated = 0;
    active_ = false;

    if (outputCount < minimumOutputs)
        CompareFault("configured DB request produced too few responses");

    char detail[160] = { 0 };
    sprintf_s(
        detail,
        sizeof(detail),
        "requestType=0x%04X role=%d outputs=%d authenticated=%d",
        static_cast<unsigned short>(requestType),
        role,
        outputCount,
        authenticated);
    CompareLog("request-complete", detail);
}

bool OpenWydCompareDbServerRequestScope::IsValid() const
{
    return valid_;
}

#endif
