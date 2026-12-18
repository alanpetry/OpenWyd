# Deterministic TMSrv/DBSrv shadow session

These overlays are copied into the text-only TMSrv and DBSrv working trees by
`tools/build_windows_servers_from_source.ps1`. They are compiled only with
`OPENWYD_COMPARE` and `_DEBUG`.

The feature is disabled when `OPENWYD_COMPARE_SHADOW` is absent. To arm it:

```text
OPENWYD_COMPARE_SHADOW=1
OPENWYD_COMPARE_MASTER_ACCOUNT=CMPNATIVE
OPENWYD_COMPARE_SHADOW_ACCOUNT=CMPWASM
OPENWYD_COMPARE_PAIR_TIMEOUT_MS=10000
OPENWYD_COMPARE_SHADOW_KEYWORD_SEED=0x4F575944
OPENWYD_COMPARE_LOG=Log\openwyd-compare.log
OPENWYD_COMPARE_DB_LOG=Log\openwyd-compare-db.log
```

The keyword seed is optional and defaults to the value shown above. Oversized
or malformed compare environment values fail closed; only a genuinely absent
`OPENWYD_COMPARE_SHADOW` disables the feature.

`OPENWYD_COMPARE_LOG` is optional and defaults to the path shown above,
relative to the TMSrv working directory. The file is opened in append mode,
each event is flushed to disk, and a logging failure terminates the debug
server. The launcher verifies a persisted `armed` event for the exact TMSrv
PID before reporting readiness. `OPENWYD_COMPARE_DB_LOG` has the same
requirements relative to the DBSrv working directory; readiness also requires
its exact-PID `armed` event.

Account packet size and termination are checked before normal dispatch, but a
connection is not assigned a master/shadow role from that untrusted request.
The official DBSrv success case pre-binds the authenticated role immediately
before encrypting its login response. The shadow response uses a separate,
deterministic keyword PRNG, so it does not advance the CRT `rand()` stream
shared by master transport and gameplay. The original master path still
consumes exactly one CRT value per packet. After the response, a second hook
requires the original code to have reached `USER_SELCHAR`. Seed, counter and
each pre-pair shadow keyword are written to the persistent compare log.

The two TMSrv requests that lead to those responses are isolated as well.
`_MSG_AccountLogin.cpp` and `_MSG_CharacterLogin.cpp` wrap exactly one
`DBServerSocket.SendOneMessage` in a debug-only RAII scope. The account request
may classify the normalized account solely to select its transport PRNG; it
does not authenticate or bind the connection. Character requests require the
role already established by the official account success. Independent
TMSrv-to-client and TMSrv-to-DBSrv streams and counters are logged, while every
master-domain call still uses the original CRT `rand()`.

DBSrv also wraps each synchronous `CFileDB::ProcessMessage` call. An account
request may select the master or shadow transport domain from its validated
account payload, but this never creates persistent authentication state.
Character requests derive their role exclusively from the live
`CFileDB::pAccountList` entry populated by the original successful login and
cleared by the original logout. The official account-success packet is
checked against that same live table before it is counted as authenticated.
Every packet emitted synchronously by a configured request—including account
failures, success broadcasts, change-server character/ranking output, normal
character output, and ranking output—stays inside one thread-local scope.
Master output continues to consume the original CRT `rand()` stream; shadow
output uses a DBSrv-specific deterministic PRNG and counter. Both counters and
each chosen shadow keyword are flushed to the DBSrv compare log.

Pair shutdown is also deterministic. TMSrv keeps the compare hooks and both
connection roles alive until the outer official `CloseUser` call has returned.
The shadow-only `_MSG_DBNoNeedSave` cleanup packet uses the separate TM-to-DB
PRNG, while the master's save/quit path continues to use the original CRT
stream. DBSrv classifies `_MSG_DBNoNeedSave` from the still-live official
account table before the original handler removes it; any synchronous output
from that shadow transaction, including an admin socket, uses the DBSrv shadow
PRNG. On the next server tick TMSrv verifies the cleanup count, clears pair
state only after the official master logout confirmation has driven both user
slots to `USER_EMPTY`, resets only the shadow PRNGs, and rearms the same
process for another master/shadow pair. A bounded cleanup timeout fails closed.

Both accounts then select a character through DBSrv. In this debug build,
DBSrv zero-initializes both official `MSG_CNFCharacterLogin` response structs
before assigning the fields used by the original source. TMSrv holds each
character response and its immediately trailing `_MSG_GrindRankingData`
packet. Character comparison normalizes only transport header fields
(keyword, checksum, connection ID and client tick) plus `MOB.MobName`;
every other byte must match. Fields that the original DBSrv left
uninitialized are deterministic zeroes and are not hidden by the comparator.
Ranking comparison normalizes the same transport fields, the paired
`PlayerRank.Name`, and non-semantic bytes after the first NUL in ranking
names. Empty ranking records are canonicalized; all populated numeric fields,
rank position, and above/under entries must match.

Only the master character response and the exact master trailing ranking
packet are processed, in that order. The shadow remains outside `USER_PLAY`
and never owns `pMobGrid`. It receives the exact encrypted bytes already
appended to the master's `CPSock` buffer. A direct shadow `AddMessage` is
rejected before encryption so it cannot consume `rand()`. The actual
`SendMessageA` boundary is also mirrored. The raw send primitive reports
actual progress and socket errors. Only the byte count actually transmitted
by the master is released to the shadow; partial sends and
`WSAEWOULDBLOCK` keep an accounted prefix for later retry. Newer mirrored
bytes remain blocked until corresponding master progress, so a periodic
shadow retry cannot overtake the master stream.

After activation, decrypted client packets are queued in arrival order. Bytes
2 and 3 (keyword and checksum) are ignored; every other byte must match before
the master packet is processed. Mismatch, timeout, queue overflow, direct
shadow output, or a broken world/grid invariant closes the pair and leaves the
compare layer faulted until TMSrv restarts. The master `pMobGrid` ownership
invariant is rechecked on every server timer, including after movement.
