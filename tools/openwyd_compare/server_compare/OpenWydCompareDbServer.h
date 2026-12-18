#pragma once

#if defined(OPENWYD_COMPARE) && defined(_DEBUG)

void OpenWydCompareDbServerEnsureInitialized();

// Marks one synchronous CFileDB::ProcessMessage transaction. Account requests
// are classified from their payload. Character requests are classified only
// through CFileDB's live, officially authenticated account table.
class OpenWydCompareDbServerRequestScope
{
public:
    OpenWydCompareDbServerRequestScope(
        int serverConn,
        char* message);
    ~OpenWydCompareDbServerRequestScope();

    bool IsValid() const;

private:
    bool active_;
    bool valid_;
};

#endif
