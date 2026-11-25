#include "AssistantApp.h"
#include <unistd.h>
#include <sys/stat.h>

NAMESPACE_UPP

AssistantService::AssistantService()
{
	bin = GetEnv("ASSISTANT_BIN");
}

AssistantService& AssistantService::The()
{
	static AssistantService *s = new AssistantService;     // intentionally leaked
	return *s;
}

bool AssistantService::Available() const
{
	struct stat st;
	return !bin.IsEmpty() && stat(bin, &st) == 0 && S_ISREG(st.st_mode) && access(bin, X_OK) == 0;
}

String AssistantService::Analyze(const String& state_json, String& error, int timeout_ms)
{
	error.Clear();
	if(!Available()) { error = "assistant executable not found: " + bin; return String(); }
	if(state_json.GetCount() > MaxStateBytes) { error = "the state is too large"; return String(); }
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
			error = "cannot start the assistant";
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

Vector<Tuple<String, String>> AssistantService::Presets()
{
	Vector<Tuple<String, String>> v;
	String file = GetEnv("ASSISTANT_PRESETS");
	if(file.IsEmpty()) return v;
	try {
		Value j = ParseJSON(LoadFile(file));
		if(!j.Is<ValueArray>()) return v;
		for(const Value& e : ValueArray(j)) {
			if(!e.Is<ValueMap>()) continue;
			ValueMap m = e;
			if(m["title"].IsNull() || !m["state"].Is<ValueMap>()) continue;
			v.Add(Tuple<String, String>(String(m["title"]), AsJSON(m["state"])));
		}
	}
	catch(Exc&) {}
	return v;
}

END_UPP_NAMESPACE
