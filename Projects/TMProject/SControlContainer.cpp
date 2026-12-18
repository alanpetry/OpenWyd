#include "pch.h"
#include "TMFieldScene.h"
#include "SControlContainer.h"
#include "SControl.h"
#include "TMGlobal.h"

#if defined(__EMSCRIPTEN__)
namespace {
unsigned int g_wydLastControlEventID = 0;
unsigned int g_wydLastControlEventType = 0;
unsigned int g_wydControlEventCount = 0;
unsigned int g_wydLastMouseProcessedControlID = 0;
unsigned int g_wydLastMouseProcessedFlags = 0;
int g_wydLastMouseProcessedType = -1;
int g_wydLastMouseProcessedX = 0;
int g_wydLastMouseProcessedY = 0;

struct WydVisibleTextControl
{
	unsigned int id;
	int type;
	float x;
	float y;
	float width;
	float height;
	unsigned int color;
	char text[256];
};

constexpr unsigned int kWydVisibleTextControlCapacity = 512;
WydVisibleTextControl g_wydVisibleTextControls[kWydVisibleTextControlCapacity]{};
unsigned int g_wydVisibleTextControlCount = 0;

SControl* WydFindControl(unsigned int idwControlID)
{
	if (!g_pCurrentScene || !g_pCurrentScene->m_pControlContainer)
		return nullptr;

	return g_pCurrentScene->m_pControlContainer->FindControl(idwControlID);
}

float WydControlAbsX(SControl* pControl)
{
	float x = 0.0f;
	for (SControl* pNode = pControl; pNode != nullptr; pNode = static_cast<SControl*>(pNode->m_pTop))
		x += pNode->m_nPosX;
	return x;
}

float WydControlAbsY(SControl* pControl)
{
	float y = 0.0f;
	for (SControl* pNode = pControl; pNode != nullptr; pNode = static_cast<SControl*>(pNode->m_pTop))
		y += pNode->m_nPosY;
	return y;
}

bool WydControlIsEffectivelyVisible(SControl* pControl)
{
	for (SControl* pNode = pControl; pNode != nullptr; pNode = static_cast<SControl*>(pNode->m_pTop))
	{
		if (!pNode->m_bVisible)
			return false;
	}
	return pControl != nullptr;
}

void WydCollectVisibleTextControls(SControl* pControl)
{
	if (!pControl || g_wydVisibleTextControlCount >= kWydVisibleTextControlCapacity)
		return;

	if (WydControlIsEffectivelyVisible(pControl) &&
		(pControl->m_eCtrlType == CONTROL_TYPE::CTRL_TYPE_TEXT ||
		 pControl->m_eCtrlType == CONTROL_TYPE::CTRL_TYPE_EDITABLETEXT))
	{
		auto pText = static_cast<SText*>(pControl);
		auto& sample = g_wydVisibleTextControls[g_wydVisibleTextControlCount++];
		sample.id = pControl->m_dwControlID;
		sample.type = static_cast<int>(pControl->m_eCtrlType);
		sample.x = WydControlAbsX(pControl);
		sample.y = WydControlAbsY(pControl);
		sample.width = pControl->m_nWidth;
		sample.height = pControl->m_nHeight;
		sample.color = pText->m_GCText.dwColor;
		std::snprintf(sample.text, sizeof(sample.text), "%s", pText->m_GCText.strString);
	}

	for (TreeNode* pChild = pControl->m_pDown; pChild; pChild = pChild->m_pNextLink)
		WydCollectVisibleTextControls(static_cast<SControl*>(pChild));
}

const WydVisibleTextControl* WydVisibleTextControlAt(unsigned int index)
{
	return index < g_wydVisibleTextControlCount ? &g_wydVisibleTextControls[index] : nullptr;
}

void WydRefreshVisibleTextControls()
{
	g_wydVisibleTextControlCount = 0;
	if (!g_pCurrentScene || !g_pCurrentScene->m_pControlContainer)
		return;
	WydCollectVisibleTextControls(g_pCurrentScene->m_pControlContainer->m_pControlRoot);
}
} // namespace

