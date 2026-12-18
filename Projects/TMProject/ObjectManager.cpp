#include "pch.h"
#include "ObjectManager.h"
#include "TMGlobal.h"
#include "TMCamera.h"
#include "TMFieldScene.h"
#include "TMSelectCharScene.h"
#include "TMSelectServerScene.h"
#include "TMScene.h"
#include "GeomObject.h"
#include "SControlContainer.h"
#include "SControl.h"
#include "TMObject.h"
#include "TMEffectBillBoard2.h"
#include "TMDemoScene.h"
#include "TMMesh.h"
#include "TMItem.h"
#include "TMGround.h"
#include "TMHuman.h"
#include "ItemEffect.h"
#if defined(OPENWYD_LAB)
#include "OpenWydLab.h"
#endif

#if defined(__EMSCRIPTEN__)
#include "CPSock.h"
#include "RenderDevice.h"
#include "TMRain.h"
#include "TMSnow.h"
#include <emscripten/console.h>
#include <cstring>
#include <cstdio>
#endif

#if defined(__EMSCRIPTEN__)
namespace {
bool g_wasmStateIsPlaceholder = false;
ESCENE_TYPE g_wasmStateSceneType = ESCENE_TYPE::ESCENE_NONE;
char g_wasmStateDebugLabel[128] = "None";
bool g_wasmDeferredStateRequested = false;
bool g_wasmDirectStateRequest = false;
int g_wasmFieldMode = 1;
bool g_wasmFieldDebugFixtureUsed = false;
float g_wasmLastFieldPickX = 0.0f;
float g_wasmLastFieldPickY = -10000.0f;
float g_wasmLastFieldPickZ = 0.0f;
int g_wasmLastFieldPickValid = 0;

constexpr int kWasmFieldVisibleHumanLimit = 64;

struct WasmFieldHumanObservation
{
	unsigned int id = 0;
	float x = 0.0f;
	float y = 0.0f;
	int hp = 0;
	int maxHp = 0;
	int motion = -1;
	int classId = -1;
	int titleProgressVisible = 0;
};

WasmFieldHumanObservation
	g_wasmFieldVisibleHumans[kWasmFieldVisibleHumanLimit]{};
int g_wasmFieldVisibleHumanCount = 0;
int g_wasmFieldVisibleHumanTotal = 0;

void WasmEnsureFieldDebugMobData(ObjectManager* objectManager);
void WasmEnsureDirectSelectCharData(ObjectManager* objectManager);

TMHuman* WasmFieldMyHuman()
{
	return g_pCurrentScene &&
		g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD ?
		g_pCurrentScene->m_pMyHuman :
		nullptr;
}

int WasmObservedHumanHp(const TMHuman* human)
{
	if (!human)
		return 0;
	return human->m_MaxBigHp ?
		static_cast<int>(human->m_BigHp) :
		human->m_stScore.Hp;
}

int WasmObservedHumanMaxHp(const TMHuman* human)
{
	if (!human)
		return 0;
	return human->m_MaxBigHp ?
		static_cast<int>(human->m_MaxBigHp) :
		human->m_stScore.MaxHp;
}

int WasmTitleProgressVisible(const TMHuman* human)
{
	return human && human->m_pTitleProgressBar &&
		human->m_pTitleProgressBar->IsVisible() ? 1 : 0;
}

bool WasmFieldHumanLess(
	const WasmFieldHumanObservation& left,
	const WasmFieldHumanObservation& right)
{
	if (left.id != right.id)
		return left.id < right.id;
	if (left.x != right.x)
		return left.x < right.x;
	if (left.y != right.y)
		return left.y < right.y;
	if (left.classId != right.classId)
		return left.classId < right.classId;
	if (left.motion != right.motion)
		return left.motion < right.motion;
	if (left.hp != right.hp)
		return left.hp < right.hp;
	return left.maxHp < right.maxHp;
}

void WasmInsertVisibleHuman(const WasmFieldHumanObservation& observation)
{
	int insertAt = 0;
	while (insertAt < g_wasmFieldVisibleHumanCount &&
		WasmFieldHumanLess(
			g_wasmFieldVisibleHumans[insertAt],
			observation))
	{
		++insertAt;
	}

	if (g_wasmFieldVisibleHumanCount < kWasmFieldVisibleHumanLimit)
	{
		for (int index = g_wasmFieldVisibleHumanCount;
			index > insertAt;
			--index)
		{
			g_wasmFieldVisibleHumans[index] =
				g_wasmFieldVisibleHumans[index - 1];
		}
		g_wasmFieldVisibleHumans[insertAt] = observation;
		++g_wasmFieldVisibleHumanCount;
		return;
	}

	if (insertAt >= kWasmFieldVisibleHumanLimit)
		return;
	for (int index = kWasmFieldVisibleHumanLimit - 1;
		index > insertAt;
		--index)
	{
		g_wasmFieldVisibleHumans[index] =
			g_wasmFieldVisibleHumans[index - 1];
	}
	g_wasmFieldVisibleHumans[insertAt] = observation;
}

void WasmRefreshVisibleHumans()
{
	g_wasmFieldVisibleHumanCount = 0;
	g_wasmFieldVisibleHumanTotal = 0;
	if (!g_pCurrentScene ||
		g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD)
	{
		return;
	}

	unsigned int visited = 0;
	for (TreeNode* node = g_pCurrentScene->m_pHumanContainer ?
			g_pCurrentScene->m_pHumanContainer->m_pDown :
			nullptr;
		node && visited < 100000u;
		node = node->m_pNextLink, ++visited)
	{
		TMHuman* human = static_cast<TMHuman*>(node);
		if (human->m_cDeleted || !human->m_bVisible)
			continue;

		++g_wasmFieldVisibleHumanTotal;
		WasmFieldHumanObservation observation;
		observation.id = human->m_dwID;
		observation.x = human->m_vecPosition.x;
		observation.y = human->m_vecPosition.y;
		observation.hp = WasmObservedHumanHp(human);
		observation.maxHp = WasmObservedHumanMaxHp(human);
		observation.motion = static_cast<int>(human->m_eMotion);
		observation.classId = human->m_nClass;
		observation.titleProgressVisible =
			WasmTitleProgressVisible(human);
		WasmInsertVisibleHuman(observation);
	}
}

void WasmStateLog(const char* msg)
{
	emscripten_console_log(msg ? msg : "(null)");
}

void WasmStateLogValue(const char* prefix, int value)
{
	char buf[128]{};
	std::snprintf(buf, sizeof(buf), "%s%d", prefix ? prefix : "", value);
	emscripten_console_log(buf);
}

const char* WasmStateName(ObjectManager::TM_GAME_STATE state)
{
	switch (state)
	{
	case ObjectManager::TM_GAME_STATE::TM_NONE_STATE:
		return "None";
	case ObjectManager::TM_GAME_STATE::TM_FIELD_STATE:
		return "Field";
	case ObjectManager::TM_GAME_STATE::TM_TEST2_STATE:
		return "Test2";
	case ObjectManager::TM_GAME_STATE::TM_SEA_STATE:
		return "Sea";
	case ObjectManager::TM_GAME_STATE::TM_LOGIN_STATE:
		return "Login";
	case ObjectManager::TM_GAME_STATE::TM_CREATEID_STATE:
		return "Create ID";
	case ObjectManager::TM_GAME_STATE::TM_SELECTCHAR_STATE:
		return "Select Character";
	case ObjectManager::TM_GAME_STATE::TM_CREATECHAR_STATE:
		return "Create Character";
	case ObjectManager::TM_GAME_STATE::TM_SELECTSERVER_STATE:
		return "Select Server";
	case ObjectManager::TM_GAME_STATE::TM_DEMO_STATE:
		return "Demo";
	case ObjectManager::TM_GAME_STATE::TM_FIELD2_STATE:
		return "Field2";
	default:
		return "Unknown";
	}
}

ESCENE_TYPE WasmSceneTypeForState(ObjectManager::TM_GAME_STATE state)
{
	switch (state)
	{
	case ObjectManager::TM_GAME_STATE::TM_FIELD_STATE:
		return g_wasmFieldMode == 0 ? ESCENE_TYPE::ESCENE_NONE : ESCENE_TYPE::ESCENE_FIELD;
	case ObjectManager::TM_GAME_STATE::TM_FIELD2_STATE:
		return ESCENE_TYPE::ESCENE_FIELD;
	case ObjectManager::TM_GAME_STATE::TM_SELECTCHAR_STATE:
	case ObjectManager::TM_GAME_STATE::TM_CREATECHAR_STATE:
		return ESCENE_TYPE::ESCENE_SELCHAR;
	case ObjectManager::TM_GAME_STATE::TM_LOGIN_STATE:
		return ESCENE_TYPE::ESCENE_LOGIN;
	case ObjectManager::TM_GAME_STATE::TM_CREATEID_STATE:
		return ESCENE_TYPE::ESCENE_CREATE_ACCOUNT;
	case ObjectManager::TM_GAME_STATE::TM_SELECTSERVER_STATE:
		return ESCENE_TYPE::ESCENE_SELECT_SERVER;
	case ObjectManager::TM_GAME_STATE::TM_DEMO_STATE:
		return ESCENE_TYPE::ESCENE_DEMO;
	default:
		return ESCENE_TYPE::ESCENE_NONE;
	}
}

void WasmRecordStateDebug(ObjectManager::TM_GAME_STATE state, ESCENE_TYPE sceneType, bool placeholder)
{
	g_wasmStateIsPlaceholder = placeholder;
	g_wasmStateSceneType = sceneType;
	std::snprintf(
		g_wasmStateDebugLabel,
		sizeof(g_wasmStateDebugLabel),
		"%s%s",
		placeholder ? "WASM STATE SHELL - " : "",
		WasmStateName(state));
}

class TMWasmDebugStateScene final : public TMScene
{
public:
	TMWasmDebugStateScene(
		ObjectManager::TM_GAME_STATE state,
		ESCENE_TYPE sceneType,
		const char* rcPath,
		bool showDebugOverlay)
		: TMScene()
		, m_eDebugState(state)
		, m_eDebugSceneType(sceneType)
		, m_pTitleText(nullptr)
		, m_pDetailText(nullptr)
		, m_bLoadedRc(0)
		, m_bShowDebugOverlay(showDebugOverlay)
	{
		m_eSceneType = sceneType;
		m_dwID = static_cast<unsigned int>(sceneType);
		std::snprintf(m_szRcPath, sizeof(m_szRcPath), "%s", rcPath ? rcPath : "");
		std::snprintf(m_szTitle, sizeof(m_szTitle), "WASM STATE SHELL - %s", WasmStateName(state));
		std::snprintf(
			m_szDetail,
			sizeof(m_szDetail),
			"state=%d sceneType=%d rc=%s",
			static_cast<int>(state),
			static_cast<int>(sceneType),
			m_szRcPath[0] ? m_szRcPath : "none");
	}

