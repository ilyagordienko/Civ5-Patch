//	-------------------------------------------------------------------------------------------------
//	Multiplayer diagnostics log, see CvMPDiag.h
//	-------------------------------------------------------------------------------------------------
#include "CvGameCoreDLLPCH.h"
#include "CvMPDiag.h"
#include "CvCityCitizens.h"
#include "CvTechClasses.h"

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

	LOGFILEMGR.GetLog("MP_DIAG.log", FILogFile::kDontTimeStamp)->Msg(strLine.c_str());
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
