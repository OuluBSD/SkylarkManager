#include <AssistantApp/AssistantApp.h>
#include <WebAppHost/WebAppHost.h>
#include <unistd.h>

using namespace Upp;

// VideoFeedApp tests. The videofeed site is composed on a test port (the app keeps DefaultPort 18440) and driven
// with raw HTTP; the VideoServer binary it supervises really runs (poker test pattern, a generated media file, a
// second VideoServer as the network "live stream" channel, and the camera when it can be opened).
//   VideoFeedAppTests            run the tests
//   VideoFeedAppTests --serve    only host the site (accounts viewer / admin, password "as-test-password") for a browser

static int checks = 0, failures = 0;

static bool Check(bool cond, const String& what)
{
	checks++;
	if(cond)
		Cout() << "ok    " << what << "\n";
	else {
		failures++;
		Cout() << "FAILED: " << what << "\n";
	}
	Cout().Flush();
	return cond;
}

static const int VF_STOCK_PORT = 18323;
static const int VF_APP_PORT = 18461;      // test port; the real default is 18460
static One<WebServerHost> *s_host = nullptr;
static void HostMain() { (*s_host)->Run(); }

struct Reply : Moveable<Reply> {
	int    status = 0;
	String cookie;
	String body;
	String headers;
};

static Reply Call(const String& host_authority, int port, const String& method, const String& path, const String& cookie,
                  const String& csrf, const String& body, const String& ctype, const String& extra_headers = String())
{
	Reply r;
	for(int attempt = 0; attempt < 100 && r.status == 0; attempt++) {
		TcpSocket s;
		s.Timeout(15000);
		if(!s.Connect("127.0.0.1", port)) { Sleep(100); continue; }
		StringBuffer req;
		req << method << ' ' << path << " HTTP/1.1\r\nHost: " << host_authority << "\r\nConnection: close\r\n";
		if(!ctype.IsEmpty()) req << "Content-Type: " << ctype << "\r\n";
		if(cookie.GetCount()) req << "Cookie: " << cookie << "\r\n";
		if(csrf.GetCount()) req << "x-wf-csrf: " << csrf << "\r\n";
		req << extra_headers;
		req << "Content-Length: " << body.GetCount() << "\r\n\r\n" << body;
		s.Put(req);
		StringBuffer all;
		String data;
		while((data = s.Get(8192)).GetCount()) all << data;
		String text = all;
		int q = text.Find("\r\n\r\n");
		if(q < 0) { Sleep(100); continue; }
		r.body = text.Mid(q + 4);
		r.headers = text.Left(q);
		Vector<String> lines = Split(r.headers, '\n');
		if(lines.GetCount()) {
			Vector<String> st = Split(lines[0], ' ');
			if(st.GetCount() >= 2) r.status = ScanInt(st[1]);
		}
		for(int i = 1; i < lines.GetCount(); i++) {
			String line = TrimBoth(lines[i]);
			int c = line.Find(':');
			if(c < 0 || ToLower(TrimBoth(line.Left(c))) != "set-cookie") continue;
			String value = TrimBoth(line.Mid(c + 1));
			if(value.StartsWith("wfs_") && r.cookie.IsEmpty())
				r.cookie = value.Left(value.Find(';') < 0 ? value.GetCount() : value.Find(';'));
		}
	}
	return r;
}

static const char *AUTH = "192.168.1.50:18461";

static Reply App(const String& method, const String& path, const String& cookie = String(), const String& csrf = String(),
                 const String& body = String())
{
	return Call(AUTH, VF_APP_PORT, method, path, cookie, csrf, body, body.IsEmpty() ? String() : String("application/json"),
	            "Origin: http://192.168.1.50:18461\r\n");
}

static bool AsJson(const Reply& r, int want, ValueMap& out)
{
	if(r.status != want) return false;
	try {
		Value v = ParseJSON(r.body);
		if(!v.Is<ValueMap>()) return false;
		out = v;
		return true;
	}
	catch(Exc&) {
		return false;
	}
}

struct Session {
	String cookie, csrf;
};