extern "C" unsigned int wyd_control_last_event_id() { return g_wydLastControlEventID; }
extern "C" unsigned int wyd_control_last_event_type() { return g_wydLastControlEventType; }
extern "C" unsigned int wyd_control_event_count() { return g_wydControlEventCount; }
extern "C" unsigned int wyd_control_last_mouse_processed_id() { return g_wydLastMouseProcessedControlID; }
extern "C" unsigned int wyd_control_last_mouse_processed_flags() { return g_wydLastMouseProcessedFlags; }
extern "C" int wyd_control_last_mouse_processed_type() { return g_wydLastMouseProcessedType; }
extern "C" int wyd_control_last_mouse_processed_x() { return g_wydLastMouseProcessedX; }
extern "C" int wyd_control_last_mouse_processed_y() { return g_wydLastMouseProcessedY; }
extern "C" int wyd_control_exists(unsigned int idwControlID) { return WydFindControl(idwControlID) ? 1 : 0; }
extern "C" int wyd_control_visible(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return WydControlIsEffectivelyVisible(pControl) ? 1 : 0;
}
extern "C" int wyd_control_enabled(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? pControl->m_bEnable : 0;
}
extern "C" int wyd_control_select_enabled(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? pControl->m_bSelectEnable : 0;
}
extern "C" int wyd_control_selected(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	if (!pControl || pControl->m_eCtrlType != CONTROL_TYPE::CTRL_TYPE_BUTTON)
		return 0;
	return static_cast<SButton*>(pControl)->m_bSelected == 1 ? 1 : 0;
}
extern "C" int wyd_control_pressed(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	if (!pControl || pControl->m_eCtrlType != CONTROL_TYPE::CTRL_TYPE_BUTTON)
		return 0;
	return static_cast<SButton*>(pControl)->m_bPressed == 1 ? 1 : 0;
}
extern "C" int wyd_control_type(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? static_cast<int>(pControl->m_eCtrlType) : -1;
}
extern "C" float wyd_control_abs_x(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? WydControlAbsX(pControl) : -1.0f;
}
extern "C" float wyd_control_abs_y(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? WydControlAbsY(pControl) : -1.0f;
}
extern "C" float wyd_control_width(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? pControl->m_nWidth : 0.0f;
}
extern "C" float wyd_control_height(unsigned int idwControlID)
{
	SControl* pControl = WydFindControl(idwControlID);
	return pControl ? pControl->m_nHeight : 0.0f;
}
extern "C" unsigned int wyd_control_visible_text_count()
{
	WydRefreshVisibleTextControls();
	return g_wydVisibleTextControlCount;
}
extern "C" unsigned int wyd_control_visible_text_id(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->id : 0;
}
extern "C" int wyd_control_visible_text_type(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->type : -1;
}
extern "C" float wyd_control_visible_text_x(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->x : 0.0f;
}
extern "C" float wyd_control_visible_text_y(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->y : 0.0f;
}
extern "C" float wyd_control_visible_text_width(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->width : 0.0f;
}
extern "C" float wyd_control_visible_text_height(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->height : 0.0f;
}
extern "C" unsigned int wyd_control_visible_text_color(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->color : 0;
}
extern "C" const char* wyd_control_visible_text_value(unsigned int index)
{
	const auto sample = WydVisibleTextControlAt(index);
	return sample ? sample->text : "";
}
#endif