	int InitializeScene() override
	{
		m_eSceneType = m_eDebugSceneType;
		m_dwID = static_cast<unsigned int>(m_eDebugSceneType);
		WasmRecordStateDebug(m_eDebugState, m_eDebugSceneType, true);

		if (m_szRcPath[0])
			m_bLoadedRc = LoadRC(m_szRcPath);

			if (m_bShowDebugOverlay && m_pControlContainer)
		{
			const unsigned int titleColor = m_bLoadedRc ? 0xFFBBDDEE : 0xFFFFFFFF;
			m_pTitleText = new SText(
				-2,
				m_szTitle,
				titleColor,
				140.0f,
				260.0f,
				520.0f,
				24.0f,
				0,
				0,
				SText::TEXT_TYPE_SHADOW,
				SText::TEXT_ALIGN_CENTER);
			m_pDetailText = new SText(
				-2,
				m_szDetail,
				0xFFBBDDEE,
				140.0f,
				288.0f,
				520.0f,
				18.0f,
				0,
				0,
				SText::TEXT_TYPE_SHADOW,
				SText::TEXT_ALIGN_CENTER);
			m_pControlContainer->AddItem(static_cast<SControl*>(m_pTitleText));
			m_pControlContainer->AddItem(static_cast<SControl*>(m_pDetailText));
		}

		return 1;
	}

	int OnControlEvent(unsigned int idwControlID, unsigned int idwEvent) override
	{
		return 0;
	}

	int Render() override
	{
			if (!g_pDevice)
				return 1;

			if (!m_bShowDebugOverlay)
				return 1;

			g_pDevice->SetMatrixForUI();
		g_pDevice->SetRenderStateBlock(0);
		g_pDevice->RenderRectNoTex(
			0.0f,
			0.0f,
			static_cast<float>(g_pDevice->m_dwScreenWidth),
			static_cast<float>(g_pDevice->m_dwScreenHeight),
			m_bLoadedRc ? 0xFF050505 : 0xFF101820,
			0);

		const float panelW = 560.0f * RenderDevice::m_fWidthRatio;
		const float panelH = 170.0f * RenderDevice::m_fHeightRatio;
		const float panelX = (static_cast<float>(g_pDevice->m_dwScreenWidth) - panelW) * 0.5f;
		const float panelY = (static_cast<float>(g_pDevice->m_dwScreenHeight) - panelH) * 0.5f;
		g_pDevice->RenderRectNoTex(panelX, panelY, panelW, panelH, 0xFF243447, 0);
		g_pDevice->RenderRectNoTex(panelX + 2.0f, panelY + 2.0f, panelW - 4.0f, 2.0f, 0xFF6FA8CC, 0);
		return 1;
	}

private:
	ObjectManager::TM_GAME_STATE m_eDebugState;
	ESCENE_TYPE m_eDebugSceneType;
	SText* m_pTitleText;
		SText* m_pDetailText;
		int m_bLoadedRc;
		bool m_bShowDebugOverlay;
		char m_szRcPath[128];
	char m_szTitle[96];
	char m_szDetail[160];
};

TMScene* WasmCreateDebugScene(ObjectManager::TM_GAME_STATE state)
{
	const char* rcPath = nullptr;
	bool showDebugOverlay = true;
	switch (state)
	{
	case ObjectManager::TM_GAME_STATE::TM_LOGIN_STATE:
		rcPath = "UI\\LoginScene.txt";
		showDebugOverlay = false;
		break;
	case ObjectManager::TM_GAME_STATE::TM_CREATEID_STATE:
		rcPath = "UI\\LoginScene2.txt";
		showDebugOverlay = false;
		break;
	case ObjectManager::TM_GAME_STATE::TM_TEST2_STATE:
	case ObjectManager::TM_GAME_STATE::TM_SEA_STATE:
	case ObjectManager::TM_GAME_STATE::TM_NONE_STATE:
	default:
		rcPath = "UI\\DemoScene.txt";
		break;
	}
	return new TMWasmDebugStateScene(state, WasmSceneTypeForState(state), rcPath, showDebugOverlay);
}

class TMWasmCreateCharScene final : public TMSelectCharScene
{
public:
	int InitializeScene() override
	{
			if (!TMSelectCharScene::InitializeScene())
				return 0;

			if (m_pAccountLockDlg)
				m_pAccountLockDlg->SetVisible(0);
			if (m_pAccountLock)
				m_pAccountLock->SetVisible(0);
			if (m_pInputPWPanel)
				m_pInputPWPanel->SetVisible(0);
			VisibleSelectCreate(0);
			return 1;
		}

		int OnMouseEvent(unsigned int dwFlags, unsigned int wParam, int nX, int nY) override
		{
			const char accountLock = g_AccountLock;
			g_AccountLock = 1;
			const int result = TMSelectCharScene::OnMouseEvent(dwFlags, wParam, nX, nY);
			g_AccountLock = accountLock;
			return result;
	}
};

class TMWasmDirectSelectCharScene final : public TMSelectCharScene
{
public:
	int InitializeScene() override
	{
		WasmEnsureDirectSelectCharData(g_pObjectManager);

		if (!TMSelectCharScene::InitializeScene())
			return 0;

		if (m_pAccountLockDlg)
			m_pAccountLockDlg->SetVisible(0);
		if (m_pAccountLock)
			m_pAccountLock->SetVisible(0);
		if (m_pInputPWPanel)
			m_pInputPWPanel->SetVisible(0);
		VisibleSelectCreate(1);
		return 1;
	}