static bool Login(const String& user, Session& s)
{
	Reply r = Call(AUTH, VF_APP_PORT, "POST", "/session/login", String(), String(), "username=" + user + "&password=as-test-password",
	               "application/x-www-form-urlencoded", "Accept: application/json\r\n");
	ValueMap b;
	if(!AsJson(r, 200, b) || r.cookie.IsEmpty()) return false;
	s.cookie = r.cookie;
	s.csrf = String(b["csrf"]);
	return !s.csrf.IsEmpty();
}

static String Run(const String& cmd)
{
	FILE *f = popen((cmd + " 2>&1").Begin(), "r");
	String out;
	char buf[512];
	size_t n;
	while(f && (n = fread(buf, 1, sizeof(buf), f)) > 0) out.Cat(buf, (int)n);
	if(f) pclose(f);
	return out;
}

static String PresetState(int i)
{
	return AssistantService::Presets()[i].b;
}

static double SumFreq(const ValueMap& sug)
{
	double s = 0;
	for(const Value& o : ValueArray(sug["options"])) s += (double)ValueMap(o)["frequency"];
	return s;
}

CONSOLE_APP_MAIN
{
	bool serve_only = false;
	for(const String& a : CommandLine())
		if(a == "--serve") serve_only = true;

	String scratch = GetTempFileName("AssistantApp");
	RealizeDirectory(scratch);
	if(GetEnv("ASSISTANT_BIN").IsEmpty())
		setenv("ASSISTANT_BIN", AppendFileName(GetHomeDirectory(), "OuluBSD/BrownBear/bin/PokerAssistant"), 1);
	if(GetEnv("POKERASSIST_DEEPCFR_MODEL").IsEmpty())
		setenv("POKERASSIST_DEEPCFR_MODEL", AppendFileName(GetHomeDirectory(), "OuluBSD/BrownBear/runs/trainer/session_nlth_-461842422/model_policy.bin"), 1);
	setenv("POKERASSIST_EQUITY_ITERATIONS", "8000", 1);

	String error;
	WebServer s;
	if(!s.Enable("assistant", error)) { Cout() << "FAILED: assistant is not registered: " << error << "\n"; SetExitCode(1); return; }
	Vector<String> flags;
	flags << "--port" << AsString(VF_STOCK_PORT) << "--site-dir" << scratch << "--public-host" << (serve_only ? String(GetEnv("VF_PUBLIC_HOST")) : String("192.168.1.50"));
	if(serve_only && GetEnv("VF_PUBLIC_HOST").IsEmpty()) { Cout() << "set VF_PUBLIC_HOST for --serve\n"; SetExitCode(2); return; }
	if(!s.ParseArgs(flags, error)) { Cout() << "FAILED: flags: " << error << "\n"; SetExitCode(1); return; }
	Check(s.PortFor("assistant") == 18460, "the assistant webapp defaults to port 18460");
	s.SetAppPort("assistant", VF_APP_PORT);
	s_host = new One<WebServerHost>;
	s_host->Create();
	if(!Check(s.Compose(**s_host, error), "assistant composes (" + error + ")")) { SetExitCode(1); return; }
	Check(s.SetUser("assistant", "viewer", "as-test-password", error), "a viewer account is written");
	EngineSite *site = TheWebEngine().FindSite("assistant");
	if(!site) { Cout() << "FAILED: site not composed\n"; SetExitCode(1); return; }
	{
		Vector<String> roles;
		roles.Add("admin");
		String uid;
		bool existed = false;
		StoreResult r = site->Accounts().CreateUser("admin", "as-test-password", "admin", roles, uid, existed);
		Check(r.ok, "an admin account is written (" + r.error + ")");
	}
	static Thread host_thread;
	host_thread.Run(HostMain);

	if(serve_only) {
		Cout() << "serving assistant on port " << VF_APP_PORT << " (accounts viewer, admin; password as-test-password)\n";
		Cout().Flush();
		for(;;) Sleep(1000);
	}

	Session viewer, admin;

	// ---- access control ----
	{
		Reply anon_page = App("GET", "/");
		Check(anon_page.status == 200 && anon_page.body.Find("role is required") >= 0 && anon_page.body.Find("as-players") < 0, "anonymous visitors get the sign-in hint, not the form");
		Check(App("GET", "/api/presets").status == 401, "anonymous presets are refused with 401");
		Check(App("POST", "/api/analyze", String(), String(), PresetState(0)).status != 200, "an anonymous analysis is refused");
		Check(Login("viewer", viewer) && Login("admin", admin), "viewer and admin sign in");
		Reply page = App("GET", "/", viewer.cookie, viewer.csrf);
		Check(page.status == 200 && page.body.Find("as-players") >= 0 && page.body.Find("as-analyze") >= 0 && page.body.Find("as-board") >= 0 && page.body.Find("js/assistant") >= 0,
		      "the viewer gets the form (players, board, analyze, script)");
		Reply js = App("GET", "/js/assistant", viewer.cookie, viewer.csrf);
		Check(js.status == 200 && js.headers.Find("javascript") >= 0 && js.body.Find("api/analyze") >= 0,
		      "the page script is served as JavaScript (status " + AsString(js.status) + ")");
	}

	// ---- presets and analyses ----
	ValueMap pr;
	Check(AsJson(App("GET", "/api/presets", viewer.cookie, viewer.csrf), 200, pr) && (bool)pr["available"] && ValueArray(pr["presets"]).GetCount() == 6,
	      "six presets are served and the PokerAssistant executable is available");
	for(int i = 0; i < 6; i++) {
		ValueMap rep;
		Reply r = App("POST", "/api/analyze", viewer.cookie, viewer.csrf, PresetState(i));
		bool ok = AsJson(r, 200, rep) && (bool)rep["ok"] && ValueArray(rep["suggestions"]).GetCount() == 3;
		Check(ok, "preset " + AsString(i + 1) + " is analyzed (" + AssistantService::Presets()[i].a + ") status " + AsString(r.status));
		if(!ok) continue;
		ValueMap eq = ValueArray(rep["suggestions"])[2];
		Check((bool)eq["available"] && fabs(SumFreq(eq) - 1.0) < 1e-6 && !String(ValueMap(rep["consensus"])["action"]).IsEmpty(),
		      "preset " + AsString(i + 1) + ": equity options sum to 1 and a consensus is named");
		if(i == 1) {
			ValueMap hu = rep["heads_up"];
			Check((bool)hu["multiway"] && (int)hu["villain_seat"] == 3 && (int)hu["active_opponents"] == 2,
			      "the 3-way preset is reduced to the bettor with the deeper stack (seat 3)");
		}
		if(i == 0) {
			ValueMap dc = ValueArray(rep["suggestions"])[0];
			Check((bool)dc["available"] && fabs(SumFreq(dc) - 1.0) < 1e-6 && String(dc["quality"]).Find("not validated") >= 0,
			      "the DeepCFR assistant answers from the model and labels its quality");
			ValueMap sb = ValueArray(rep["suggestions"])[1];
			Check(!(bool)sb["available"] && String(sb["reason"]).Find("fixed-limit") >= 0, "the Slumbot assistant explains why a no-limit hand gets no answer");
		}
		if(i == 2) {
			ValueMap e3 = ValueArray(rep["suggestions"])[2];
			double call = 0;
			for(const Value& o : ValueArray(e3["options"])) if(String(ValueMap(o)["action"]) == "call") call = (double)ValueMap(o)["frequency"];
			Check(call > 0.9, "preset 3 (top set facing a shove) calls");
		}
	}

	// ---- invalid and hostile input ----
	{
		ValueMap e;
		Reply bad = App("POST", "/api/analyze", viewer.cookie, viewer.csrf, "{\"game_type\":\"nlth\",\"hero_seat\":1,\"pot\":3,\"hero_hole\":[\"Ah\",\"Ah\"],\"players\":[{\"seat\":1,\"stack\":9},{\"seat\":2,\"stack\":9,\"bet\":1}]}");
		Check(AsJson(bad, 400, e) && !(bool)e["ok"] && String(e["error"]).Find("twice") >= 0, "a duplicate card is refused with 400 and the reason (status " + AsString(bad.status) + ")");
		bad = App("POST", "/api/analyze", viewer.cookie, viewer.csrf, "{\"game_type\":\"nlth\",\"hero_seat\":1,\"pot\":0.5,\"hero_hole\":[\"Ah\",\"Kd\"],\"players\":[{\"seat\":1,\"stack\":9},{\"seat\":2,\"stack\":9,\"bet\":1}]}");
		Check(AsJson(bad, 400, e) && String(e["error"]).Find("smaller than the bets") >= 0, "an inconsistent pot is refused");
		Check(App("POST", "/api/analyze", viewer.cookie, viewer.csrf, "not json").status == 400, "a body that is not JSON is refused");
		Check(App("POST", "/api/analyze", viewer.cookie, viewer.csrf, "[1,2,3]").status == 400, "a JSON array is refused");
		String huge = "{\"x\":\"" + String('a', 20000) + "\"}";
		Check(App("POST", "/api/analyze", viewer.cookie, viewer.csrf, huge).status == 413, "an oversized game state is refused with 413");
		Check(App("POST", "/api/analyze", viewer.cookie, String(), PresetState(0)).status == 403, "an analysis without the CSRF token is refused");
		Reply foreign = Call(AUTH, VF_APP_PORT, "POST", "/api/analyze", viewer.cookie, viewer.csrf, PresetState(0), "application/json", "Origin: http://evil.example\r\n");
		Check(foreign.status == 403, "an analysis from a foreign origin is refused");

		// shell metacharacters in player names are data: no shell is involved
		String marker = AppendFileName(scratch, "pwned");
		String hostile = "{\"game_type\":\"nlth\",\"hero_seat\":1,\"dealer_seat\":1,\"pot\":3,\"hero_hole\":[\"Ah\",\"Kd\"],\"players\":[{\"seat\":1,\"name\":\"$(touch " + marker +
		                 ")\",\"stack\":99.5,\"bet\":0.5},{\"seat\":2,\"name\":\"\\\"; touch " + marker + " #`touch " + marker + "`\",\"stack\":99,\"bet\":1}]}";
		ValueMap rep;
		Reply hr = App("POST", "/api/analyze", viewer.cookie, viewer.csrf, hostile);
		Check(AsJson(hr, 200, rep) && (bool)rep["ok"] && !FileExists(marker), "hostile player names are carried as data (nothing executed, status " + AsString(hr.status) + ")");
		Check(hr.headers.Find("application/json") >= 0, "the answer is JSON");
	}

	// ---- concurrency: several analyses at once, each answered or told to retry ----
	{
		Vector<Reply> replies;
		replies.SetCount(8);
		Vector<One<Thread>> th;
		for(int i = 0; i < 8; i++) {
			th.Add().Create();
			th.Top()->Run([&, i] { replies[i] = App("POST", "/api/analyze", viewer.cookie, viewer.csrf, PresetState(i % 6)); });
		}
		for(int i = 0; i < th.GetCount(); i++) th[i]->Wait();
		int ok = 0, busy = 0, other = 0;
		for(const Reply& r : replies) { if(r.status == 200) ok++; else if(r.status == 429) busy++; else other++; }
		Check(other == 0 && ok >= 4, "8 parallel analyses: " + AsString(ok) + " answered, " + AsString(busy) + " asked to retry, none failed");
	}

	// ---- SSO: with --enable-meta-sso the site offers MetaAccount ----
	{
		TheWebEngine().SetMetaSso(true);
		Reply login = Call(AUTH, VF_APP_PORT, "GET", "/session/login", String(), String(), String(), String());
		Check(login.status == 200 && login.body.Find("session/sso") >= 0 && login.body.Find("type=\"password\"") < 0,
		      "with SSO on the assistant sign-in page offers MetaAccount and no local password form");
		TheWebEngine().SetMetaSso(false);
	}

	DeleteFolderDeep(scratch);
	Cout() << "\n" << (checks - failures) << " of " << checks << " checks passed\n";
	Cout().Flush();
	SetExitCode(failures ? 1 : 0);
	_exit(failures ? 1 : 0);
}