SControlContainer::SControlContainer(TMScene* pScene) 
	: TreeNode(0)
	, m_pScene(pScene)
{
	m_pFocusControl = nullptr;
	m_pPickedControl = nullptr;

	m_pCursor = new SCursor(0, g_pDevice->m_dwScreenWidth / 2.0f, g_pDevice->m_dwScreenHeight / 2.0f, 32.0f, 32.0f);
	m_pControlRoot = new SControl(0.0f, 0.0f, 0.0f, 0.0f);

	m_bCleanUp = 0;
	m_bInvisibleUI = 0;

	memset(m_pDrawControl, 0, sizeof m_pDrawControl);
	memset(m_pModalControl, 0, sizeof m_pModalControl);
}

SControlContainer::~SControlContainer()
{
	// Controls unregister their render geometry through g_pCurrentScene.
	// During a scene transition that global already names the destination,
	// while this container still belongs to the retired scene.  Limit the
	// ownership context switch to this UI teardown so derived scene
	// destructors continue to observe the official destination scene.
	TMScene* pPublishedScene = g_pCurrentScene;
	SCursor* pPublishedCursor = g_pCursor;
	SCursor* pOwnedCursor = m_pCursor;
	g_pCurrentScene = m_pScene;
	g_pCursor = pOwnedCursor;

	SAFE_DELETE(m_pControlRoot);
	SAFE_DELETE(m_pCursor);

	g_pCurrentScene = pPublishedScene;
	g_pCursor =
		pPublishedCursor != pOwnedCursor ?
		pPublishedCursor :
		nullptr;
}

int SControlContainer::OnMouseEvent(unsigned int dwFlags, unsigned int wParam, int nX, int nY)
{
	if (m_pCursor->m_bVisible)
		m_pCursor->OnMouseEvent(dwFlags, wParam, nX, nY);

	int ParentPosX{ 0 };
	int ParentPosY{ 0 };
	int bProcessed{ 0 };

	auto pCurrentControl = m_pControlRoot;
	auto pRootControl = m_pControlRoot;
	for (int i = 0; i < 8; ++i)
	{
		SControl* tmp = m_pModalControl[i];
		if (tmp != nullptr && tmp->m_bVisible == 1 && tmp->m_bModal == 1)
		{
			pCurrentControl = tmp;
			pRootControl = tmp;

			break;
		}
	}

	if (pCurrentControl == nullptr)
		return 1;

	int b{ 0 };
	int before{ 0 };
	do
	{
		if (!pCurrentControl->m_cDeleted && pCurrentControl->m_bVisible)
		{
			before = pCurrentControl->m_bFocused;

			int ret = pCurrentControl->OnMouseEvent(dwFlags, wParam, nX - ParentPosX, nY - ParentPosY);
#if defined(__EMSCRIPTEN__)
			if (ret == 1)
			{
				g_wydLastMouseProcessedControlID = pCurrentControl->m_dwControlID;
				g_wydLastMouseProcessedFlags = dwFlags;
				g_wydLastMouseProcessedType = static_cast<int>(pCurrentControl->m_eCtrlType);
				g_wydLastMouseProcessedX = nX - ParentPosX;
				g_wydLastMouseProcessedY = nY - ParentPosY;
			}
#endif
			if (pCurrentControl->m_bFocused && !before && ret == 1 && pCurrentControl->m_eCtrlType == CONTROL_TYPE::CTRL_TYPE_EDITABLETEXT)
				SetFocusedControl(pCurrentControl);

			if (ret == 1)
				bProcessed = 1;

			if (pCurrentControl->m_pDown)
			{
				ParentPosX += static_cast<int>(pCurrentControl->m_nPosX);
				ParentPosY += static_cast<int>(pCurrentControl->m_nPosY);

				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pDown);
				continue;
			}
		}

		do
		{
			if (pCurrentControl->m_pNextLink != nullptr)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pNextLink);
				break;
			}

			pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pTop);

			if (pCurrentControl == nullptr)
				break;

			ParentPosX -= static_cast<int>(pCurrentControl->m_nPosX);
			ParentPosY -= static_cast<int>(pCurrentControl->m_nPosY);
			++b;
		} while (pCurrentControl != pRootControl);
	} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);

	if (!bProcessed)
	{
		auto pPanel = g_pCurrentScene->m_pDescPanel;
		if (pPanel)
			pPanel->SetVisible(0);
	}

	return bProcessed;
}

