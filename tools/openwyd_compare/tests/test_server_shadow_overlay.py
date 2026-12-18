import re
import unittest
from pathlib import Path


REPO = Path(__file__).resolve().parents[3]
OVERLAY = REPO / "tools" / "openwyd_compare" / "server_compare"
BUILD_SCRIPT = REPO / "tools" / "build_windows_servers_from_source.ps1"
RUN_SCRIPT = REPO / "tools" / "run_windows_servers.ps1"
CLIENT_BASEDEF = REPO / "Projects" / "TMProject" / "Basedef.h"
CLIENT_SELECT_CHAR = (
    REPO / "Projects" / "TMProject" / "TMSelectCharScene.cpp"
)
CLIENT_HUMAN = REPO / "Projects" / "TMProject" / "TMHuman.cpp"
CLIENT_FIELD = REPO / "Projects" / "TMProject" / "TMFieldScene.cpp"


class ServerShadowOverlayTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = (OVERLAY / "OpenWydCompareServer.cpp").read_text(
            encoding="utf-8"
        )
        cls.header = (OVERLAY / "OpenWydCompareServer.h").read_text(
            encoding="utf-8"
        )
        cls.db_source = (
            OVERLAY / "OpenWydCompareDbServer.cpp"
        ).read_text(encoding="utf-8")
        cls.db_header = (
            OVERLAY / "OpenWydCompareDbServer.h"
        ).read_text(encoding="utf-8")
        cls.build_script = BUILD_SCRIPT.read_text(encoding="utf-8-sig")
        cls.run_script = RUN_SCRIPT.read_text(encoding="utf-8-sig")
        cls.client_basedef = CLIENT_BASEDEF.read_text(
            encoding="utf-8-sig"
        )
        cls.client_select_char = CLIENT_SELECT_CHAR.read_text(
            encoding="utf-8-sig"
        )
        cls.client_human = CLIENT_HUMAN.read_bytes().decode("latin-1")
        cls.client_field = CLIENT_FIELD.read_bytes().decode("latin-1")

    def test_overlay_is_compile_and_runtime_gated(self):
        self.assertTrue(
            self.source.startswith(
                "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)"
            )
        )
        self.assertIn('"OPENWYD_COMPARE_SHADOW",', self.source)
        self.assertIn(
            '"OPENWYD_COMPARE_MASTER_ACCOUNT",', self.source
        )
        self.assertIn(
            '"OPENWYD_COMPARE_SHADOW_ACCOUNT",', self.source
        )
        self.assertIn(
            "if (enabledResult == EnvironmentMissing)", self.source
        )
        self.assertIn("EnvironmentTooLong", self.source)
        self.assertIn("g_state = CompareDisabled;", self.source)

    def test_only_master_enters_world_and_grid(self):
        self.assertIn("pMob[g_shadowConn].Mode = MOB_EMPTY;", self.source)
        self.assertIn("pUser[g_masterConn].Mode != USER_PLAY", self.source)
        self.assertIn("pUser[g_shadowConn].Mode == USER_PLAY", self.source)
        self.assertIn("pMobGrid[y][x] != g_masterConn", self.source)
        tick = re.search(
            r"void OpenWydCompareServerTick\(.*?\n\}\n\n"
            r"void OpenWydCompareServerBeforeCloseUser",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn(
            "runtime master pMobGrid ownership invariant failed", tick
        )
        self.assertNotIn("pMobGrid[y][x] = g_shadowConn", self.source)

    def test_mirror_copies_ciphertext_without_encrypting_again(self):
        match = re.search(
            r"BOOL CompareAfterAddMessage\(.*?\n\}\n\nBOOL CompareSendMessage",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(match)
        body = match.group(0)
        self.assertIn("memcpy(", body)
        self.assertIn("socket->pSendBuffer + encryptedOffset", body)
        self.assertIn("shadow->nSendPosition += size;", body)
        self.assertNotIn("rand(", body)
        self.assertNotIn(".AddMessage(", body)
        self.assertNotIn("->AddMessage(", body)

    def test_flush_is_mirrored_at_the_real_send_boundary_without_recursion(self):
        match = re.search(
            r"BOOL CompareSendMessage\(.*?\n\}\n\nbool FlushPrePairOutput",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(match)
        body = match.group(0)
        self.assertIn("masterSentBytes", body)
        self.assertIn("g_shadowAwaitingMasterBytes -= masterSentBytes", body)
        self.assertIn(
            "g_shadowReleasedBytes += masterSentBytes", body
        )
        self.assertNotIn("->SendMessageA()", body)
        self.assertIn("WSAEWOULDBLOCK", body)
        self.assertIn("SendReleasedShadowBytes()", body)
        self.assertIn("return g_compareSendMessage(this);", self.build_script)
        self.assertIn(
            "BOOL CPSock::SendMessageARaw(int maxBytes, "
            "int* bytesSent, int* socketError)",
            self.build_script,
        )
        self.assertIn("Left = maxBytes;", self.build_script)
        self.assertIn("*bytesSent = tSend;", self.build_script)
        self.assertIn("*socketError = err;", self.build_script)

    def test_direct_shadow_output_is_rejected_before_rand(self):
        self.assertIn(
            "server attempted a direct shadow output before encryption",
            self.source,
        )
        before_hook = self.build_script.index(
            "!g_compareBeforeAddMessage(this, pMsg, Size)"
        )
        rand_line = self.build_script.index("//srand(time(NULL));", before_hook)
        after_hook = self.build_script.index(
            "!g_compareAfterAddMessage(this, nSendPosition, Size)"
        )
        send_advance = self.build_script.index(
            "nSendPosition = nSendPosition + Size;", after_hook
        )
        self.assertLess(before_hook, rand_line)
        self.assertLess(after_hook, send_advance)

    def test_shadow_pre_pair_keyword_uses_a_separate_deterministic_prng(self):
        self.assertIn("CompareChooseKeyword(", self.source)
        keyword = re.search(
            r"void GenerateShadowKeyword\(.*?\n\}\n\n"
            r"BOOL CompareChooseKeyword\(.*?\n\}\n\n"
            r"bool NormalizeShadowSendBuffer",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("*state = *state * 1664525u", keyword)
        self.assertIn("g_shadowClientKeywordCounter", keyword)
        self.assertIn("g_shadowDbKeywordCounter", keyword)
        self.assertIn("socket == &DBServerSocket", keyword)
        self.assertIn("g_dbKeywordScopeConsumed", keyword)
        self.assertIn("shadow-keyword", keyword)
        self.assertNotIn("rand(", keyword)
        self.assertIn("if (!useCompareKeyword)", self.build_script)
        self.assertIn("iKeyWord = rand() % 256;", self.build_script)
        self.assertIn(
            "OPENWYD_COMPARE_SHADOW_KEYWORD_SEED", self.source
        )
        self.assertIn("CPSOCK_COMPARE_CHOOSE_KEYWORD", self.build_script)
        self.assertIn(
            "OpenWydCompareServerDbKeywordScope", self.header
        )
        scope = re.search(
            r"OpenWydCompareServerDbKeywordScope::"
            r"OpenWydCompareServerDbKeywordScope\(.*?\n\}\n\n"
            r"OpenWydCompareServerDbKeywordScope::~"
            r"OpenWydCompareServerDbKeywordScope\(.*?\n\}",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("_MSG_DBAccountLogin", scope)
        self.assertIn("_MSG_DBCharacterLogin", scope)
        self.assertIn("g_dbKeywordScopeDepth = 1", scope)
        self.assertIn("g_dbKeywordScopeDepth = 0", scope)
        self.assertNotIn("RememberConnection", scope)
        self.assertIn(
            'relativePath = "TMSrv\\_MSG_AccountLogin.cpp"',
            self.build_script,
        )
        self.assertIn(
            'relativePath = "TMSrv\\_MSG_CharacterLogin.cpp"',
            self.build_script,
        )
        self.assertIn(
            "scope exactly one TMSrv-to-DBSrv AddMessage",
            self.build_script,
        )

    def test_character_login_validates_wire36_then_forwards_legacy20(self):
        client_struct = re.search(
            r"struct MSG_CharacterLogin\s*\{.*?\n\};",
            self.client_basedef,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(client_struct)
        self.assertIn("char SecretCode[16];", client_struct.group(0))
        self.assertIn(
            "g_pSocketManager->SendOneMessage("
            "(char*)&stCharacterLogin, sizeof(stCharacterLogin));",
            self.client_select_char,
        )

        self.assertIn(
            "kClientCharacterLoginSecretCodeBytes = 16;",
            self.source,
        )
        self.assertIn(
            "kClientCharacterLoginWireSize =\n"
            "    kServerCharacterLoginPacketSize +\n"
            "    kClientCharacterLoginSecretCodeBytes;",
            self.source,
        )
        self.assertIn(
            "CompareServerCharacterLoginLayoutMustBeHeaderAndTwoInts",
            self.source,
        )

        ingress = re.search(
            r"if \(header->Type == _MSG_CharacterLogin\).*?"
            r"recordedSlot = slot;",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(ingress)
        ingress_body = ingress.group(0)
        self.assertIn(
            "header->Size != kClientCharacterLoginWireSize",
            ingress_body,
        )
        self.assertIn(
            '"actual=%d expected=%d serverForward=%d"',
            ingress_body,
        )
        self.assertNotIn(
            "header->Size != sizeof(MSG_CharacterLogin)",
            ingress_body,
        )

        db_scope = re.search(
            r"OpenWydCompareServerDbKeywordScope::"
            r"OpenWydCompareServerDbKeywordScope\(.*?\n\}\n\n"
            r"OpenWydCompareServerDbKeywordScope::~",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(db_scope)
        scope_body = db_scope.group(0)
        self.assertIn(
            "header->Type == _MSG_DBCharacterLogin",
            scope_body,
        )
        self.assertIn(
            "? kClientCharacterLoginWireSize\n        : size;",
            scope_body,
        )
        self.assertIn(
            "size != kServerCharacterLoginPacketSize",
            scope_body,
        )
        self.assertIn("actualHeaderSize=%d", scope_body)
        self.assertIn("expectedHeaderSize=%d", scope_body)
        self.assertIn("forwardSize=%d", scope_body)
        self.assertIn("expectedForwardSize=%d", scope_body)
        self.assertIn(
            "DBServerSocket.SendOneMessage((char*)m, "
            "sizeof(MSG_CharacterLogin));",
            self.build_script,
        )

    def test_input_pairing_ignores_only_transport_randomness(self):
        match = re.search(
            r"bool EquivalentClientPackets\(.*?\n\}\n\n"
            r"int ConnectionForSocket",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(match)
        body = match.group(0)
        self.assertIn("if (i == 2 || i == 3)", body)
        self.assertIn("master[i] != shadow[i]", body)
        self.assertIn(
            "ProcessClientMessage(\n            g_masterConn,", self.source
        )
        self.assertNotIn(
            "ProcessClientMessage(\n            g_shadowConn,", self.source
        )

    def test_whisper_mismatch_is_diagnostic_only_and_never_normalized(self):
        diagnostics = re.search(
            r"typedef char CompareWhisperHeaderMustBeTwelveBytes.*?"
            r"\n\}\n\n"
            r"bool EquivalentClientPackets",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(diagnostics)
        body = diagnostics.group(0)
        self.assertIn("CompareWhisperHeaderMustBeTwelveBytes", body)
        self.assertIn("kClientWhisperMobNameBytes = 16", body)
        self.assertIn("kClientWhisperStringBytes = 128", body)
        self.assertIn("kClientWhisperWireBytes = 160", body)
        self.assertIn("expectedWhisperWire=%u", body)
        self.assertIn('"day"', body)
        self.assertIn('"tab"', body)
        self.assertIn('"time"', body)
        self.assertIn("whisper-mob-name", body)
        self.assertIn("whisper-string", body)
        self.assertIn("whisper-color", body)
        self.assertIn("whisper-tail-padding", body)
        self.assertNotIn("masterByte", body)
        self.assertNotIn("shadowByte", body)
        self.assertIn("masterHash=%08X", body)
        self.assertIn("shadowHash=%08X", body)
        self.assertIn("mobHash=%08X/%08X", body)
        self.assertIn("textHash=%08X/%08X", body)
        self.assertIn(
            "Do not put arbitrary chat or character text", body
        )

        equivalent = re.search(
            r"bool EquivalentClientPackets\(.*?\n\}\n\n"
            r"int ConnectionForSocket",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertNotIn("_MSG_MessageWhisper", equivalent)
        self.assertNotIn("KnownWhisperTarget", equivalent)
        self.assertNotIn("kClientWhisper", equivalent)
        skip_pairs = re.findall(
            r"if \(i == (\d+) \|\| i == (\d+)\)\s+continue;",
            equivalent,
        )
        self.assertEqual(skip_pairs, [("2", "3")])
        self.assertEqual(equivalent.count("continue;"), 1)
        self.assertNotRegex(equivalent, r"i\s*==\s*16")

        ignored_offsets = {int(value) for value in skip_pairs[0]}

        def equivalent_contract(master, shadow):
            if len(master) != len(shadow):
                return False, 0
            for index, (left, right) in enumerate(zip(master, shadow)):
                if index in ignored_offsets:
                    continue
                if left != right:
                    return False, index
            return True, None

        packet = bytearray(160)
        packet[0:2] = (160).to_bytes(2, "little")
        packet[4:6] = (0x334).to_bytes(2, "little")
        packet[12:16] = b"day\x00"

        changed_mob_tail = bytearray(packet)
        changed_mob_tail[16] = 0xA5
        self.assertEqual(
            equivalent_contract(packet, changed_mob_tail),
            (False, 16),
        )

        changed_transport = bytearray(packet)
        changed_transport[2] = 0x71
        changed_transport[3] = 0x29
        self.assertEqual(
            equivalent_contract(packet, changed_transport),
            (True, None),
        )
        self.assertEqual(
            equivalent_contract(packet, packet[:128]),
            (False, 0),
        )
        self.assertEqual(
            equivalent_contract(packet[:12], packet[:12]),
            (True, None),
        )

        day_send = re.search(
            r"MSG_MessageWhisper stWhisper\{\};.*?"
            r'sprintf_s\(stWhisper\.MobName, "day"\);',
            self.client_human,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(day_send)
        tab_send = re.search(
            r"MSG_MessageWhisper stWhisper\{\};.*?"
            r'sprintf\(stWhisper\.MobName, "tab"\);',
            self.client_field,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(tab_send)

    def test_character_snapshots_are_loaded_and_compared_before_activation(self):
        self.assertIn("_MSG_DBCNFCharacterLogin", self.source)
        self.assertIn("EquivalentCharacterPackets(", self.source)
        self.assertIn("character DB snapshots differ at byte", self.source)
        self.assertLess(
            self.source.index("EquivalentCharacterPackets("),
            self.source.index("g_state = CompareActive;"),
        )
        normalization = re.search(
            r"bool EquivalentCharacterPackets\(.*?\n\}\n\n"
            r"void CanonicalizeRankingEntry",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("MOB.MobName", normalization)
        self.assertNotIn("ClientID = 0", normalization)
        self.assertNotIn("LastConnectTime = 0", normalization)
        self.assertIn(
            "OPENWYD_COMPARE deterministic character-login packet",
            self.build_script,
        )
        self.assertIn(
            "Expected exactly two DBSrv MSG_CNFCharacterLogin declarations",
            self.build_script,
        )

    def test_trailing_ranking_is_held_and_replayed_after_master_character(self):
        self.assertIn("g_masterRanking", self.source)
        self.assertIn("g_shadowRanking", self.source)
        self.assertIn("header->Type == _MSG_GrindRankingData", self.source)
        self.assertIn(
            "!g_masterRanking.empty() && !g_shadowRanking.empty()",
            self.source,
        )
        self.assertIn("EquivalentRankingPackets(", self.source)
        ranking_compare = re.search(
            r"bool EquivalentRankingPackets\(.*?\n\}\n\n"
            r"bool EquivalentClientPackets",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("PlayerAbove", ranking_compare)
        self.assertIn("PlayerRank", ranking_compare)
        self.assertIn("PlayerUnder", ranking_compare)
        self.assertIn("NormalizeHeader", ranking_compare)
        self.assertIn(
            "OPENWYD_COMPARE deterministic empty ranking name",
            self.build_script,
        )
        character_replay = self.source.index(
            "ProcessDBMessage(reinterpret_cast<char*>(&masterResponse[0]));"
        )
        ranking_replay = self.source.index(
            "ProcessDBMessage(reinterpret_cast<char*>(&masterRanking[0]));"
        )
        self.assertLess(character_replay, ranking_replay)

    def test_account_role_is_bound_only_after_official_login_success(self):
        login_block = re.search(
            r"if \(header->Type == _MSG_AccountLogin\).*?\n    \}",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("header->Size != sizeof(MSG_AccountLogin)", login_block)
        self.assertIn("memchr(login->AccountName", login_block)
        self.assertNotIn("RememberConnection", login_block)
        pre_response = re.search(
            r"bool OpenWydCompareServerBeforeAccountLoginResponse"
            r"\(.*?\n\}\n\nbool OpenWydCompareServerAfterAccountLogin",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("RememberConnection(role, conn);", pre_response)
        self.assertIn("_stricmp(confirmedAccount", pre_response)
        after_login = re.search(
            r"bool OpenWydCompareServerAfterAccountLogin\(.*?\n\}\n\n"
            r"bool OpenWydCompareServerBeforeDbMessage",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("pUser[conn].Mode != USER_SELCHAR", after_login)
        self.assertNotIn("RememberConnection", after_login)
        self.assertIn(
            "OpenWydCompareServerAfterAccountLogin(conn)", self.build_script
        )
        self.assertIn(
            "inside _MSG_DBCNFAccountLogin: expected prebind < response "
            "< USER_SELCHAR < postbind",
            self.build_script,
        )
        self.assertIn("$accountCaseStartIndex", self.build_script)
        self.assertIn("$accountCaseEndIndex", self.build_script)
        self.assertIn(
            "$accountPostbindIndex -ge $accountCaseEndIndex",
            self.build_script,
        )

    def test_compare_events_have_a_mandatory_persistent_flushed_sink(self):
        self.assertIn("CreateFileA(", self.source)
        self.assertIn("FILE_APPEND_DATA", self.source)
        self.assertIn("WriteFile(", self.source)
        self.assertIn("FlushFileBuffers(", self.source)
        self.assertIn("ExitProcess(ERROR_OPEN_FAILED)", self.source)
        self.assertIn("Wait-CompareLog", self.run_script)
        self.assertIn("shadow event=armed", self.run_script)
        self.assertIn("compareLog = $compareLogPath", self.run_script)
        self.assertIn("CreateFileA(", self.db_source)
        self.assertIn("FILE_APPEND_DATA", self.db_source)
        self.assertIn("WriteFile(", self.db_source)
        self.assertIn("FlushFileBuffers(", self.db_source)
        self.assertIn("ExitProcess(ERROR_OPEN_FAILED)", self.db_source)
        self.assertIn('"OPENWYD_COMPARE_DB_LOG"', self.db_source)
        self.assertIn('"event=armed"', self.run_script)
        self.assertIn("compareDbLog = $compareDbLogPath", self.run_script)

    def test_faults_close_both_sides_and_timeouts_are_bounded(self):
        self.assertIn("CloseConfiguredConnections();", self.source)
        self.assertIn("g_pairTimeoutMs = 10000;", self.source)
        self.assertIn("parsed < 1000 || parsed > 60000", self.source)
        self.assertIn("paired input queue exceeded 128 packets", self.source)
        self.assertIn("timed out waiting for matching paired input", self.source)

    def test_cleanup_keeps_rng_hooks_until_outer_close_returns_then_rearms(self):
        match = re.search(
            r"void OpenWydCompareServerBeforeCloseUser\(.*?\n\}\n\n#endif",
            self.source,
            flags=re.DOTALL,
        )
        self.assertIsNotNone(match)
        body = match.group(0)
        self.assertIn("g_state == CompareDisabled", body)
        self.assertIn("g_state == CompareFaulted", body)
        self.assertIn("g_state = CompareClosing;", body)
        self.assertIn("g_cleanupPending = true;", body)
        self.assertIn("conn == g_masterConn", body)
        self.assertIn("pUser[conn].cSock.Sock == 0", body)
        self.assertIn("pUser[conn].Mode == USER_ACCEPT", body)
        self.assertIn("g_cleanupStartedAt = GetTickCount();", body)
        self.assertNotIn("CPSock_SetCompareHooks(NULL", body)
        self.assertNotIn("ClearPairData();", body)
        self.assertIn("CloseUser(peer);", body)
        finalize = re.search(
            r"void FinalizePairCleanup\(\).*?\n\}\n\nvoid EnsureInitialized",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn(
            "g_shadowCleanupNoNeedSaveCounter != expectedNoNeedSave",
            finalize,
        )
        self.assertIn("pUser[g_masterConn].Mode == USER_EMPTY", finalize)
        self.assertIn("pUser[g_shadowConn].Mode == USER_EMPTY", finalize)
        self.assertIn(
            "timed out waiting for official pair logout completion",
            finalize,
        )
        self.assertIn("++g_completedPairCounter;", finalize)
        self.assertIn("ClearPairData();", finalize)
        self.assertIn("g_state = CompareArmed;", finalize)
        tick = re.search(
            r"void OpenWydCompareServerTick\(.*?\n\}\n\n"
            r"void OpenWydCompareServerBeforeCloseUser",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("FinalizePairCleanup();", tick)
        clear_pair = re.search(
            r"void ClearPairData\(\).*?\n\}\n\n"
            r"void CloseConfiguredConnections",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("g_masterConn = 0;", clear_pair)
        self.assertIn("g_shadowConn = 0;", clear_pair)
        self.assertIn(
            "g_shadowClientKeywordState = g_shadowKeywordSeed;",
            clear_pair,
        )
        self.assertIn(
            "g_shadowDbKeywordState = "
            "g_shadowKeywordSeed ^ 0x44425352u;",
            clear_pair,
        )
        cleanup_keyword = re.search(
            r"if \(socket == &DBServerSocket\).*?\n    \}\n\n"
            r"    int conn = ConnectionForSocket",
            self.source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn("g_state != CompareClosing", cleanup_keyword)
        self.assertIn("_MSG_DBNoNeedSave", cleanup_keyword)
        self.assertIn("cleanup->ID != g_shadowConn", cleanup_keyword)
        self.assertIn("GenerateShadowKeyword(true, keyword)", cleanup_keyword)

    def test_build_uses_tracked_text_overlay_and_records_hashes(self):
        self.assertIn(
            '"tools\\openwyd_compare\\server_compare"', self.build_script
        )
        self.assertIn("templateSha256", self.build_script)
        self.assertIn("outputSha256", self.build_script)
        self.assertIn(
            '"TMSrv\\OpenWydCompareServer.cpp"', self.build_script
        )
        self.assertIn(
            '"DBSrv\\OpenWydCompareDbServer.cpp"', self.build_script
        )
        self.assertIn(
            "Get-FileHash -Algorithm SHA256 -LiteralPath $compareSource",
            self.build_script,
        )
        self.assertIn(
            'dbsrv = Join-Path $runtimeServerRoot "DBSrv\\run\\Log"',
            self.build_script,
        )
        self.assertIn(
            'tmsrv = Join-Path $runtimeServerRoot "TMSrv\\run\\Log"',
            self.build_script,
        )
        self.assertIn(
            "compareLogDirectories = $compareLogDirectories",
            self.build_script,
        )
        newline_assignment = self.build_script.index(
            '$newLine = if ($serverText.Contains("`r`n"))'
        )
        loopback_marker = self.build_script.index(
            "OPENWYD_COMPARE deterministic loopback server identity"
        )
        db_patch = self.build_script.index(
            "$dbCompareIncludeAnchor"
        )
        self.assertLess(newline_assignment, loopback_marker)
        self.assertLess(loopback_marker, db_patch)
        self.assertNotIn(
            '$marker = "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)"',
            self.build_script,
        )

    def test_dbsrv_shadow_rng_is_scoped_without_shifting_official_rand(self):
        self.assertTrue(
            self.db_source.startswith(
                "#if defined(OPENWYD_COMPARE) && defined(_DEBUG)"
            )
        )
        self.assertIn('"OPENWYD_COMPARE_SHADOW",', self.db_source)
        keyword = re.search(
            r"void GenerateShadowKeyword\(.*?\n\}\n\n"
            r"BOOL CompareChooseKeyword\(.*?\n\}\n\}",
            self.db_source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn(
            "g_keywordState * 1664525u + 1013904223u", keyword
        )
        self.assertIn("g_shadowTransportKeywordCounter", keyword)
        self.assertIn("g_masterTransportKeywordCounter", keyword)
        self.assertIn("*useOverride = TRUE;", keyword)
        self.assertNotIn("rand(", keyword)
        self.assertIn(
            "CPSock_SetCompareHooks(\n"
            "        NULL,\n"
            "        NULL,\n"
            "        NULL,\n"
            "        CompareChooseKeyword);",
            self.db_source,
        )
        self.assertIn(
            "g_compareChooseKeyword(this, pMsg, Size, "
            "&iKeyWord, &useCompareKeyword)",
            self.build_script,
        )
        self.assertIn(
            "if (!useCompareKeyword)", self.build_script
        )
        self.assertIn("iKeyWord = rand() % 256;", self.build_script)
        self.assertIn(
            "g_keywordSeed = baseSeed ^ 0x44425352u;",
            self.db_source,
        )
        self.assertNotIn("0x44425356u", self.db_source)
        tm_domain = re.search(
            r"g_shadowDbKeywordState = "
            r"g_shadowKeywordSeed \^ (0x[0-9A-Fa-f]+u);",
            self.source,
        )
        db_domain = re.search(
            r"g_keywordSeed = baseSeed \^ (0x[0-9A-Fa-f]+u);",
            self.db_source,
        )
        self.assertIsNotNone(tm_domain)
        self.assertIsNotNone(db_domain)
        self.assertEqual(tm_domain.group(1), db_domain.group(1))

    def test_dbsrv_uses_only_official_live_auth_state_for_character_role(self):
        self.assertNotIn("AuthenticatedRoute", self.db_source)
        self.assertNotIn("g_routes", self.db_source)
        self.assertNotIn("g_observed", self.db_source)
        live_route = re.search(
            r"DbCompareRole RoleForOfficialAccountRoute\(.*?\n\}\n\n"
            r"int ServerSocketIndex",
            self.db_source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn(
            "cFileDB.GetIndex(serverConn, playerId)", live_route
        )
        self.assertIn(
            "cFileDB.pAccountList[index]", live_route
        )
        self.assertIn("account->Login != TRUE", live_route)
        self.assertIn(
            "RoleForAccount(account->File.Info.AccountName)", live_route
        )
        constructor = re.search(
            r"OpenWydCompareDbServerRequestScope::\n"
            r"OpenWydCompareDbServerRequestScope\(.*?\n\}\n\n"
            r"OpenWydCompareDbServerRequestScope::\n~",
            self.db_source,
            flags=re.DOTALL,
        ).group(0)
        first_id_check = constructor.index("header->ID <= 0")
        account_branch = constructor.index(
            "if (header->Type == _MSG_DBAccountLogin)"
        )
        self.assertGreater(first_id_check, account_branch)
        self.assertIn(
            "else if (header->Type == _MSG_DBCharacterLogin)",
            constructor,
        )
        self.assertIn(
            "RoleForOfficialAccountRoute(serverConn, header->ID)",
            constructor,
        )
        self.assertIn(
            "else if (header->Type == _MSG_DBNoNeedSave)",
            constructor,
        )

    def test_dbsrv_auth_evidence_and_all_sync_responses_share_one_scope(self):
        keyword = re.search(
            r"BOOL CompareChooseKeyword\(.*?\n\}\n\}",
            self.db_source,
            flags=re.DOTALL,
        ).group(0)
        success = keyword[
            keyword.index("g_requestType == _MSG_DBAccountLogin") :
            keyword.index("if (role == DbCompareMaster)")
        ]
        self.assertIn("_MSG_DBCNFAccountLogin", success)
        self.assertIn(
            "RoleForOfficialAccountRoute(", success
        )
        self.assertIn("g_requestAuthenticated = 1;", success)
        self.assertNotIn("Bind", success)
        destructor = re.search(
            r"OpenWydCompareDbServerRequestScope::\n"
            r"~OpenWydCompareDbServerRequestScope\(.*?\n\}",
            self.db_source,
            flags=re.DOTALL,
        ).group(0)
        self.assertIn(
            "requestType == _MSG_DBNoNeedSave ? 0 : 1",
            destructor,
        )
        db_keyword = re.search(
            r"BOOL CompareChooseKeyword\(.*?\n\}\n\}",
            self.db_source,
            flags=re.DOTALL,
        ).group(0)
        self.assertNotIn("if (targetServer < 0)", db_keyword)
        self.assertIn("socket == NULL", db_keyword)
        self.assertIn(
            "OpenWydCompareDbServerRequestScope "
            "compareDbRequestScope(conn, msg);",
            self.build_script,
        )
        scope_call = self.build_script.index(
            "OpenWydCompareDbServerRequestScope "
            "compareDbRequestScope(conn, msg);"
        )
        process_call = self.build_script.index(
            '"`t`t$dbCompareRequestAnchor"', scope_call
        )
        self.assertLess(scope_call, process_call)

    def test_builder_imports_a_stable_manifested_state_snapshot(self):
        self.assertIn("[string]$StateSnapshotRoot", self.build_script)
        self.assertIn(
            "Get-ValidatedStateSnapshotInventory", self.build_script
        )
        self.assertIn("Assert-FileInventoriesEqual", self.build_script)
        self.assertIn(
            "provided-state-input-inventory.json", self.build_script
        )
        self.assertIn('"--validate-existing"', self.build_script)
        self.assertIn(
            "provided state snapshot -> CFileDB::DBReadAccount validation",
            self.build_script,
        )
        self.assertIn("stateImport = $providedStateImport", self.build_script)
        self.assertIn("if ($RestoreBaseline)", self.run_script)
        self.assertIn("Assert-TestAccounts", self.run_script)
        self.assertIn(
            "Test account has an invalid flat-file record size",
            self.run_script,
        )
        self.assertIn(
            "state is expected to evolve and is never compared to the "
            "baseline unless the",
            self.run_script,
        )
        self.assertNotIn(
            "Runtime flat-file state differs from the manifested baseline",
            self.run_script,
        )
        self.assertIn("NormalizeAccountForCompare", self.build_script)
        self.assertIn("Char[slot].MobName", self.build_script)
        self.assertIn("AccountName,Char[].MobName", self.build_script)
        self.assertIn(
            "not semantically equivalent for shadow execution",
            self.build_script,
        )

    def test_optional_fixture_sync_uses_official_cfiledb_and_preserves_identities(self):
        self.assertIn("--synchronize-existing", self.build_script)
        self.assertIn("second = first;", self.build_script)
        self.assertIn(
            "memcpy(second.Info.AccountName, secondIdentity",
            self.build_script,
        )
        self.assertIn("second.Char[slot].MobName", self.build_script)
        self.assertIn("database->DBWriteAccount(&second)", self.build_script)
        self.assertIn(
            "SynchronizeTestAccounts requires StateSnapshotRoot.",
            self.build_script,
        )
        self.assertIn(
            "synchronizedFromMaster = [bool]$SynchronizeTestAccounts",
            self.build_script,
        )

    def test_four_class_field_fixture_is_explicit_and_uses_cfiledb(self):
        self.assertIn("[switch]$PrepareFieldFixture", self.build_script)
        self.assertIn(
            "PrepareFieldFixture requires SynchronizeTestAccounts.",
            self.build_script,
        )
        self.assertIn("--prepare-field-fixture", self.build_script)
        self.assertIn("PrepareFieldFixtureAccount", self.build_script)
        self.assertIn(
            "mob->Learned[0] = 0x00FFFFFFu;",
            self.build_script,
        )
        self.assertIn("mob->Learned[1] = 0u;", self.build_script)
        self.assertIn(
            "mob->SkillBar[index] = static_cast<char>(index);",
            self.build_script,
        )
        self.assertIn("SetFixtureItem(&mob->Carry[0], 801);", self.build_script)
        self.assertIn("SetFixtureItem(&mob->Carry[1], 2426);", self.build_script)
        self.assertIn("SetFixtureItem(&mob->Carry[2], 2366);", self.build_script)
        self.assertIn("database->DBWriteAccount(&first)", self.build_script)
        self.assertIn("database->DBWriteAccount(&second)", self.build_script)
        self.assertIn(
            '"four-class-normal-skills-v1"',
            self.build_script,
        )


if __name__ == "__main__":
    unittest.main()
