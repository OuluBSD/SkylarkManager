#ifndef _AssistantApp_AssistantApp_h_
#define _AssistantApp_AssistantApp_h_

#include <Core/Core.h>

NAMESPACE_UPP

// ---------------------------------------------------------------------------
// AssistantApp: a browser form for the BrownBear PokerAssistant.
//
// The webapp sets no game logic of its own: it validates the size of the request, runs the PokerAssistant
// executable with the posted game state (argument vector, no shell), and returns its JSON report. The
// executable validates the state again (cards, stacks, bets, pot) and answers with ok:false and a reason.
//
// Configuration (environment, read when the service is created):
//   ASSISTANT_BIN                  PokerAssistant executable (default ~/OuluBSD/BrownBear/bin/PokerAssistant)
//   POKERASSIST_DEEPCFR_MODEL      DeepCFR model_policy.bin for the DeepCFRAssistant (passed through)
//   POKERASSIST_DEEPCFR_BIN        DeepCFRQuery executable (passed through)
//   POKERASSIST_SLUMBOT_SIDECAR    host:port of a Slumbot ACPC sidecar (passed through)
// ---------------------------------------------------------------------------

class AssistantService {
public:
	static AssistantService& The();

	String Binary() const { return bin; }
	bool   Available() const;

	// Runs the assistant on a game-state JSON text. Returns the report JSON (also for ok:false reports);
	// error is set when the program could not be run at all.
	String Analyze(const String& state_json, String& error, int timeout_ms = 60000);

	// Preset game states for the form (the scenarios of scripts/test_assistant_scenarios.py).
	static Vector<Tuple<String, String>> Presets();     // (title, state JSON)

	static const int MaxStateBytes = 16384;

private:
	AssistantService();
	String bin;
	Mutex  mu;
	int    running = 0;
};

END_UPP_NAMESPACE

#endif
