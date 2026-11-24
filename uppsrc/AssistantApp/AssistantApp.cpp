#include "AssistantApp.h"
#include <unistd.h>
#include <sys/stat.h>

NAMESPACE_UPP

AssistantService::AssistantService()
{
	bin = GetEnv("ASSISTANT_BIN");
	if(bin.IsEmpty()) bin = AppendFileName(GetHomeDirectory(), "OuluBSD/BrownBear/bin/PokerAssistant");
}

AssistantService& AssistantService::The()
{
	static AssistantService *s = new AssistantService;     // intentionally leaked
	return *s;
}

bool AssistantService::Available() const
{
	struct stat st;
	return stat(bin, &st) == 0 && S_ISREG(st.st_mode) && access(bin, X_OK) == 0;
}

String AssistantService::Analyze(const String& state_json, String& error, int timeout_ms)
{
	error.Clear();
	if(!Available()) { error = "PokerAssistant executable not found: " + bin; return String(); }
	if(state_json.GetCount() > MaxStateBytes) { error = "the game state is too large"; return String(); }
	{
		Mutex::Lock __(mu);
		if(running >= 4) { error = "too many analyses are running, try again in a moment"; return String(); }
		running++;
	}
	String out;
	{
		LocalProcess p;
		Vector<String> args;
		args << "--state" << state_json;       // argument vector: no shell involved
		if(!p.Start(bin, args)) {
			error = "cannot start PokerAssistant";
		}
		else {
			int64 end = msecs() + timeout_ms;
			String chunk;
			while(p.IsRunning() && msecs() < end) {
				if(p.Read(chunk)) out << chunk;
				else Sleep(5);
			}
			while(p.Read(chunk) && !chunk.IsEmpty()) out << chunk;
			if(p.IsRunning()) {
				p.Kill();
				error = "the analysis timed out";
				out.Clear();
			}
		}
	}
	{
		Mutex::Lock __(mu);
		running--;
	}
	return out;
}

static String State(const char *json) { return json; }

Vector<Tuple<String, String>> AssistantService::Presets()
{
	Vector<Tuple<String, String>> v;
	v.Add(Tuple<String, String>("1 Preflop heads-up: AKo on the button",
		State("{\"game_type\":\"nlth\",\"big_blind\":1,\"dealer_seat\":1,\"hero_seat\":1,\"hero_hole\":[\"Ah\",\"Kd\"],\"board\":[],\"pot\":1.5,"
		      "\"players\":[{\"seat\":1,\"name\":\"Hero\",\"stack\":99.5,\"bet\":0.5},{\"seat\":2,\"name\":\"Villain\",\"stack\":99,\"bet\":1}]}")));
	v.Add(Tuple<String, String>("2 Flop 3-way: overcards facing a bet",
		State("{\"game_type\":\"nlth\",\"big_blind\":1,\"dealer_seat\":3,\"hero_seat\":1,\"hero_hole\":[\"Ah\",\"Kd\"],\"board\":[\"Ts\",\"7c\",\"2d\"],\"pot\":30,"
		      "\"players\":[{\"seat\":1,\"name\":\"Hero\",\"stack\":100,\"bet\":0},{\"seat\":2,\"name\":\"Bettor\",\"stack\":80,\"bet\":6},{\"seat\":3,\"name\":\"Caller\",\"stack\":120,\"bet\":6}]}")));
	v.Add(Tuple<String, String>("3 Turn heads-up all-in: top set facing a shove",
		State("{\"game_type\":\"nlth\",\"big_blind\":1,\"dealer_seat\":2,\"hero_seat\":1,\"hero_hole\":[\"9h\",\"9d\"],\"board\":[\"9s\",\"4c\",\"2d\",\"Kh\"],\"pot\":160,"
		      "\"players\":[{\"seat\":1,\"name\":\"Hero\",\"stack\":60,\"bet\":0},{\"seat\":2,\"name\":\"Shover\",\"stack\":40,\"bet\":60}]}")));
	v.Add(Tuple<String, String>("4 River bluff catch: second pair vs half-pot bet",
		State("{\"game_type\":\"nlth\",\"big_blind\":1,\"dealer_seat\":1,\"hero_seat\":1,\"hero_hole\":[\"Qd\",\"Js\"],\"board\":[\"Ah\",\"Qc\",\"7s\",\"4d\",\"2c\"],\"pot\":60,"
		      "\"players\":[{\"seat\":1,\"name\":\"Hero\",\"stack\":100,\"bet\":0},{\"seat\":2,\"name\":\"Villain\",\"stack\":100,\"bet\":20}]}")));
	v.Add(Tuple<String, String>("5 Deep stack: top set, first to act (400bb)",
		State("{\"game_type\":\"nlth\",\"big_blind\":1,\"dealer_seat\":2,\"hero_seat\":1,\"hero_hole\":[\"Ad\",\"Ac\"],\"board\":[\"Ah\",\"7c\",\"2d\"],\"pot\":12,"
		      "\"players\":[{\"seat\":1,\"name\":\"Hero\",\"stack\":394,\"bet\":0},{\"seat\":2,\"name\":\"Villain\",\"stack\":394,\"bet\":0}]}")));
	v.Add(Tuple<String, String>("6 Multiway: 4 opponents, dead money",
		State("{\"game_type\":\"nlth\",\"big_blind\":1,\"dealer_seat\":5,\"hero_seat\":1,\"hero_hole\":[\"Kc\",\"Kd\"],\"board\":[\"Qh\",\"8d\",\"3s\"],\"pot\":44,"
		      "\"players\":[{\"seat\":1,\"name\":\"Hero\",\"stack\":90,\"bet\":0},{\"seat\":2,\"name\":\"Folded\",\"stack\":60,\"bet\":0,\"folded\":true},"
		      "{\"seat\":3,\"name\":\"A\",\"stack\":75,\"bet\":12},{\"seat\":4,\"name\":\"B\",\"stack\":150,\"bet\":12},{\"seat\":5,\"name\":\"C\",\"stack\":40,\"bet\":12}]}")));
	return v;
}

END_UPP_NAMESPACE
