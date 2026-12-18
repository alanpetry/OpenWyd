#pragma once

#if defined(OPENWYD_COMPARE) && defined(_DEBUG)

#include <Windows.h>

// Restricts the deterministic DB transport keyword override to one
// DBServerSocket::SendOneMessage call. It does not authenticate or bind a
// compare role.
class OpenWydCompareServerDbKeywordScope
{
public:
    OpenWydCompareServerDbKeywordScope(
        int conn,
        char* message,
        int size);
    ~OpenWydCompareServerDbKeywordScope();

    bool IsValid() const;

private:
    bool active_;
    bool valid_;
};

// Returns true when the compare layer consumed the packet.
bool OpenWydCompareServerBeforeClientMessage(int conn, char* message, BOOL isServer);
bool OpenWydCompareServerBeforeDbMessage(char* message);
bool OpenWydCompareServerBeforeAccountLoginResponse(
    int conn,
    const char* confirmedAccount);
bool OpenWydCompareServerAfterAccountLogin(int conn);

// Called by the main window timer and by CloseUser respectively.
void OpenWydCompareServerTick();
void OpenWydCompareServerBeforeCloseUser(int conn);

#endif