int SControlContainer::OnKeyDownEvent(unsigned int iKeyCode)
{
	auto pCurrentControl = m_pControlRoot;
	auto pRootControl = m_pControlRoot;

	if (pCurrentControl == nullptr)
		return 0;

	do
	{
		if (!pCurrentControl->m_cDeleted && pCurrentControl->m_bVisible == 1)
		{
			if (pCurrentControl->OnKeyDownEvent(iKeyCode))
				return 1;

			if (pCurrentControl->m_pDown)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pDown);

				continue;
			}
		}

		do
		{
			if (pCurrentControl->m_pNextLink != nullptr)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pNextLink);
				break;
			}

			pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pTop);
		} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);
	} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);

	return 0;
}

int SControlContainer::OnKeyUpEvent(unsigned int iKeyCode)
{
	auto pCurrentControl = m_pControlRoot;
	auto pRootControl = m_pControlRoot;

	if (pCurrentControl == nullptr)
		return 0;

	do
	{
		if (!pCurrentControl->m_cDeleted && pCurrentControl->m_bVisible == 1)
		{
			if (pCurrentControl->OnKeyUpEvent(iKeyCode))
				return 1;

			if (pCurrentControl->m_pDown)
			{
				pCurrentControl =
					static_cast<SControl*>(pCurrentControl->m_pDown);

				continue;
			}
		}

		do
		{
			if (pCurrentControl->m_pNextLink != nullptr)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pNextLink);
				break;
			}

			pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pTop);
		} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);
	} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);

	return 0;
}

int SControlContainer::OnCharEvent(char iCharCode, int lParam)
{
	return m_pFocusControl == nullptr ? 0 : m_pFocusControl->OnCharEvent(iCharCode, lParam);
}

int SControlContainer::OnChangeIME()
{
	return m_pFocusControl == nullptr ? 0 : m_pFocusControl->OnChangeIME();
}

int SControlContainer::OnIMEEvent(char* ipComposeString)
{
	return m_pFocusControl == nullptr ? 0 : m_pFocusControl->OnIMEEvent(ipComposeString);
}

void SControlContainer::SetFocusedControl(SControl* pControl)
{
	if (g_nKeyType != 1 || pControl && pControl->m_eCtrlType == CONTROL_TYPE::CTRL_TYPE_EDITABLETEXT)
	{
		if (m_pFocusControl)
			m_pFocusControl->SetFocused(0);

		m_pFocusControl = pControl;

		if(m_pFocusControl)
			m_pFocusControl->SetFocused(1);

		TMScene* pScene = g_pCurrentScene;
		if (pScene)
		{
			if (m_pFocusControl != nullptr && m_pFocusControl->m_eCtrlType == CONTROL_TYPE::CTRL_TYPE_EDITABLETEXT)
			{
				pScene->m_pAlphaNative->SetVisible(1);
				g_pEventTranslator->UpdateCompositionPos();

				SPanel* panel = static_cast<SPanel*>(pScene->m_pControlContainer->FindControl(P_CHAT));
				if (panel && panel->m_bVisible && pScene->m_eSceneType == ESCENE_TYPE::ESCENE_FIELD)
					static_cast<TMFieldScene*>(pScene)->m_pChatSelectPanel->SetVisible(1);
			}
			else
			{
				pScene->m_pAlphaNative->SetVisible(0);

				if (pScene->m_eSceneType == ESCENE_TYPE::ESCENE_FIELD)
				{
					static_cast<TMFieldScene*>(pScene)->m_pChatSelectPanel->SetVisible(0);
					static_cast<TMFieldScene*>(pScene)->m_pChatListPanel->SetVisible(0);
				}

				pScene->m_pTextIMEDesc->SetVisible(0);
			}

			if (m_pFocusControl && m_pFocusControl->IsIMENative())
			{
				if (g_pEventTranslator)
					g_pEventTranslator->SetIMENative();
			}
			else if (g_pEventTranslator)
				g_pEventTranslator->SetIMEAlphaNumeric();
		}
	}
}