	int OnMouseEvent(unsigned int dwFlags, unsigned int wParam, int nX, int nY) override
	{
		const char accountLock = g_AccountLock;
		g_AccountLock = 1;
		const int result = TMSelectCharScene::OnMouseEvent(dwFlags, wParam, nX, nY);
		g_AccountLock = accountLock;
		return result;
	}
};

TMScene* WasmCreateFieldScene(ObjectManager* objectManager)
{
	WasmEnsureFieldDebugMobData(objectManager);
	return new TMFieldScene();
}

void WasmEnsureFieldDebugMobData(ObjectManager* objectManager)
{
	g_wasmFieldDebugFixtureUsed = false;

	if (!objectManager)
		return;

	const bool missingMob = objectManager->m_stMobData.MobName[0] == 0;
	const bool missingMap = objectManager->m_stMobData.HomeTownX == 0 || objectManager->m_stMobData.HomeTownY == 0;
	const bool missingSlot = objectManager->m_cCharacterSlot < 0 || objectManager->m_cCharacterSlot >= 4;

	if (!missingMob && !missingMap && !missingSlot)
		return;

	g_wasmFieldDebugFixtureUsed = true;

	if (missingMob)
	{
		std::memset(&objectManager->m_stMobData, 0, sizeof(objectManager->m_stMobData));
		std::memset(&objectManager->m_stSelCharData, 0, sizeof(objectManager->m_stSelCharData));
		std::memset(objectManager->m_stItemCargo, 0, sizeof(objectManager->m_stItemCargo));

		std::snprintf(objectManager->m_stMobData.MobName, sizeof(objectManager->m_stMobData.MobName), "OpenWYD");
		objectManager->m_stMobData.Class = 0;
		objectManager->m_stMobData.Coin = 1000;
		objectManager->m_stMobData.Exp = 0;

		objectManager->m_stMobData.CurrentScore.Level = 0;
		objectManager->m_stMobData.CurrentScore.Ac = 12;
		objectManager->m_stMobData.CurrentScore.Damage = 18;
		objectManager->m_stMobData.CurrentScore.AttackRun = 3;
		objectManager->m_stMobData.CurrentScore.MaxHp = 320;
		objectManager->m_stMobData.CurrentScore.Hp = 320;
		objectManager->m_stMobData.CurrentScore.MaxMp = 140;
		objectManager->m_stMobData.CurrentScore.Mp = 140;
		objectManager->m_stMobData.CurrentScore.Str = 12;
		objectManager->m_stMobData.CurrentScore.Int = 10;
		objectManager->m_stMobData.CurrentScore.Dex = 12;
		objectManager->m_stMobData.CurrentScore.Con = 10;
		objectManager->m_stMobData.BaseScore = objectManager->m_stMobData.CurrentScore;

		objectManager->m_stMobData.Equip[0].sIndex = 6;
		objectManager->m_stMobData.Equip[1].sIndex = 1417;
		objectManager->m_stMobData.Equip[2].sIndex = 1230;
		objectManager->m_stMobData.Equip[3].sIndex = 1230;
		objectManager->m_stMobData.Equip[4].sIndex = 1230;
		objectManager->m_stMobData.Equip[5].sIndex = 1230;
		objectManager->m_stMobData.Equip[6].sIndex = 3605;
		objectManager->m_stMobData.Equip[7].sIndex = 0;

		std::memset(objectManager->m_stMobData.ShortSkill, -1, sizeof(objectManager->m_stMobData.ShortSkill));
		for (int i = 0; i < 20; ++i)
			objectManager->m_cShortSkill[i] = -1;
	}

	objectManager->m_cCharacterSlot = 0;
	objectManager->m_dwCharID = objectManager->m_dwCharID ? objectManager->m_dwCharID : 1;
	objectManager->m_nServerGroupIndex = objectManager->m_nServerGroupIndex < 0 ? 0 : objectManager->m_nServerGroupIndex;
	objectManager->m_nServerIndex = objectManager->m_nServerIndex < 0 ? 0 : objectManager->m_nServerIndex;
	objectManager->m_usWarGuild = 0xFFFF;
	objectManager->m_usAllyGuild = 0;

	objectManager->m_stMobData.HomeTownX = 2096;
	objectManager->m_stMobData.HomeTownY = 2092;

	std::snprintf(
		objectManager->m_stSelCharData.MobName[0],
		sizeof(objectManager->m_stSelCharData.MobName[0]),
		"%s",
		objectManager->m_stMobData.MobName);
	objectManager->m_stSelCharData.HomeTownX[0] = objectManager->m_stMobData.HomeTownX;
	objectManager->m_stSelCharData.HomeTownY[0] = objectManager->m_stMobData.HomeTownY;
	objectManager->m_stSelCharData.Score[0] = objectManager->m_stMobData.CurrentScore;
	std::memcpy(
		objectManager->m_stSelCharData.Equip[0],
		objectManager->m_stMobData.Equip,
		sizeof(objectManager->m_stSelCharData.Equip[0]));
	objectManager->m_stSelCharData.Guild[0] = objectManager->m_stMobData.Guild;
	objectManager->m_stSelCharData.Coin[0] = objectManager->m_stMobData.Coin;
	objectManager->m_stSelCharData.Exp[0] = objectManager->m_stMobData.Exp;

	WasmStateLog("[obj:field] using WASM debug login fixture for real TMFieldScene");
}

void WasmEnsureDirectSelectCharData(ObjectManager* objectManager)
{
	if (!objectManager)
		return;

	for (int i = 0; i < 4; ++i)
	{
		if (objectManager->m_stSelCharData.MobName[i][0])
			return;
	}

	FILE* fp = nullptr;
	fopen_s(&fp, "UI\\selchar.txt", "rt");
	if (!fp)
		return;

	std::memset(&objectManager->m_stSelCharData, 0, sizeof(objectManager->m_stSelCharData));
	for (int i = 0; i < 4; ++i)
	{
		int face = 0;
		int helm = 0;
		int body = 0;
		int mantle = 0;
		int right = 0;
		int left = 0;
		int sanc = 0;
		if (fscanf(fp, "%d,%d,%d,%d,%d,%d,%d", &face, &helm, &body, &mantle, &right, &left, &sanc) != 7)
			break;

		const char* className = g_pMessageStringTable[121 + i];
		std::snprintf(
			objectManager->m_stSelCharData.MobName[i],
			sizeof(objectManager->m_stSelCharData.MobName[i]),
			"%s",
			className ? className : "");

		auto* equip = objectManager->m_stSelCharData.Equip[i];
		equip[0].sIndex = face;
		equip[1].sIndex = helm;
		equip[2].sIndex = body;
		equip[3].sIndex = body;
		equip[4].sIndex = body;
		equip[5].sIndex = body;
		equip[6].sIndex = left;
		equip[7].sIndex = right;
		equip[15].sIndex = mantle;
		for (int part = 0; part <= 7; ++part)
		{
			if (equip[part].sIndex)
			{
				equip[part].stEffect[0].cEffect = EF_SANC;
				equip[part].stEffect[0].cValue = static_cast<unsigned char>(sanc);
			}
		}
		if (equip[15].sIndex)
		{
			equip[15].stEffect[0].cEffect = EF_SANC;
			equip[15].stEffect[0].cValue = static_cast<unsigned char>(sanc);
		}

		auto& score = objectManager->m_stSelCharData.Score[i];
		score.Level = 0;
		score.Hp = 1;
		score.MaxHp = 100;
		score.MaxMp = 100;
		score.Str = 10;
		score.Int = 10;
		score.Dex = 10;
		score.Con = 10;
		objectManager->m_stSelCharData.HomeTownX[i] = 2096;
		objectManager->m_stSelCharData.HomeTownY[i] = 2092;
		objectManager->m_stSelCharData.Coin[i] = 1000;
	}
	fclose(fp);

	WasmStateLog("[obj:selectchar] using official selchar.txt visual fixture");
}
} // namespace

extern "C" int wyd_wasm_deferred_state_requested()
{
	return g_wasmDeferredStateRequested ? 1 : 0;
}

extern "C" void wyd_wasm_clear_deferred_state_request()
{
	g_wasmDeferredStateRequested = false;
}

extern "C" void wyd_wasm_set_direct_state_request(int active)
{
	g_wasmDirectStateRequest = active != 0;
}

extern "C" int wyd_get_scene_type()
{
	if (g_pCurrentScene)
		return static_cast<int>(g_pCurrentScene->GetSceneType());
	return static_cast<int>(g_wasmStateSceneType);
}

extern "C" int wyd_state_is_placeholder()
{
	return g_wasmStateIsPlaceholder ? 1 : 0;
}

extern "C" const char* wyd_get_state_debug_label()
{
	return g_wasmStateDebugLabel;
}

extern "C" const char* wyd_get_state_name(int state)
{
	if (state < static_cast<int>(ObjectManager::TM_GAME_STATE::TM_NONE_STATE) ||
		state > static_cast<int>(ObjectManager::TM_GAME_STATE::TM_FIELD2_STATE))
	{
		return "Unknown";
	}
	return WasmStateName(static_cast<ObjectManager::TM_GAME_STATE>(state));
}

