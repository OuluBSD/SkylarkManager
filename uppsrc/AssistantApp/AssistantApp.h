#ifndef _AssistantApp_AssistantApp_h_
#define _AssistantApp_AssistantApp_h_

#include <Core/Core.h>

NAMESPACE_UPP

// ---------------------------------------------------------------------------
// AssistantApp: a browser form for an external assistant program.
//
// The webapp has no domain logic of its own: it validates the size of the request, runs the configured assistant
// executable with the posted JSON state (argument vector `--state <json>`, no shell), and returns its JSON report.
// The executable validates the state again and answers with ok:false and a reason when it is not acceptable.
//
// Configuration (environment, read when the service is created; other variables are inherited by the program):
//   ASSISTANT_BIN       the assistant executable (no default: the service is unavailable until it is set)
//   ASSISTANT_PRESETS   JSON file with an array of {"title","state"} offered as presets in the form (optional)
// ---------------------------------------------------------------------------

class AssistantService {
public:
	static AssistantService& The();

	String Binary() const { return bin; }
	bool   Available() const;

	// Runs the assistant on a game-state JSON text. Returns the report JSON (also for ok:false reports);
	// error is set when the program could not be run at all.
	String Analyze(const String& state_json, String& error, int timeout_ms = 60000);

	// Preset states for the form, read from the ASSISTANT_PRESETS file (empty when it is not set or unreadable).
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
