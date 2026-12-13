//	-------------------------------------------------------------------------------------------------
//	Multiplayer diagnostics log, see CvMPDiag.h
//	-------------------------------------------------------------------------------------------------
#include "CvGameCoreDLLPCH.h"
#include "CvMPDiag.h"
#include "CvCityCitizens.h"
#include "CvTechClasses.h"
#include "CvGameCoreUtils.h"

// include this after all other headers
#include "LintFree.h"

#ifdef MP_DIAGNOSTICS

namespace
{
// FNV-1a, 32 bit
class CvMPDiagHash
{
public:
	CvMPDiagHash() : m_uiHash(2166136261u) {}
	void add(int iValue)
	{
		unsigned int uiValue = (unsigned int)iValue;
		for(int i = 0; i < 4; i++)
		{
			m_uiHash ^= (uiValue & 0xFF);
			m_uiHash *= 16777619u;
			uiValue >>= 8;
		}
	}
	unsigned int get() const
	{
		return m_uiHash;
	}
private:
	unsigned int m_uiHash;
};

// Own log file: works without LoggingEnabled in config.ini, written straight to the OS (no CRT buffer)
// so a game crash loses nothing.
const DWORD MPDIAG_MAX_LOG_BYTES = 64 * 1024 * 1024;

class CvMPDiagFile
{
public:
	CvMPDiagFile() : m_hFile(INVALID_HANDLE_VALUE), m_bTriedOpen(false)
	{
		InitializeCriticalSection(&m_kLock);
	}
	~CvMPDiagFile()
	{
		if(m_hFile != INVALID_HANDLE_VALUE)
		{
			CloseHandle(m_hFile);
		}
		DeleteCriticalSection(&m_kLock);
	}
	void write(const char* szLine)
	{
		EnterCriticalSection(&m_kLock);
		if(!m_bTriedOpen)
		{
			m_bTriedOpen = true;
			open();
		}
		if(m_hFile != INVALID_HANDLE_VALUE)
		{
			DWORD dwWritten = 0;
			WriteFile(m_hFile, szLine, (DWORD)strlen(szLine), &dwWritten, NULL);
			WriteFile(m_hFile, "\r\n", 2, &dwWritten, NULL);
		}
		LeaveCriticalSection(&m_kLock);
	}
	const std::string& path() const
	{
		return m_strPath;
	}
private:
	static std::string logDirectory()
	{
		// Documents\My Games\Sid Meier's Civilization V\Logs, as the game uses it.
		// shell32 is loaded at runtime so the DLL needs no extra import library.
		typedef HRESULT (WINAPI *SHGetFolderPathAFn)(HWND, int, HANDLE, DWORD, LPSTR);
		char szDocuments[MAX_PATH] = {0};
		HMODULE hShell = LoadLibraryA("shell32.dll");
		if(hShell != NULL)
		{
			SHGetFolderPathAFn pfn = (SHGetFolderPathAFn)GetProcAddress(hShell, "SHGetFolderPathA");
			const int CSIDL_PERSONAL_ID = 0x0005;
			if(pfn != NULL && SUCCEEDED(pfn(NULL, CSIDL_PERSONAL_ID, NULL, 0, szDocuments)))
			{
				std::string strDir = szDocuments;
				strDir += "\\My Games\\Sid Meier's Civilization V\\Logs";
				DWORD dwAttr = GetFileAttributesA(strDir.c_str());
				if(dwAttr != INVALID_FILE_ATTRIBUTES && (dwAttr & FILE_ATTRIBUTE_DIRECTORY))
				{
					FreeLibrary(hShell);
					return strDir;
				}
			}
			FreeLibrary(hShell);
		}
		char szTemp[MAX_PATH] = {0};
		GetTempPathA(MAX_PATH, szTemp);
		return std::string(szTemp);
	}
	void open()
	{
		std::string strDir = logDirectory();
		if(!strDir.empty() && strDir[strDir.size() - 1] != '\\')
		{
			strDir += "\\";
		}
		m_strPath = strDir + "MP_DIAG.log";

		WIN32_FILE_ATTRIBUTE_DATA kData;
		if(GetFileAttributesExA(m_strPath.c_str(), GetFileExInfoStandard, &kData) &&
		        (kData.nFileSizeHigh != 0 || kData.nFileSizeLow > MPDIAG_MAX_LOG_BYTES))
		{
			std::string strOld = strDir + "MP_DIAG.old.log";
			MoveFileExA(m_strPath.c_str(), strOld.c_str(), MOVEFILE_REPLACE_EXISTING);
		}

		// Append: a crash followed by a restart must not wipe the previous session
		m_hFile = CreateFileA(m_strPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
		                      OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	}

	HANDLE m_hFile;
	bool m_bTriedOpen;
	std::string m_strPath;
	CRITICAL_SECTION m_kLock;
};

CvMPDiagFile s_kMPDiagFile;
bool s_bMPDiagSessionLogged = false;

// Frame monitor state (main thread only)
DWORD s_dwLastFrameTime = 0;
int s_iLastFocus = -1;
int s_iLastMinimized = -1;
HWND s_hGameWindow = NULL;
DWORD s_dwBusySince = 0;
DWORD s_dwBusyReported = 0;
DWORD s_dwLastHeartbeat = 0;

// The PCH trims windows.h (no user32 API), so the window functions are looked up at runtime.
typedef HWND (WINAPI *GetForegroundWindowFn)();
typedef DWORD (WINAPI *GetWindowThreadProcessIdFn)(HWND, LPDWORD);
typedef BOOL (WINAPI *IsIconicFn)(HWND);
typedef SHORT (WINAPI *GetAsyncKeyStateFn)(int);
bool s_bUser32Loaded = false;
GetForegroundWindowFn s_pfnGetForegroundWindow = NULL;
GetWindowThreadProcessIdFn s_pfnGetWindowThreadProcessId = NULL;
IsIconicFn s_pfnIsIconic = NULL;
GetAsyncKeyStateFn s_pfnGetAsyncKeyState = NULL;
bool s_bMarkKeyDown = false;

void loadUser32()
{
	s_bUser32Loaded = true;
	HMODULE hUser = GetModuleHandleA("user32.dll");
	if(hUser == NULL)
	{
		return;
	}
	s_pfnGetForegroundWindow = (GetForegroundWindowFn)GetProcAddress(hUser, "GetForegroundWindow");
	s_pfnGetWindowThreadProcessId = (GetWindowThreadProcessIdFn)GetProcAddress(hUser, "GetWindowThreadProcessId");
	s_pfnIsIconic = (IsIconicFn)GetProcAddress(hUser, "IsIconic");
	s_pfnGetAsyncKeyState = (GetAsyncKeyStateFn)GetProcAddress(hUser, "GetAsyncKeyState");
}
}

//	-------------------------------------------------------------------------------------------------
void MPDiagLog(const char* szFormat, ...)
{
	std::string strMsg;
	va_list vl;
	va_start(vl, szFormat);
	CvString::formatv(strMsg, szFormat, vl);
	va_end(vl);

	SYSTEMTIME st;
	GetSystemTime(&st);

	int iTurn = -1;
	int iActivePlayer = -1;
	CvGame* pGame = GC.getGamePointer();
	if(pGame != NULL)
	{
		iTurn = pGame->getGameTurn();
		iActivePlayer = (int)pGame->getActivePlayer();
	}

	CvString strLine;
	CvString::format(strLine, "[%02d:%02d:%02d.%03dZ][%u][T%d][ap%d] %s",
	                 st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
	                 (unsigned int)timeGetTime(), iTurn, iActivePlayer, strMsg.c_str());

	if(!s_bMPDiagSessionLogged)
	{
		s_bMPDiagSessionLogged = true;
		CvString strHeader;
		CvString::format(strHeader, "========== SESSION pid=%u date=%04d-%02d-%02d (times are UTC) ==========",
		                 (unsigned int)GetCurrentProcessId(), st.wYear, st.wMonth, st.wDay);
		s_kMPDiagFile.write(strHeader.c_str());
	}
	s_kMPDiagFile.write(strLine.c_str());
}

//	-------------------------------------------------------------------------------------------------
void MPDiagFrameTick()
{
	DWORD dwNow = timeGetTime();
	if(s_dwLastFrameTime != 0)
	{
		DWORD dwGap = dwNow - s_dwLastFrameTime;
		if(dwGap >= 1000)
		{
			MPDiagLog("STALL no game update for %u ms", (unsigned int)dwGap);
		}
	}
	s_dwLastFrameTime = dwNow;

	// Focus / minimize, to match Alt+Tab against the other log lines
	if(!s_bUser32Loaded)
	{
		loadUser32();
	}
	HWND hForeground = (s_pfnGetForegroundWindow != NULL) ? s_pfnGetForegroundWindow() : NULL;
	DWORD dwForegroundPid = 0;
	if(hForeground != NULL && s_pfnGetWindowThreadProcessId != NULL)
	{
		s_pfnGetWindowThreadProcessId(hForeground, &dwForegroundPid);
	}
	int iFocus = (dwForegroundPid == GetCurrentProcessId()) ? 1 : 0;
	if(iFocus == 1)
	{
		s_hGameWindow = hForeground;
	}
	if(iFocus != s_iLastFocus)
	{
		MPDiagLog("FOCUS %s", iFocus ? "in" : "out");
		s_iLastFocus = iFocus;
	}
	if(s_hGameWindow != NULL && s_pfnIsIconic != NULL)
	{
		int iMinimized = s_pfnIsIconic(s_hGameWindow) ? 1 : 0;
		if(iMinimized != s_iLastMinimized)
		{
			MPDiagLog("WINDOW %s", iMinimized ? "minimized" : "restored");
			s_iLastMinimized = iMinimized;
		}
	}

	// Ctrl+Shift+M: the player marks "something is broken right now" in the log
	if(iFocus == 1 && s_pfnGetAsyncKeyState != NULL)
	{
		const int VK_CONTROL_ID = 0x11;
		const int VK_SHIFT_ID = 0x10;
		bool bDown = (s_pfnGetAsyncKeyState(VK_CONTROL_ID) & 0x8000) && (s_pfnGetAsyncKeyState(VK_SHIFT_ID) & 0x8000) &&
		             (s_pfnGetAsyncKeyState('M') & 0x8000);
		if(bDown && !s_bMarkKeyDown)
		{
			MPDiagLog("MARK player pressed Ctrl+Shift+M: something is broken now");
			s_dwLastHeartbeat = 0; // heartbeat right now, with the current state
			CvGame* pMarkGame = GC.getGamePointer();
			if(pMarkGame != NULL && GC.GetEngineUserInterface() != NULL)
			{
				GC.GetEngineUserInterface()->AddMessage(0, pMarkGame->getActivePlayer(), true, GC.getEVENT_MESSAGE_TIME(),
				        GetLocalizedText("TXT_KEY_MPFORK_LOG_MARK").GetCString());
			}
		}
		s_bMarkKeyDown = bDown;
	}

	// Long "busy processing network messages" periods: the UI ignores the end turn button meanwhile
	bool bBusy = gDLL->IsProcessingGameCoreMessages();
	if(bBusy && s_dwBusySince == 0)
	{
		s_dwBusySince = dwNow;
		s_dwBusyReported = dwNow;
	}
	else if(bBusy && dwNow - s_dwBusyReported >= 5000)
	{
		MPDiagLog("BUSY processing messages for %u ms (ongoing)", (unsigned int)(dwNow - s_dwBusySince));
		s_dwBusyReported = dwNow;
	}
	else if(!bBusy && s_dwBusySince != 0)
	{
		if(dwNow - s_dwBusySince >= 300)
		{
			MPDiagLog("BUSY processing messages took %u ms", (unsigned int)(dwNow - s_dwBusySince));
		}
		s_dwBusySince = 0;
	}

	// Heartbeat: who has ended the turn, the order lock, every 10 s in multiplayer
	CvGame* pGame = GC.getGamePointer();
	if(pGame != NULL && pGame->isGameMultiPlayer() && dwNow - s_dwLastHeartbeat >= 10000)
	{
		s_dwLastHeartbeat = dwNow;
		CvString strDone;
		for(int i = 0; i < MAX_MAJOR_CIVS; i++)
		{
			CvPlayer& kPlayer = GET_PLAYER((PlayerTypes)i);
			if(kPlayer.isAlive() && kPlayer.isHuman())
			{
				CvString strOne;
				CvString::format(strOne, " p%d:%s%s", i, kPlayer.isTurnActive() ? "A" : "-",
				                 gDLL->HasReceivedTurnComplete((PlayerTypes)i) ? "E" : "-");
				strDone += strOne;
			}
		}
#ifdef GAME_ALLOW_ONLY_ONE_UNIT_MOVE_ON_TURN_LOADING
		MPDiagLog("HEARTBEAT humans(A=turn active,E=ended)%s lock=%d firstMission=%d busy=%d",
		          strDone.c_str(), pGame->isMPOrderedMoveOnTurnLoading() ? 1 : 0,
		          pGame->getHasReceivedFirstMission() ? 1 : 0, bBusy ? 1 : 0);
#else
		MPDiagLog("HEARTBEAT humans(A=turn active,E=ended)%s busy=%d", strDone.c_str(), bBusy ? 1 : 0);
#endif
	}
}

//	-------------------------------------------------------------------------------------------------
void MPDiagLogStateHashes(const char* szWhere)
{
	CvGame& kGame = GC.getGame();
	if(!kGame.isGameMultiPlayer())
	{
		return;
	}

	// Map: ownership and tile improvements
	CvMap& kMap = GC.getMap();
	CvMPDiagHash hMap;
	for(int iPlot = 0; iPlot < kMap.numPlots(); iPlot++)
	{
		const CvPlot* pPlot = kMap.plotByIndexUnchecked(iPlot);
		hMap.add((int)pPlot->getOwner());
		hMap.add((int)pPlot->getImprovementType());
		hMap.add((int)pPlot->getRouteType());
		hMap.add((int)pPlot->getFeatureType());
	}
	MPDiagLog("HASH %s map=%08x", szWhere, hMap.get());

	for(int iPlayer = 0; iPlayer < MAX_PLAYERS; iPlayer++)
	{
		CvPlayerAI& kPlayer = GET_PLAYER((PlayerTypes)iPlayer);
		if(!kPlayer.isAlive())
		{
			continue;
		}

		CvMPDiagHash hEcon;
		hEcon.add(kPlayer.GetTreasury()->GetGold());
		hEcon.add(kPlayer.getJONSCultureTimes100());
		hEcon.add(kPlayer.GetFaith());
		hEcon.add(kPlayer.GetScience());
		CvTeamTechs* pTechs = GET_TEAM(kPlayer.getTeam()).GetTeamTechs();
		hEcon.add(pTechs ? pTechs->GetNumTechsKnown() : -1);

		CvMPDiagHash hUnits;
		int iLoop = 0;
		for(const CvUnit* pUnit = kPlayer.firstUnit(&iLoop); pUnit != NULL; pUnit = kPlayer.nextUnit(&iLoop))
		{
			hUnits.add(pUnit->GetID());
			hUnits.add((int)pUnit->getUnitType());
			hUnits.add(pUnit->getX());
			hUnits.add(pUnit->getY());
			hUnits.add(pUnit->getDamage());
			hUnits.add(pUnit->getMoves());
		}

		CvMPDiagHash hCities;
		CvMPDiagHash hCitizens;
		for(CvCity* pCity = kPlayer.firstCity(&iLoop); pCity != NULL; pCity = kPlayer.nextCity(&iLoop))
		{
			hCities.add(pCity->GetID());
			hCities.add(pCity->getPopulation());
			hCities.add(pCity->getFoodTimes100());
			hCities.add(pCity->getProductionTimes100());
			hCities.add(pCity->getDamage());

			CvCityCitizens* pCitizens = pCity->GetCityCitizens();
			hCitizens.add(pCitizens->GetNumDefaultSpecialists());
			hCitizens.add(pCitizens->GetNumForcedDefaultSpecialists());
			for(int iCityPlot = 0; iCityPlot < NUM_CITY_PLOTS; iCityPlot++)
			{
				const CvPlot* pPlot = pCitizens->GetCityPlotFromIndex(iCityPlot);
				if(pPlot == NULL)
				{
					continue;
				}
				hCitizens.add((pCitizens->IsWorkingPlot(pPlot) ? 1 : 0) | (pCitizens->IsForcedWorkingPlot(pPlot) ? 2 : 0));
			}
		}

		MPDiagLog("HASH %s p=%d human=%d units=%d cities=%d econ=%08x units=%08x cities=%08x citizens=%08x",
		          szWhere, iPlayer, kPlayer.isHuman() ? 1 : 0, kPlayer.getNumUnits(), kPlayer.getNumCities(),
		          hEcon.get(), hUnits.get(), hCities.get(), hCitizens.get());
	}
}

#endif