// TMSrv lives in a second WASM module and has its own address space.
// Copy wire data here before dispatch; game handlers may mutate the packet.
static_assert(sizeof(STRUCT_MOB) == 1040, "TMSrv character layout mismatch");
alignas(16) static char soloInput[8192];
extern "C" char* wyd_solo_input() { return soloInput; }

extern "C" int wyd_solo_enter()
{
    auto* manager = g_pObjectManager;
    if (!manager) return 0;
    auto& actor = manager->m_stMobData;
    std::memcpy(&actor, soloInput, sizeof(actor));
    if (!actor.MobName[0] || !actor.HomeTownX || !actor.HomeTownY) return 0;
    manager->m_cCharacterSlot = 0;
    manager->m_dwCharID = 1;
    manager->m_nServerGroupIndex = manager->m_nServerIndex = 0;
    manager->m_usWarGuild = 0xffff;
    manager->m_usAllyGuild = 0;
    std::memset(manager->m_cShortSkill, -1, sizeof(manager->m_cShortSkill));
    std::memcpy(manager->m_cShortSkill, actor.ShortSkill, sizeof(actor.ShortSkill));
    std::memcpy(manager->m_cShortSkill + 4, soloInput + sizeof(actor), 16);
    auto& selection = manager->m_stSelCharData;
    std::memcpy(selection.MobName[0], actor.MobName, sizeof(actor.MobName));
    selection.HomeTownX[0] = actor.HomeTownX;
    selection.HomeTownY[0] = actor.HomeTownY;
    selection.Score[0] = actor.CurrentScore;
    std::memcpy(selection.Equip[0], actor.Equip, sizeof(actor.Equip));
    selection.Coin[0] = actor.Coin;
    return 1;
}

// The client also checks the trans tier and Soul skill locally during drag/drop.
extern "C" int wyd_solo_item(int bag, int index, int target)
{
    if (!g_pObjectManager || index < 0 || index >= (bag ? 30 : 16)) return 0;
    auto& actor = g_pObjectManager->m_stMobData;
    auto& item = bag ? actor.Carry[index] : actor.Equip[index];
    if (target >= 0 && (target >= 16 || !BASE_CanEquip(&item, &actor.CurrentScore, target,
        actor.Equip[0].sIndex, actor.Equip, actor.Equip[0].sIndex, actor.HasSoulSkill()))) return -1;
    return item.sIndex;
}

extern "C" int wyd_solo_receive(int size)
{
    if (!g_pObjectManager || size < (int)sizeof(MSG_STANDARD) || size > (int)sizeof(soloInput)) return 0;
    auto* header = reinterpret_cast<MSG_STANDARD*>(soloInput);
    if (header->Size != size) return 0;
    std::memset(soloInput + size, 0, sizeof(soloInput) - size);
    g_pObjectManager->OnPacketEvent(header->Type, soloInput);
    return 1;
}

// Expose the same camera coordinates as Lab for repeatable browser captures.
extern "C" void wyd_solo_camera(float heading, float pitch, float distance)
{
    auto* camera = g_pObjectManager ? g_pObjectManager->m_pCamera : nullptr;
    if (!camera || distance < 3 || distance > 24 || pitch < -1.5f || pitch > 0.1f) return;
    camera->m_dwSetTime = 0;
    camera->m_nEarthLevel = 0;
    camera->m_fBackHorizonAngle = camera->m_fHorizonAngle = heading;
    camera->m_fBackVerticalAngle = camera->m_fVerticalAngle = pitch;
    camera->m_fLastSightLength = camera->m_fWantLength = camera->m_fSightLength = distance;
    camera->m_AutoSumLen = camera->m_AutoSumLenOutline = 0.0f;
}

extern "C" void wyd_set_field_mode(int mode)
{
	g_wasmFieldMode = mode == 0 ? 0 : 1;
}

extern "C" int wyd_get_field_mode()
{
	return g_wasmFieldMode;
}

extern "C" int wyd_field_debug_fixture_used()
{
	return g_wasmFieldDebugFixtureUsed ? 1 : 0;
}

extern "C" int wyd_field_initialized()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD ? 1 : 0;
}

extern "C" int wyd_field_has_ground()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pGround ? 1 : 0;
}

extern "C" int wyd_field_has_my_human()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman ? 1 : 0;
}

extern "C" int wyd_field_critical_error()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD ? g_pCurrentScene->m_bCriticalError : 0;
}

extern "C" int wyd_field_message_box_visible()
{
	return g_pCurrentScene &&
		g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD &&
		g_pCurrentScene->m_pMessageBox ?
		g_pCurrentScene->m_pMessageBox->IsVisible() :
		0;
}

extern "C" unsigned int wyd_field_message_box_message()
{
	return g_pCurrentScene &&
		g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD &&
		g_pCurrentScene->m_pMessageBox ?
		g_pCurrentScene->m_pMessageBox->GetMessageA() :
		0;
}

extern "C" int wyd_field_map_x()
{
	return g_pObjectManager ? static_cast<int>(g_pObjectManager->m_stMobData.HomeTownX) >> 7 : -1;
}

extern "C" int wyd_field_map_y()
{
	return g_pObjectManager ? static_cast<int>(g_pObjectManager->m_stMobData.HomeTownY) >> 7 : -1;
}

extern "C" float wyd_field_myhuman_x()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_vecPosition.x
		: 0.0f;
}

extern "C" float wyd_field_myhuman_y()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_vecPosition.y
		: 0.0f;
}

extern "C" unsigned int wyd_field_myhuman_id()
{
	TMHuman* human = WasmFieldMyHuman();
	return human ? human->m_dwID : 0;
}

extern "C" const char* wyd_field_myhuman_name()
{
	TMHuman* human = WasmFieldMyHuman();
	return human ? human->m_szName : "";
}

extern "C" int wyd_field_myhuman_hp()
{
	return WasmObservedHumanHp(WasmFieldMyHuman());
}

extern "C" int wyd_field_myhuman_max_hp()
{
	return WasmObservedHumanMaxHp(WasmFieldMyHuman());
}

extern "C" int wyd_field_myhuman_class_id()
{
	TMHuman* human = WasmFieldMyHuman();
	return human ? human->m_nClass : -1;
}

extern "C" unsigned int wyd_field_myhuman_attack_dest_id()
{
	TMHuman* human = WasmFieldMyHuman();
	return human ? human->m_nAttackDestID : 0;
}

extern "C" int wyd_field_myhuman_title_progress_visible()
{
	return WasmTitleProgressVisible(WasmFieldMyHuman());
}

extern "C" unsigned int wyd_field_mouse_over_human_id()
{
	return g_pCurrentScene &&
		g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD &&
		g_pCurrentScene->m_pMouseOverHuman ?
		g_pCurrentScene->m_pMouseOverHuman->m_dwID :
		0;
}

extern "C" int wyd_field_visible_human_count()
{
	WasmRefreshVisibleHumans();
	return g_wasmFieldVisibleHumanCount;
}

extern "C" int wyd_field_visible_human_total()
{
	return g_wasmFieldVisibleHumanTotal;
}

extern "C" int wyd_field_visible_human_limit()
{
	return kWasmFieldVisibleHumanLimit;
}

extern "C" unsigned int wyd_field_visible_human_id(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].id :
		0;
}

extern "C" float wyd_field_visible_human_x(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].x :
		0.0f;
}

extern "C" float wyd_field_visible_human_y(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].y :
		0.0f;
}

extern "C" int wyd_field_visible_human_hp(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].hp :
		0;
}

extern "C" int wyd_field_visible_human_max_hp(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].maxHp :
		0;
}

extern "C" int wyd_field_visible_human_motion(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].motion :
		-1;
}

extern "C" int wyd_field_visible_human_class_id(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].classId :
		-1;
}

extern "C" int wyd_field_visible_human_title_progress_visible(int index)
{
	return index >= 0 && index < g_wasmFieldVisibleHumanCount ?
		g_wasmFieldVisibleHumans[index].titleProgressVisible :
		0;
}

extern "C" int wyd_field_myhuman_motion()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? static_cast<int>(g_pCurrentScene->m_pMyHuman->m_eMotion)
		: -1;
}

extern "C" int wyd_field_myhuman_sent_motion()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? static_cast<int>(g_pCurrentScene->m_pMyHuman->m_SendeMotion)
		: -1;
}

extern "C" int wyd_field_myhuman_moving()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pMyHuman)
		return 0;
	auto pScene = static_cast<TMFieldScene*>(g_pCurrentScene);
	return pScene->m_bMoveing || g_pCurrentScene->m_pMyHuman->m_bMoveing ? 1 : 0;
}

extern "C" float wyd_field_myhuman_progress_rate()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_fProgressRate
		: 0.0f;
}