int SControlContainer::OnControlEvent(DWORD idwControlID, DWORD idwEvent)
{
#if defined(__EMSCRIPTEN__)
	g_wydLastControlEventID = idwControlID;
	g_wydLastControlEventType = idwEvent;
	++g_wydControlEventCount;
#endif
	return m_pScene ? m_pScene->OnControlEvent(idwControlID, idwEvent) : 0;
}

void SControlContainer::AddItem(SControl* pControl)
{
	m_pControlRoot->AddChild(pControl);
}

int SControlContainer::FrameMove(unsigned int dwServerTime)
{
	TMVector2 vParentPos{};
	auto pCurrentControl = m_pControlRoot;
	auto pRootControl = m_pControlRoot;
	int vControlLayer = 0;
	if (pCurrentControl == nullptr)
		return 1;

	if (m_bInvisibleUI == 1)
		return 1;

	do
	{
		if (!pCurrentControl->m_cDeleted)
		{
			if (pCurrentControl->m_bVisible == 1)
			{
				pCurrentControl->FrameMove2(m_pDrawControl, vParentPos, vControlLayer, 0);

				if (pCurrentControl->m_pDown)
				{
					vParentPos.x += pCurrentControl->m_nPosX;
					vParentPos.y += pCurrentControl->m_nPosY;
					++vControlLayer;

					pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pDown);
					continue;
				}
			}
		}
		else
			m_bCleanUp = 1;

		do
		{
			if (pCurrentControl->m_pNextLink != nullptr)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pNextLink);
				break;
			}

			pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pTop);
			vParentPos.x -= pCurrentControl->m_nPosX;
			vParentPos.y -= pCurrentControl->m_nPosY;
		} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);
	} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);

	if (m_pCursor->m_bVisible)
		m_pCursor->FrameMove2(m_pDrawControl, vParentPos, 29, 0);

	return 1;
}

SControl* SControlContainer::FindControl(unsigned int dwID)
{
	SControl* pCurrentControl = m_pControlRoot;
	SControl* pRootControl = m_pControlRoot;

	if (!pCurrentControl)
		return nullptr;

	do
	{
		if (!pCurrentControl->m_cDeleted)
		{
			if (pCurrentControl->GetControlID() == dwID)
				return pCurrentControl;

			if (pCurrentControl->m_pDown)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pDown);
				continue;
			}
		}

		do
		{
			if (pCurrentControl->m_pNextLink != nullptr)
			{
				pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pNextLink);
				break;
			}

			pCurrentControl = static_cast<SControl*>(pCurrentControl->m_pTop);
		} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);
	} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);

	return nullptr;
}

void SControlContainer::GenerateText(const char* pFileName)
{
	// Skip that function for now... just create a text file with content on screen
	/*FILE* fp = nullptr;
	fopen_s(&fp, pFileName, "wt");

	if (fp)
	{
		SControl* pCurrentControl = m_pControlRoot;
		SControl* pRootControl = m_pControlRoot;

		if (pCurrentControl)
		{
			do 
			{
				if (!pCurrentControl->m_cDeleted)
				{
					if (pCurrentControl->m_eCtrlType == CONTROL_TYPE::CTRL_TYPE_TEXT)
					{
						for (int i = 0 < MAX_RESOURCE_LIST; ++i)
						{
							if (g_pObjectManager->m_ResourceList[i].nNumber == pCurrentControl->m_dwControlID)
							{
								const char* text = TMFont2 pCurrentControl->
							}
						}
					}
				}


			} while (pCurrentControl != pRootControl && pCurrentControl != nullptr);
		}

		fclose(fp);
	}*/
}
