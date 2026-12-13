#pragma once
//	-------------------------------------------------------------------------------------------------
//	Multiplayer diagnostics log (MP_DIAG.log in the Civ 5 Logs folder).
//
//	Purely observational: nothing here may change game state or touch the synchronized RNG.
//	Every line: [UTC wall clock][ms tick][turn][active player] message
//	so logs from different machines of one game can be lined up.
//
//	Needs LoggingEnabled = 1 in config.ini (the collector script turns it on).
//	-------------------------------------------------------------------------------------------------

#ifdef MP_DIAGNOSTICS

void MPDiagLog(const char* szFormat, ...);
/// One line per player with hashes of the main subsystems; compare between machines to find a desync.
void MPDiagLogStateHashes(const char* szWhere);

#define MPDIAG(sFmt, ...) MPDiagLog(sFmt, __VA_ARGS__)
/// Generic "net message received" line for CvDllNetMessageHandler::Response* functions
#define MPDIAG_RECV(ePlayer) MPDiagLog("RECV %s p=%d", __FUNCTION__, (int)(ePlayer))

#else

#define MPDIAG(sFmt, ...)
#define MPDIAG_RECV(ePlayer)
inline void MPDiagLogStateHashes(const char*) {}

#endif