extern "C" int wyd_field_myhuman_last_route_index()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_nLastRouteIndex
		: -1;
}

extern "C" int wyd_field_myhuman_max_route_index()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_nMaxRouteIndex
		: -1;
}

extern "C" int wyd_field_myhuman_target_x()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_vecTargetPos.x
		: 0;
}

extern "C" int wyd_field_myhuman_target_y()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_vecTargetPos.y
		: 0;
}

extern "C" float wyd_field_myhuman_move_to_x()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_vecMoveToPos.x
		: 0.0f;
}

extern "C" float wyd_field_myhuman_move_to_y()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD && g_pCurrentScene->m_pMyHuman
		? g_pCurrentScene->m_pMyHuman->m_vecMoveToPos.y
		: 0.0f;
}

extern "C" int wyd_field_pick_at(int x, int y)
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCursor)
	{
		g_wasmLastFieldPickX = 0.0f;
		g_wasmLastFieldPickY = -10000.0f;
		g_wasmLastFieldPickZ = 0.0f;
		g_wasmLastFieldPickValid = 0;
		return 0;
	}

	g_pCursor->SetPosition(x, y);
	D3DXVECTOR3 pick = g_pCurrentScene->GroundGetPickPos();
	g_wasmLastFieldPickX = pick.x;
	g_wasmLastFieldPickY = pick.y;
	g_wasmLastFieldPickZ = pick.z;
	g_wasmLastFieldPickValid = pick.y > -5000.0f ? 1 : 0;
	return g_wasmLastFieldPickValid;
}

extern "C" int wyd_field_last_pick_valid()
{
	return g_wasmLastFieldPickValid;
}

extern "C" float wyd_field_last_pick_x()
{
	return g_wasmLastFieldPickX;
}

extern "C" float wyd_field_last_pick_y()
{
	return g_wasmLastFieldPickY;
}

extern "C" float wyd_field_last_pick_z()
{
	return g_wasmLastFieldPickZ;
}

extern "C" int wyd_field_ground_mask_at(int x, int y)
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround)
		return -9999;

	return g_pCurrentScene->GroundGetMask(TMVector2(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f));
}

extern "C" float wyd_field_ground_height_at(int x, int y)
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround)
		return 0.0f;

	return g_pCurrentScene->GroundGetHeight(TMVector2(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f));
}

extern "C" int wyd_field_ground_water_at(int x, int y)
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround)
		return -1;

	float waterHeight = 0.0f;
	return g_pCurrentScene->GroundIsInWater2(TMVector2(static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f), &waterHeight);
}

extern "C" int wyd_field_weather_active()
{
	return g_pCurrentScene && g_pCurrentScene->GetSceneType() == ESCENE_TYPE::ESCENE_FIELD ? g_nWeather : -1;
}

extern "C" int wyd_field_rain_visible()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD)
		return 0;
	auto pScene = static_cast<TMFieldScene*>(g_pCurrentScene);
	return pScene->m_pRain && pScene->m_pRain->m_bVisible ? 1 : 0;
}

extern "C" int wyd_field_snow_visible()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD)
		return 0;
	auto pScene = static_cast<TMFieldScene*>(g_pCurrentScene);
	return pScene->m_pSnow && pScene->m_pSnow->m_bVisible ? 1 : 0;
}

extern "C" int wyd_field_snow2_visible()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD)
		return 0;
	auto pScene = static_cast<TMFieldScene*>(g_pCurrentScene);
	return pScene->m_pSnow2 && pScene->m_pSnow2->m_bVisible ? 1 : 0;
}

extern "C" float wyd_field_ground_height_under_player()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	return g_pCurrentScene->GroundGetHeight(TMVector2(
		g_pCurrentScene->m_pMyHuman->m_vecPosition.x,
		g_pCurrentScene->m_pMyHuman->m_vecPosition.y));
}

extern "C" float wyd_field_myhuman_height()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	return g_pCurrentScene->m_pMyHuman->m_fHeight;
}

extern "C" float wyd_field_myhuman_want_height()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	return g_pCurrentScene->m_pMyHuman->m_fWantHeight;
}

extern "C" int wyd_field_ground_mask_under_player()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCurrentScene->m_pMyHuman)
		return -9999;

	return g_pCurrentScene->GroundGetMask(TMVector2(
		g_pCurrentScene->m_pMyHuman->m_vecPosition.x,
		g_pCurrentScene->m_pMyHuman->m_vecPosition.y));
}

extern "C" float wyd_field_myhuman_height_delta()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	float groundHeight = g_pCurrentScene->GroundGetHeight(TMVector2(
		g_pCurrentScene->m_pMyHuman->m_vecPosition.x,
		g_pCurrentScene->m_pMyHuman->m_vecPosition.y));

	if (groundHeight <= -9000.0f)
		return -9999.0f;

	return g_pCurrentScene->m_pMyHuman->m_fHeight - groundHeight;
}

extern "C" float wyd_field_ground_normal_under_player_x()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	TMGround* pGround = g_pCurrentScene->m_pGround;
	int nTileX = static_cast<int>((g_pCurrentScene->m_pMyHuman->m_vecPosition.x - pGround->m_vecOffset.x) / 2.0f);
	int nTileY = static_cast<int>((g_pCurrentScene->m_pMyHuman->m_vecPosition.y - pGround->m_vecOffset.y) / 2.0f);

	if (nTileX < 0 || nTileX > 64 || nTileY < 0 || nTileY > 64)
		return -9999.0f;

	TMVector3 normal = pGround->GetNormalInGround(nTileX, nTileY);
	return normal.x;
}

extern "C" float wyd_field_ground_normal_under_player_y()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	TMGround* pGround = g_pCurrentScene->m_pGround;
	int nTileX = static_cast<int>((g_pCurrentScene->m_pMyHuman->m_vecPosition.x - pGround->m_vecOffset.x) / 2.0f);
	int nTileY = static_cast<int>((g_pCurrentScene->m_pMyHuman->m_vecPosition.y - pGround->m_vecOffset.y) / 2.0f);

	if (nTileX < 0 || nTileX > 64 || nTileY < 0 || nTileY > 64)
		return -9999.0f;

	TMVector3 normal = pGround->GetNormalInGround(nTileX, nTileY);
	return normal.y;
}

extern "C" float wyd_field_ground_normal_under_player_z()
{
	if (!g_pCurrentScene || g_pCurrentScene->GetSceneType() != ESCENE_TYPE::ESCENE_FIELD || !g_pCurrentScene->m_pGround || !g_pCurrentScene->m_pMyHuman)
		return -9999.0f;

	TMGround* pGround = g_pCurrentScene->m_pGround;
	int nTileX = static_cast<int>((g_pCurrentScene->m_pMyHuman->m_vecPosition.x - pGround->m_vecOffset.x) / 2.0f);
	int nTileY = static_cast<int>((g_pCurrentScene->m_pMyHuman->m_vecPosition.y - pGround->m_vecOffset.y) / 2.0f);

	if (nTileX < 0 || nTileX > 64 || nTileY < 0 || nTileY > 64)
		return -9999.0f;

	TMVector3 normal = pGround->GetNormalInGround(nTileX, nTileY);
	return normal.z;
}

#endif

ObjectManager::ObjectManager()
{
	m_pRoot = nullptr;
	m_pCamera = nullptr;
	m_bInsideCleanUp = 0;

	g_pApp->SetObjectManager(this);

	InitResourceList();
	InitAniSoundTable();

	m_pTargetObject = nullptr;

	m_pRoot = new TreeNode(0);
	m_pCamera = new TMCamera();

	m_pRoot->AddChild(m_pCamera);
	g_pCurrentScene = nullptr;

	m_eCurrentState = TM_GAME_STATE::TM_NONE_STATE;
	m_nServerGroupIndex = -1;
	m_nServerIndex = -1;
	m_bBilling = 0;
	m_nTax = 0;
	m_nAuto = 0;
	m_nFakeExp = 0;
	m_cCharacterSlot = -1;
	m_cSelectShortSkill = 0;

	memset(&m_stSelCharData, 0, sizeof(m_stSelCharData));
	memset(m_stItemCargo, 0, sizeof(m_stItemCargo));
	memset(&m_stMobData, 0, sizeof(m_stMobData));
	memset(m_stCapsuleInfo, 0, sizeof(m_stCapsuleInfo));
	memset(m_strGuildName, 0, sizeof(m_strGuildName));

	for (int i = 0; i < 20; ++i)
		m_cShortSkill[i] = -1;

	m_bCleanUp = 0;
	m_bVisualControl = 1;
	m_bTvControl = 0;
	for (int ia = 0; ia < 4; ++ia)
		m_cAvatar[ia] = 0;

	for (int ib = 0; ib < 64; ++ib)
	{
		memset(m_stPlayTime[ib].strAccount, 0, sizeof(m_stPlayTime[ib].strAccount));
		m_stPlayTime[ib].nServer = 0;
		m_stPlayTime[ib].nYear = 0;
		m_stPlayTime[ib].nMonth = 0;
		m_stPlayTime[ib].nDay = 0;
		m_stPlayTime[ib].nHour = 0;
		m_stPlayTime[ib].nMinute = 0;
		m_stPlayTime[ib].nPlayTime = 0;
	}

	m_bPlayTime = 0;
}

ObjectManager::~ObjectManager()
{
	// Retired scenes must be destroyed while the active scene is still valid:
	// derived destructors intentionally inspect the published destination.
	if (!m_PreviousScenes.empty())
		CleanUp();

	// m_pRoot owns every active or retired scene.  Scene destructors call
	// CleanUp(), so suppress re-entry while the complete tree is going away.
	m_bInsideCleanUp = 1;
	SAFE_DELETE(m_pRoot);
	g_pCurrentScene = nullptr;
}

void ObjectManager::Finalize()
{
	;
}

void ObjectManager::OnPacketEvent(unsigned int dwCode, char* buf)
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;
	
	if (g_pCurrentScene != nullptr)
	{
		if (g_pCurrentScene->m_eSceneType == ESCENE_TYPE::ESCENE_SELCHAR && buf != nullptr)
		{
			MSG_SendItem* pMsg = (MSG_SendItem*)buf;
			if (pMsg->Header.Type == MSG_SendItem_Opcode)
			{
				if (pMsg->DestType == 2)
					memcpy(&m_stItemCargo[pMsg->DestPos], &pMsg->Item, sizeof(pMsg->Item));

				return;
			}
		}

		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				if (pCurrentNode->OnPacketEvent(dwCode, buf) == 1)
					break;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::OnMouseEvent(unsigned int dwFlags, unsigned int wParam, int nX, int nY)
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				if (pCurrentNode->OnMouseEvent(dwFlags, wParam, nX, nY) == 1)
					break;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::OnKeyDownEvent(unsigned int nKeyCode)
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				if (pCurrentNode->OnKeyDownEvent(nKeyCode) == 1)
					break;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::OnKeyUpEvent(unsigned int nKeyCode)
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				if (pCurrentNode->OnKeyUpEvent(nKeyCode) == 1)
					break;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::OnCharEvent(char nCharCode, int lParam)
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				if (pCurrentNode->OnCharEvent(nCharCode, lParam) == 1)
					break;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::OnChangeIME()
{
	if (g_pCurrentScene != nullptr)
	{
		if (g_pCurrentScene->OnChangeIME())
		{
			g_pApp->GetEventTranslator()->SetIMEAlphaNumeric();
		}
	}
}

void ObjectManager::OnIMEEvent(char* ipComposeString)
{
	if (g_pCurrentScene != nullptr)
		g_pCurrentScene->OnIMEEvent(ipComposeString);
}

void ObjectManager::OnDataEvent(unsigned int wParam, int lParam)
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				if (pCurrentNode->OnDataEvent(wParam, lParam) == 1)
					break;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::FrameMove(unsigned int dwServerTime)
{
	if (g_pCurrentScene != nullptr)
	{
		g_objectnumber = 0;
		TreeNode* pCurrentNode = g_pCurrentScene;
		TreeNode* pRootNode = g_pCurrentScene;

		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				int res = pCurrentNode->FrameMove(dwServerTime);
				++g_objectnumber;

				if (res != 0 && pCurrentNode->m_pDown != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}
			else
				m_bCleanUp = 1;		

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);

		if (g_pDevice->m_bShowEffects)
			EffectFrameMove(g_pCurrentScene->m_pEffectContainer, dwServerTime);

		if (g_nUpdateGuildName >= 0)
			--g_nUpdateGuildName;
	}
}

void ObjectManager::EffectFrameMove(TreeNode* pNode, unsigned int dwServerTime)
{
	g_effectnumber = 0;
	g_totaleffect = 0;
	TreeNode* pCurrentNode = pNode;

	if (pNode != nullptr)
	{
		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				++g_effectnumber;
				++g_totaleffect;

				if (pCurrentNode->m_pDown != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}
			else
				++g_totaleffect;
			
			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pNode && pCurrentNode != nullptr);
	}
}

TMScene* ObjectManager::GetNodeByID(unsigned int dwID)
{
	if (dwID == 0)
		return 0;

	TMScene* pCurrentNode = g_pCurrentScene;

	if (pCurrentNode == nullptr)
		return nullptr;

	do
	{
		if (!pCurrentNode->m_cDeleted)
		{
			if (pCurrentNode->m_dwID == dwID)
				return pCurrentNode;

			if (pCurrentNode->m_pDown != nullptr)
			{
				pCurrentNode = static_cast<TMScene*>(pCurrentNode->m_pDown);
				continue;
			}
		}

		do
		{
			if (pCurrentNode->m_pNextLink != nullptr)
			{
				pCurrentNode = static_cast<TMScene*>(pCurrentNode->m_pNextLink);
				break;
			}

			pCurrentNode = static_cast<TMScene*>(pCurrentNode->m_pTop);
		} while (pCurrentNode != g_pCurrentScene && pCurrentNode != nullptr);
	} while (pCurrentNode != g_pCurrentScene && pCurrentNode != nullptr);

	return nullptr;
}

TMHuman* ObjectManager::GetHumanByID(unsigned int dwID)
{
	if (dwID == 0)
		return 0;

	TreeNode* pCurrentNode = g_pCurrentScene->m_pHumanContainer;
	TreeNode* pRootNode = pCurrentNode;

	if (pCurrentNode == nullptr)
		return 0;

	do
	{
		if (!pCurrentNode->m_cDeleted)
		{
			if (pCurrentNode->m_dwID == dwID)
				return static_cast<TMHuman*>(pCurrentNode);

			if (pCurrentNode->m_pDown != nullptr)
			{
				pCurrentNode = pCurrentNode->m_pDown;
				continue;
			}
		}

		do
		{
			if (pCurrentNode->m_pNextLink != nullptr)
			{
				pCurrentNode = pCurrentNode->m_pNextLink;
				break;
			}

			pCurrentNode = pCurrentNode->m_pTop;
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);

	return nullptr;
}

TMItem* ObjectManager::GetItemByID(unsigned int dwID)
{
	if (dwID == 0)
		return 0;

	TreeNode* pCurrentNode = g_pCurrentScene->m_pItemContainer;
	TreeNode* pRootNode = pCurrentNode;

	if (pCurrentNode == nullptr)
		return 0;

	do
	{
		if (!pCurrentNode->m_cDeleted)
		{
			if (pCurrentNode->m_dwID == dwID)
				return static_cast<TMItem*>(pCurrentNode);

			if (pCurrentNode->m_pDown != nullptr)
			{
				pCurrentNode = pCurrentNode->m_pDown;
				continue;
			}
		}

		do
		{
			if (pCurrentNode->m_pNextLink != nullptr)
			{
				pCurrentNode = pCurrentNode->m_pNextLink;
				break;
			}

			pCurrentNode = pCurrentNode->m_pTop;
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);

	return nullptr;
}

void ObjectManager::RestoreDeviceObjects()
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			pCurrentNode->RestoreDeviceObjects();

			if (pCurrentNode->m_pDown)
			{
				pCurrentNode = pCurrentNode->m_pDown;
				continue;
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::InvalidateDeviceObjects()
{
	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = g_pCurrentScene;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			pCurrentNode->InvalidateDeviceObjects();

			if (pCurrentNode->m_pDown)
			{
				pCurrentNode = pCurrentNode->m_pDown;
				continue;
			}

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}
}

void ObjectManager::RenderControl()
{
	if (m_bVisualControl != 0 && g_pCurrentScene != nullptr && g_pCurrentScene->m_pControlContainer != nullptr)
	{
		g_pDevice->SetMatrixForUI();
		g_pDevice->SetTexture(0, nullptr);
		g_pDevice->SetTexture(1, nullptr);
		g_pDevice->SetTexture(2, nullptr);

		stGeomList* pList = g_pCurrentScene->m_pControlContainer->m_pDrawControl;

		g_pDevice->SetRenderState(D3DRENDERSTATETYPE::D3DRS_ZENABLE, 0);
		for (int i = 0; i < MAX_DRAW_CONTROL; ++i)
		{
			if (pList[i].pHeadGeom == nullptr)
				continue;

			GeomControl* pControl = pList[i].pHeadGeom;
			GeomControl* pNext = pControl->m_pNextGeom;

			while (pControl != nullptr)
			{
				g_pDevice->SetRenderState(D3DRS_FOGENABLE, 0);
				g_pDevice->RenderGeomControl(pControl);

				pNext = pControl->m_pNextGeom;
				pControl->m_pNextGeom = nullptr;
				pControl = pNext;
			}

			pList[i].pHeadGeom = nullptr;
			pList[i].pTailGeom = nullptr;
		}
		g_pDevice->SetRenderState(D3DRS_ZENABLE, 1);
	}
}

void ObjectManager::RenderObject()
{
#if defined(OPENWYD_LAB)
	if (OpenWydLabIsIsolated() &&
		g_pCurrentScene != nullptr &&
		g_pCurrentScene->m_pHumanContainer != nullptr)
	{
		OpenWydLabRenderSubtree(g_pCurrentScene->m_pHumanContainer);
		// Character-owned familiars and attack visuals live in the official
		// effect container, not under the human node. Keep those real effects in
		// isolated captures while still omitting terrain and UI.
		OpenWydLabRenderSubtree(g_pCurrentScene->m_pEffectContainer);
		return;
	}
#endif
	if (g_pCurrentScene != nullptr)
	{
		TreeNode* pCurrentNode = g_pCurrentScene;
		TreeNode* pRootNode = pCurrentNode;

		do
		{
			if (!pCurrentNode->m_cDeleted)
			{
				int ret = pCurrentNode->Render();

				if (ret != 0 && pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}			

			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
	}	
}

void ObjectManager::RenderTargetObject(float fHeight)
{
	if (m_pTargetObject != nullptr)
	{
		if (SUCCEEDED(g_pDevice->m_pd3dDevice->Clear(0, nullptr, 3, 0, 1.0f, 0)))
		{
			float fAng = 0.0f;
			if (fHeight < 1.0f)
				fAng = 1.0f;

			D3DXVECTOR3 vecLookAt(m_pTargetObject->m_vecPosition.x - 0.1f + (fAng * 0.15f),
				((m_pTargetObject->m_fHeight + fHeight) + fHeight) + fAng,
				m_pTargetObject->m_vecPosition.y);

			D3DXVECTOR3 vecCam(
				cosf((m_pTargetObject->m_fAngle + D3DXToRadian(180)) + (((fAng * D3DXToRadian(180)) * 3.0f) / 4.0f)) * 1.2f,
				0.2f,
				sinf((m_pTargetObject->m_fAngle + D3DXToRadian(180)) + (((fAng * D3DXToRadian(180)) * 3.0f) / 4.0f)) * 1.2f);

			vecCam = vecCam + vecLookAt;

			D3DXMATRIX matViewTemp;
			matViewTemp = g_pDevice->m_matView;

			D3DXMATRIX matView;
			D3DXVECTOR3 upVector(0.0f, 1.0f, 0.0f);
			D3DXMatrixLookAtLH(&g_pDevice->m_matView, &vecCam, &vecLookAt, &upVector);
			g_pDevice->m_pd3dDevice->SetTransform(D3DTS_VIEW, &g_pDevice->m_matView);
			m_pTargetObject->Render();
			g_pDevice->m_matView = matViewTemp;
			g_pDevice->m_pd3dDevice->SetTransform(D3DTS_VIEW, &matViewTemp); // sync bridge state
		}
	}
}

void ObjectManager::SetCurrentState(TM_GAME_STATE ieNewState)
{
	const TM_GAME_STATE ePreviousState = m_eCurrentState;
	TMScene* const pPreviousCurrentScene = g_pCurrentScene;
	SCursor* const pPreviousCursor = g_pCursor;
	const int bPreviousCleanUp = m_bCleanUp;
	const size_t nPreviousSceneCount = m_PreviousScenes.size();

#if defined(__EMSCRIPTEN__)
	WasmStateLogValue("[obj:set-state] request=", static_cast<int>(ieNewState));

	if (g_pDevice && !g_pDevice->m_bLoadMeshManager)
	{
		m_eCurrentState = ieNewState;
		g_wasmDeferredStateRequested = true;
		WasmStateLog("[obj:set-state] deferred until mesh manager is ready");
		return;
	}

	if (m_eCurrentState == ieNewState &&
		ieNewState != TM_GAME_STATE::TM_FIELD2_STATE &&
		g_pCurrentScene != nullptr)
		return;

	m_eCurrentState = ieNewState;
#else
	// FIELD2 is an intentional reload of an already active Field, so it must
	// bypass the normal same-state early return while still reaching the
	// FIELD2 factory below.
	if (m_eCurrentState == ieNewState &&
		ieNewState != TM_GAME_STATE::TM_FIELD2_STATE)
		return;

	m_eCurrentState = ieNewState;
#endif

	if (m_pCamera)
		m_pCamera->InitCamera();
#if defined(__EMSCRIPTEN__)
	else
		WasmStateLog("[obj:set-state] camera null");
#endif

	TMScene* pScene = nullptr;
#if defined(__EMSCRIPTEN__)
	bool bWasmPlaceholderScene = false;
#endif

	switch (m_eCurrentState)
	{
	case TM_GAME_STATE::TM_FIELD_STATE:
#if defined(__EMSCRIPTEN__)
		if (g_wasmFieldMode == 0)
		{
			WasmStateLog("[obj:set-state] new wasm debug field placeholder scene");
			pScene = WasmCreateDebugScene(m_eCurrentState);
			bWasmPlaceholderScene = true;
		}
		else
		{
			WasmStateLog("[obj:set-state] new real TMFieldScene");
			pScene = WasmCreateFieldScene(this);
		}
#else
		pScene = new TMFieldScene();
#endif
		break;
	case TM_GAME_STATE::TM_FIELD2_STATE:
#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] new real TMFieldScene for Field2");
		pScene = WasmCreateFieldScene(this);
#else
		pScene = new TMFieldScene();
#endif
		break;
	case TM_GAME_STATE::TM_SELECTCHAR_STATE:
#if defined(__EMSCRIPTEN__)
		if (g_wasmDirectStateRequest || !g_pSocketManager || !g_pSocketManager->Sock)
		{
			WasmStateLog("[obj:set-state] new direct-navigation TMSelectCharScene");
			pScene = new TMWasmDirectSelectCharScene();
		}
		else
		{
			WasmStateLog("[obj:set-state] new TMSelectCharScene");
			pScene = new TMSelectCharScene();
		}
#else
		pScene = new TMSelectCharScene();
#endif
		break;
	case TM_GAME_STATE::TM_CREATECHAR_STATE:
#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] new TMSelectCharScene create mode");
		pScene = new TMWasmCreateCharScene();
#endif
		break;
	case TM_GAME_STATE::TM_SELECTSERVER_STATE:
	{
#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] new TMSelectServerScene");
#endif
		pScene = new TMSelectServerScene();
		TMEffectBillBoard2* pEffect2 = new TMEffectBillBoard2(93, 20000, 1000.0f, 1000.0f, 1000.0f, 0.002f, 0);
		if (pEffect2)
		{
			pEffect2->m_efAlphaType = EEFFECT_ALPHATYPE::EF_BRIGHT;
			pEffect2->m_vecPosition = TMVector3(10.0f, 10.0f, 10.0f);
			pEffect2->m_vecPosition.y += 0.1f;
			pScene->m_pEffectContainer->AddChild(pEffect2);
		}
	}
	break;
	case TM_GAME_STATE::TM_DEMO_STATE:
#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] new real TMDemoScene");
		pScene = new TMDemoScene();
#else
		pScene = new TMDemoScene();
#endif
		break;
	default:
#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] new wasm debug placeholder scene");
		pScene = WasmCreateDebugScene(m_eCurrentState);
		bWasmPlaceholderScene = true;
#endif
		break;
	}

	if (pScene != nullptr)
	{
#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] SetCurrentScene");
#endif
		SetCurrentScene(pScene);
		if (g_pCursor)
			g_pCursor->SetStyle(ECursorStyle::TMC_CURSOR_HAND);

#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] InitializeScene begin");
#endif
		if (!pScene->InitializeScene())
		{
#if defined(__EMSCRIPTEN__)
			WasmStateLog("[obj:set-state] InitializeScene failed");
#endif
			// SetCurrentScene publishes the replacement so InitializeScene can
			// use the same globals as a normal scene.  If initialization fails,
			// restore the prior scene ownership, state and cursor instead of
			// leaving global pointers aimed at the failed allocation.
			const int bWasInsideCleanUp = m_bInsideCleanUp;
			m_bInsideCleanUp = 1;
			m_PreviousScenes.resize(nPreviousSceneCount);

			if (pPreviousCurrentScene)
				pPreviousCurrentScene->m_cDeleted = 0;

			g_pCurrentScene = pScene;
			pScene->m_cDeleted = 0;
			SAFE_DELETE(pScene);

			g_pCurrentScene = pPreviousCurrentScene;
			g_pCursor =
				pPreviousCurrentScene != nullptr &&
				pPreviousCurrentScene->m_pControlContainer != nullptr ?
				pPreviousCurrentScene->m_pControlContainer->m_pCursor :
				pPreviousCursor;
			m_eCurrentState = ePreviousState;
			m_bCleanUp = bPreviousCleanUp;
			m_bInsideCleanUp = bWasInsideCleanUp;

			MessageBox(g_pApp->m_hWnd, "Initialize Scene Fail.", "Error", MB_SYSTEMMODAL);
			PostMessage(g_pApp->m_hWnd, 16, 0, 0);
			return;
		}

#if defined(__EMSCRIPTEN__)
		WasmStateLog("[obj:set-state] InitializeScene ok");
		WasmRecordStateDebug(m_eCurrentState, pScene->GetSceneType(), bWasmPlaceholderScene);
#endif
		m_pRoot->AddChild(pScene);
	}
	else
	{
		m_eCurrentState = ePreviousState;
		MessageBox(g_pApp->m_hWnd, "Create Scene Fail.", "Error", MB_SYSTEMMODAL);
		PostMessage(g_pApp->m_hWnd, 16, 0, 0);
	}
}

void ObjectManager::SetCurrentScene(TMScene* pScene)
{
	TMScene* pPreviousScene = g_pCurrentScene;
	g_pCurrentScene = pScene;

	if (pPreviousScene != nullptr)
	{
		m_PreviousScenes.push_back(pPreviousScene);
		pPreviousScene->m_cDeleted = 1;
		g_pCurrentScene->m_pMessagePanel->m_pText->SetText(pPreviousScene->m_pMessagePanel->m_pText->GetText(), 0);
		g_pCurrentScene->m_pMessagePanel->m_pText2->SetText(pPreviousScene->m_pMessagePanel->m_pText2->GetText(), 0);

		g_pCurrentScene->m_pMessagePanel->m_bVisible = pPreviousScene->m_pMessagePanel->m_bVisible;
		g_pCurrentScene->m_pMessagePanel->m_dwOldServerTime = pPreviousScene->m_pMessagePanel->m_dwOldServerTime;
		g_pCurrentScene->m_pMessagePanel->m_dwLifeTime = pPreviousScene->m_pMessagePanel->m_dwLifeTime + 6000;

		DeleteObject(pPreviousScene);
	}
}

TMScene* ObjectManager::GetCurrentScene()
{
	return g_pCurrentScene;
}

void ObjectManager::DeleteObject(TreeNode* pNode)
{
	if (pNode == nullptr)
		return;

	pNode->m_cDeleted = 1;
	m_bCleanUp = 1;

	g_pCurrentScene->DeleteOwner((TMObject*)pNode);
}

void ObjectManager::DeleteObject(unsigned int dwID)
{
	TreeNode* pNode = GetNodeByID(dwID);

	if (pNode == nullptr)
		return;

	pNode->m_cDeleted = 1;
	m_bCleanUp = 1;
}

void ObjectManager::DisconnectEffectFromMob(TMHuman* pMob)
{
	if (pMob == nullptr)
		return;

	if (pMob->m_pParentScene->m_eSceneType == ESCENE_TYPE::ESCENE_FIELD)
	{
		TreeNode* pCurrentNode = pMob->m_pParentScene->m_pEffectContainer;
		TreeNode* pRootNode = pCurrentNode;

		if (pCurrentNode != nullptr)
		{
			do
			{
				if (pCurrentNode->m_pOwner == pMob)
					pCurrentNode->m_pOwner = nullptr;

				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}

				do
				{
					if (pCurrentNode->m_pNextLink != nullptr)
					{
						pCurrentNode = pCurrentNode->m_pNextLink;
						break;
					}

					pCurrentNode = pCurrentNode->m_pTop;
				} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		}
	}
}

int ObjectManager::InitResourceList()
{
	memset(m_ResourceList, 0, sizeof(m_ResourceList));
	FILE* fpBin = nullptr;
	fopen_s(&fpBin, "UI\\RC.bin", "rb");

	if (fpBin == nullptr)
		return 1;

	fread(m_ResourceList, sizeof(m_ResourceList), 1, fpBin);
	fclose(fpBin);
	return 0;
}

void ObjectManager::InitAniSoundTable()
{
	FILE* fp = nullptr;
	fopen_s(&fp, "AniSound4.txt", "rt");

	if (fp == nullptr)
		return;
	
	for (int ObjType = 0; ObjType < MAX_ANI_TYPE; ++ObjType)
	{
		char szDummy[128];
		int nObjType;
		fscanf(fp, "%s %d\n", szDummy, &nObjType);

		if (nObjType < 2)
		{
			for (int i = 0; i < MAX_ANI_MOTION; ++i)
			{
				fscanf(
					fp,
					"%s %d %d %d %d %d %d %d %d %d\n",
					szDummy,
					&g_MobAniTableEx[0][nObjType].dwAniTable[i],
					&g_MobAniTableEx[0][nObjType].dwSpeed[i],
					&g_MobAniTableEx[1][nObjType].dwAniTable[i],
					&g_MobAniTableEx[1][nObjType].dwSpeed[i],
					&g_MobAniTableEx[2][nObjType].dwAniTable[i],
					&g_MobAniTableEx[2][nObjType].dwSpeed[i],
					&g_MobAniTableEx[3][nObjType].dwAniTable[i],
					&g_MobAniTableEx[3][nObjType].dwSpeed[i],
					&g_MobAniTable[nObjType].dwSoundTable[i]);
				g_MobAniTable[nObjType].dwAniTable[i] = g_MobAniTableEx[0][nObjType].dwAniTable[i];
				g_MobAniTable[nObjType].dwSpeed[i] = g_MobAniTableEx[0][nObjType].dwSpeed[i];
			}
		}
		else
		{
			for (int j = 0; j < MAX_ANI_MOTION; ++j)
			{
				fscanf(
					fp,
					"%s %d %d %d\n",
					szDummy,
					&g_MobAniTable[nObjType].dwAniTable[j],
					&g_MobAniTable[nObjType].dwSpeed[j],
					&g_MobAniTable[nObjType].dwSoundTable[j]);
			}			
		}
	}

	fclose(fp);
}



TMCamera* ObjectManager::GetCamera()
{
	return m_pCamera;
}

void ObjectManager::CleanUp()
{
	if (m_bInsideCleanUp)
		return;

	m_bInsideCleanUp = 1;

	TreeNode* pCurrentNode = g_pCurrentScene;
	TreeNode* pRootNode = pCurrentNode;

	if (g_pCurrentScene != nullptr)
	{
		do
		{
			TreeNode* pTopNode = pCurrentNode->m_pTop;

			if (pCurrentNode->m_cDeleted)
			{
				SAFE_DELETE(pCurrentNode);
				pCurrentNode = pTopNode;
				continue;
			}
			else
			{
				if (pCurrentNode->m_pDown)
				{
					pCurrentNode = pCurrentNode->m_pDown;
					continue;
				}
			}
			do
			{
				if (pCurrentNode->m_pNextLink != nullptr)
				{
					pCurrentNode = pCurrentNode->m_pNextLink;
					break;
				}

				pCurrentNode = pCurrentNode->m_pTop;
			} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);
		} while (pCurrentNode != pRootNode && pCurrentNode != nullptr);

	}

	// More than one packet may replace a scene before NewApp reaches the
	// end-of-frame cleanup.  Keep every retired scene until this point instead
	// of overwriting a single pointer and leaking an earlier scene.
	std::vector<TMScene*> previousScenes;
	previousScenes.swap(m_PreviousScenes);
	for (TMScene* pPreviousScene : previousScenes)
		SAFE_DELETE(pPreviousScene);

	g_pCursor =
		g_pCurrentScene != nullptr &&
		g_pCurrentScene->m_pControlContainer != nullptr ?
		g_pCurrentScene->m_pControlContainer->m_pCursor :
		nullptr;
	m_bCleanUp = 0;
	m_bInsideCleanUp = 0;
}
