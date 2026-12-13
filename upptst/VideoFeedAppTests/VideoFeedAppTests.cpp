#include <VideoFeedApp/VideoFeedApp.h>
#include <WebAppHost/WebAppHost.h>
#include <unistd.h>

using namespace Upp;

// VideoFeedApp tests. The videofeed site is composed on a test port (the app keeps DefaultPort 18440) and driven
// with raw HTTP; the VideoServer binary it supervises really runs (test pattern, a generated media file, a
// second VideoServer as the network "live stream" channel, and the camera when it can be opened).
//   VideoFeedAppTests            run the tests
//   VideoFeedAppTests --serve    only host the site (accounts viewer / admin, password "vf-test-password") for a browser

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

static const int VF_STOCK_PORT = 18322;
static const int VF_APP_PORT = 18470;      // test port; the real default is 18440
static const int VF_LIVE_PORT = 18471;
static One<WebServerHost> *s_host = nullptr;
static void HostMain() { (*s_host)->Run(); }

struct Reply {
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

static const char *AUTH = "192.168.1.50:18470";

static Reply App(const String& method, const String& path, const String& cookie = String(), const String& csrf = String(),
                 const String& body = String())
{
	return Call(AUTH, VF_APP_PORT, method, path, cookie, csrf, body, body.IsEmpty() ? String() : String("application/json"),
	            "Origin: http://192.168.1.50:18470\r\n");
}

static Reply Live(const String& path)
{
	return Call("127.0.0.1", VF_LIVE_PORT, "GET", path, String(), String(), String(), String());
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
	Reply r = Call(AUTH, VF_APP_PORT, "POST", "/session/login", String(), String(), "username=" + user + "&password=vf-test-password",
	               "application/x-www-form-urlencoded", "Accept: application/json\r\n");
	ValueMap b;
	if(!AsJson(r, 200, b) || r.cookie.IsEmpty()) return false;
	s.cookie = r.cookie;
	s.csrf = String(b["csrf"]);
	return !s.csrf.IsEmpty();
}

static bool WaitReady(Session& s, int timeout_s, ValueMap& state)
{
	int64 end = msecs() + (int64)timeout_s * 1000;
	while(msecs() < end) {
		if(AsJson(App("GET", "/api/state?autostart=0", s.cookie, s.csrf), 200, state) && (bool)state["ready"]) return true;
		Sleep(400);
	}
	return false;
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

CONSOLE_APP_MAIN
{
	bool serve_only = false;
	for(const String& a : CommandLine())
		if(a == "--serve") serve_only = true;

	String scratch = GetTempFileName("VideoFeedApp");
	RealizeDirectory(scratch);
	String media = AppendFileName(scratch, "media");
	String helper_pid;   // network-channel helper VideoServer, stopped at the end
	RealizeDirectory(media);
	Run("ffmpeg -nostdin -v error -y -f lavfi -i testsrc=size=160x120:rate=10:duration=30 -pix_fmt yuv420p " + AppendFileName(media, "clip.mp4"));
	setenv("VIDEOFEED_MEDIA_DIR", media, 1);
	setenv("VIDEOFEED_HTTP_PORT", AsString(VF_LIVE_PORT), 1);
	// The VideoServer binary and the name of its built-in test-pattern source come from the environment.
	if(GetEnv("VIDEOFEED_SERVER_BIN").IsEmpty() || GetEnv("VIDEOFEED_PATTERN_SOURCE").IsEmpty()) {
		Cout() << "FAILED: set VIDEOFEED_SERVER_BIN and VIDEOFEED_PATTERN_SOURCE\n";
		SetExitCode(1);
		return;
	}
	const String pat = VideoFeedService::PatternSource();

	String error;
	WebServer s;
	if(!s.Enable("videofeed", error)) { Cout() << "FAILED: videofeed is not registered: " << error << "\n"; SetExitCode(1); return; }
	Vector<String> flags;
	flags << "--port" << AsString(VF_STOCK_PORT) << "--site-dir" << scratch << "--public-host" << (serve_only ? String(GetEnv("VF_PUBLIC_HOST")) : String("192.168.1.50"));
	if(serve_only && GetEnv("VF_PUBLIC_HOST").IsEmpty()) { Cout() << "set VF_PUBLIC_HOST for --serve\n"; SetExitCode(2); return; }
	if(!s.ParseArgs(flags, error)) { Cout() << "FAILED: flags: " << error << "\n"; SetExitCode(1); return; }
	Check(s.PortFor("videofeed") == 18440, "the videofeed webapp defaults to port 18440");
	s.SetAppPort("videofeed", VF_APP_PORT);
	s_host = new One<WebServerHost>;
	s_host->Create();
	if(!Check(s.Compose(**s_host, error), "videofeed composes (" + error + ")")) { SetExitCode(1); return; }
	Check(s.SetUser("videofeed", "viewer", "vf-test-password", error), "a viewer account is written");
	String e2;
	// the admin account: SetUser stores the app's first role (viewer); give it the admin role through the engine
	EngineSite *site = TheWebEngine().FindSite("videofeed");
	if(!site) { Cout() << "FAILED: site not composed\n"; SetExitCode(1); return; }
	{
		Vector<String> roles;
		roles.Add("admin");
		String uid;
		bool existed = false;
		StoreResult r = site->Accounts().CreateUser("admin", "vf-test-password", "admin", roles, uid, existed);
		Check(r.ok, "an admin account is written (" + r.error + ")");
	}
	static Thread host_thread;
	host_thread.Run(HostMain);

	if(serve_only) {
		Cout() << "serving videofeed on port " << VF_APP_PORT << " (accounts viewer, admin; password vf-test-password)\n";
		Cout().Flush();
		for(;;) Sleep(1000);
	}

	Session viewer, admin;

	// ---- access control ----
	{
		Reply anon_page = App("GET", "/");
		Check(anon_page.status == 200 && anon_page.body.Find("role is required") >= 0 && anon_page.body.Find("vf-stage") < 0,
		      "anonymous visitors get the sign-in hint, not the player page");
		Reply anon_api = App("GET", "/api/state");
		Check(anon_api.status == 401, "anonymous GET /api/state is refused with 401 (status " + AsString(anon_api.status) + ")");
		Check(App("GET", "/api/stats").status == 401 && App("GET", "/api/token").status == 401, "anonymous stats and token are refused");
		Check(App("POST", "/api/control", String(), String(), "{\"cmd\":\"pause\"}").status != 200, "anonymous control is refused");
		Check(Login("viewer", viewer), "the viewer signs in (session cookie + CSRF token)");
		Check(Login("admin", admin), "the admin signs in");
		Reply page = App("GET", "/", viewer.cookie, viewer.csrf);
		Check(page.status == 200 && page.body.Find("vf-stage") >= 0 && page.body.Find("js/videofeed") >= 0 && page.body.Find("vf-speed") >= 0,
		      "the viewer gets the player page (stage, speed controls, script)");
		Reply js = App("GET", "/js/videofeed", viewer.cookie, viewer.csrf);
		Check(js.status == 200 && js.headers.Find("javascript") >= 0 && js.body.Find("hls") >= 0 && js.body.Find("canvas") >= 0,
		      "the page script is served as JavaScript (status " + AsString(js.status) + ", " + AsString(js.body.GetCount()) + " bytes, " + js.headers.Left(160) + ")");
	}

	// ---- start with the test pattern, token on the live port ----
	ValueMap st;
	Check(AsJson(App("GET", "/api/state", viewer.cookie, viewer.csrf), 200, st) && (bool)st["running"] && String(st["channel"]) == "pattern",
	      "the first state request starts the test pattern channel");
	Check(WaitReady(viewer, 40, st), "the encoder becomes ready");
	String token = String(st["token"]);
	Check(!token.IsEmpty() && (int)st["http_port"] == VF_LIVE_PORT && ValueArray(st["channels"]).GetCount() == 4,
	      "state carries the token, the live port and the four channels");
	Check(ValueArray(st["files"]).GetCount() == 1 && String(ValueArray(st["files"])[0]) == "clip.mp4", "the media directory lists clip.mp4");
	{
		Check(Live("/live/" + pat + ".jpg").status == 401 && Live("/status").status == 401 && Live("/live/" + pat + ".mjpeg").status == 401,
		      "the live port refuses requests without a token (jpg, status, mjpeg)");
		Reply bad = Live("/live/" + pat + ".jpg?t=" + token + "0");
		Check(bad.status == 401, "the live port refuses a damaged token");
		Reply jpg = Live("/live/" + pat + ".jpg?t=" + UrlEncode(token));
		Check(jpg.status == 200 && jpg.body.GetCount() > 1000 && (byte)jpg.body[0] == 0xFF && (byte)jpg.body[1] == 0xD8,
		      "the live port serves a JPEG snapshot with the token (" + AsString(jpg.body.GetCount()) + " bytes)");
		Reply cors = Call("127.0.0.1", VF_LIVE_PORT, "GET", "/live/" + pat + ".jpg?t=" + UrlEncode(token), String(), String(), String(), String());
		Check(cors.headers.Find("Access-Control-Allow-Origin: *") >= 0, "snapshots allow cross-origin canvas drawing (CORS header)");
		Reply m3u8;
		for(int i = 0; i < 40; i++) {      // the first segment needs about a second after the first frame
			m3u8 = Live("/live/" + pat + "/index.m3u8?t=" + UrlEncode(token));
			if(m3u8.status == 200 && m3u8.body.Find(".ts") >= 0) break;
			Sleep(250);
		}
		Check(m3u8.status == 200 && m3u8.body.StartsWith("#EXTM3U") && m3u8.body.Find(".ts?t=") >= 0,
		      "the HLS playlist is served and its segments carry the token");
	}

	// ---- the supervised process must not inherit the portal's listening sockets ----
	{
		String listeners = Run("ss -ltnp | grep ':" + AsString(VF_APP_PORT) + " '");
		Check(listeners.Find("VideoFeedAppTes") >= 0 && listeners.Find("VideoServer") < 0 && listeners.Find("ffmpeg") < 0,
		      "the portal port is held by the portal only (the supervised VideoServer and its ffmpeg did not inherit its listener): " + TrimBoth(listeners).Right(200));
		String live = Run("ss -ltnp | grep ':" + AsString(VF_LIVE_PORT) + " '");
		Check(live.Find("VideoServer") >= 0, "the live port is held by the VideoServer process");
	}

	// ---- roles and CSRF ----
	{
		Reply viewer_switch = App("POST", "/api/channel", viewer.cookie, viewer.csrf, "{\"channel\":\"file\",\"arg\":\"clip.mp4\"}");
		Check(viewer_switch.status == 403, "a viewer cannot switch channels (status " + AsString(viewer_switch.status) + ")");
		Check(App("POST", "/api/stop", viewer.cookie, viewer.csrf, "{}").status == 403, "a viewer cannot stop the server");
		Reply no_csrf = App("POST", "/api/control", viewer.cookie, String(), "{\"cmd\":\"pause\"}");
		Check(no_csrf.status == 403, "a mutation without the CSRF token is refused (status " + AsString(no_csrf.status) + ")");
		Reply bad_origin = Call(AUTH, VF_APP_PORT, "POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"pause\"}", "application/json",
		                        "Origin: http://evil.example\r\n");
		Check(bad_origin.status == 403, "a mutation from a foreign origin is refused (status " + AsString(bad_origin.status) + ")");
		ValueMap info;
		Check(AsJson(App("GET", "/api/state", viewer.cookie, viewer.csrf), 200, info) && !(bool)info["paused"],
		      "refused mutations changed nothing (not paused)");
	}

	// ---- playback control ----
	{
		ValueMap c;
		Reply r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"speed\",\"value\":\"2\"}");
		Check(AsJson(r, 200, c) && fabs((double)c["speed"] - 2.0) < 0.01, "speed 2x is applied");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"speed\",\"value\":\"0.25\"}");
		Check(AsJson(r, 200, c) && fabs((double)c["speed"] - 0.25) < 0.01, "speed 0.25x is applied");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"speed\",\"value\":\"4\"}");
		Check(AsJson(r, 200, c) && fabs((double)c["speed"] - 4.0) < 0.01, "speed 4x is applied");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"speed\",\"value\":\"99\"}");
		Check(AsJson(r, 200, c) && !(bool)c["ok"], "an out-of-range speed is refused by the server");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"speed\",\"value\":\"1\"}");
		Check(AsJson(r, 200, c) && fabs((double)c["speed"] - 1.0) < 0.01, "speed back to 1x");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"pause\"}");
		Check(AsJson(r, 200, c) && (bool)c["paused"], "pause");
		// while paused the ring stops receiving frames; a step delivers exactly one
		String err;
		auto pushed = [&]() { ValueMap s2; AsJson(App("GET", "/api/stats", viewer.cookie, viewer.csrf), 200, s2); return (int64)ValueMap(s2["ring"])["pushed"]; };
		Sleep(400);
		int64 p0 = pushed();
		Sleep(800);
		int64 p1 = pushed();
		Check(p1 == p0, "while paused no frame enters the ring (" + AsString((int)p0) + " -> " + AsString((int)p1) + ")");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"step\",\"value\":3}");
		Check(AsJson(r, 200, c), "step x3 is accepted");
		Sleep(600);
		int64 p2 = pushed();
		Check(p2 - p1 == 3, "step delivers exactly three frames (" + AsString((int)(p2 - p1)) + ")");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"resume\"}");
		Check(AsJson(r, 200, c) && !(bool)c["paused"], "resume");
		Sleep(800);
		Check(pushed() > p2 + 10, "frames flow again after resume");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "{\"cmd\":\"format-disk\"}");
		Check(r.status == 400, "an unknown control command is refused (status " + AsString(r.status) + ")");
		r = App("POST", "/api/control", viewer.cookie, viewer.csrf, "not json");
		Check(r.status == 400, "a body that is not JSON is refused");
	}

	// ---- metrics from the FrameRetentionRing ----
	{
		ValueMap m;
		Sleep(2500);       // the push-rate average needs a moment to forget the pause / step gaps
		Check(AsJson(App("GET", "/api/stats", viewer.cookie, viewer.csrf), 200, m), "GET /api/stats returns JSON");
		ValueMap ring = m["ring"];
		Check((double)ring["push_fps"] > 20 && (double)ring["push_fps"] < 30 && (int)ring["capacity"] > 0 && (int)ring["count"] > 0,
		      "ring metrics: push rate ~25 fps, capacity and fill present (push_fps " + AsString((double)ring["push_fps"]) + ")");
		Check(m.Find("encode_latency_ms") >= 0 && (int64)m["frames_fed"] > 50 && (int64)m["flv_video_tags"] > 50 && (int64)m["mjpeg_frames"] > 20,
		      "pipeline metrics: encoder latency, frames fed, tags and MJPEG frames");
	}

	// ---- channels (admin) ----
	{
		ValueMap b;
		Reply r = App("POST", "/api/channel", admin.cookie, admin.csrf, "{\"channel\":\"file\",\"arg\":\"clip.mp4\"}");
		Check(AsJson(r, 202, b) && String(b["channel"]) == "file", "the admin switches to the file channel");
		ValueMap ready;
		Check(WaitReady(admin, 40, ready), "the file channel becomes ready");
		ValueMap m;
		AsJson(App("GET", "/api/stats", admin.cookie, admin.csrf), 200, m);
		Check((int64)m["flv_video_tags"] > 3 && (int64)m["frames_bad"] == 0, "the file channel streams video frames (no mismatched frames)");
		Reply jpg = Live("/live/" + pat + ".jpg?t=" + UrlEncode(String(ready["token"])));
		String tmp = AppendFileName(scratch, "snap.jpg");
		SaveFile(tmp, jpg.body);
		String dims = TrimBoth(Run("ffprobe -v error -show_entries stream=width,height -of csv=p=0 " + tmp));
		Check(jpg.status == 200 && dims == "160,120", "the file channel's snapshot has the clip's size 160x120 (got " + dims + ")");

		// network "live stream" channel: a second VideoServer plays the part of the remote source
		String helper_cmd = "( " + GetEnv("VIDEOFEED_SERVER_BIN") + " --source " + pat + " --live --rtmp-port 18461 --http-port 18462 --bind 127.0.0.1 --no-hls --no-mjpeg --duration 120 >/dev/null 2>&1 & echo $! > " +
		                    AppendFileName(scratch, "helper.pid") + " )";
		system(helper_cmd);
		Sleep(2500);
		// Read the pid now: helper.pid is no longer in scratch when the run ends.
		helper_pid = TrimBoth(LoadFile(AppendFileName(scratch, "helper.pid")));
		r = App("POST", "/api/channel", admin.cookie, admin.csrf, "{\"channel\":\"live\",\"arg\":\"rtmp://127.0.0.1:18461/live/" + pat + "\"}");
		Check(AsJson(r, 202, b) && String(b["channel"]) == "live", "the admin switches to the network live stream channel");
		Check(WaitReady(admin, 40, ready), "the live stream channel becomes ready");
		AsJson(App("GET", "/api/stats", admin.cookie, admin.csrf), 200, m);
		Check((int64)m["frames_fed"] > 5, "frames from the network stream reach the ring (" + AsString((int64)m["frames_fed"]) + " fed)");

		// input validation: each must be refused with 400 and nothing may be started
		static const char *bad[] = {
			"{\"channel\":\"live\",\"arg\":\"file:///etc/passwd\"}",
			"{\"channel\":\"live\",\"arg\":\"rtmp://host/a b\"}",
			"{\"channel\":\"live\",\"arg\":\"\"}",
			"{\"channel\":\"file\",\"arg\":\"../../etc/passwd\"}",
			"{\"channel\":\"file\",\"arg\":\"nope.mp4\"}",
			"{\"channel\":\"file\",\"arg\":\"/etc/passwd\"}",
			"{\"channel\":\"camera\",\"arg\":\"/dev/sda\"}",
			"{\"channel\":\"camera\",\"arg\":\"/dev/video0; reboot\"}",
			"{\"channel\":\"rtmp\",\"arg\":\"x\"}",
			"[1,2]"
		};
		bool all_refused = true;
		for(const char *body : bad) {
			Reply br = App("POST", "/api/channel", admin.cookie, admin.csrf, body);
			if(br.status != 400) { all_refused = false; Cout() << "  not refused: " << body << " -> " << br.status << "\n"; }
		}
		Check(all_refused, "10 hostile channel requests (file://, spaces, traversal, device injection, unknown channel) all get 400");
		ValueMap still;
		Check(AsJson(App("GET", "/api/state?autostart=0", admin.cookie, admin.csrf), 200, still) && (bool)still["running"] && String(still["channel"]) == "live",
		      "refused requests did not disturb the running channel");

		// camera: really opened when the device allows it; otherwise the error is reported (no fake success)
		r = App("POST", "/api/channel", admin.cookie, admin.csrf, "{\"channel\":\"camera\",\"arg\":\"/dev/video0\"}");
		bool cam_ok = AsJson(r, 202, b);
		if(cam_ok) {
			bool ready_cam = WaitReady(admin, 25, ready);
			AsJson(App("GET", "/api/stats", admin.cookie, admin.csrf), 200, m);
			if(ready_cam)
				Check((int64)m["frames_fed"] > 5, "camera channel: real /dev/video0 frames reach the ring");
			else
				Cout() << "note  camera channel started but produced no frames in 25 s (device busy?): " << VideoFeedService::The().LastError() << "\n";
		}
		else
			Cout() << "note  camera channel refused: " << String(ValueMap(ParseJSON(r.body))["error"]) << "\n";

		// back to the pattern, then stop
		r = App("POST", "/api/channel", admin.cookie, admin.csrf, "{\"channel\":\"pattern\"}");
		Check(AsJson(r, 202, b) && String(b["channel"]) == "pattern", "the admin returns to the test pattern");
		Check(WaitReady(admin, 40, ready), "the pattern channel is ready again");
		r = App("POST", "/api/stop", admin.cookie, admin.csrf, "{}");
		Check(AsJson(r, 200, b) && !(bool)b["running"], "the admin stops the server");
		Check(App("GET", "/api/stats", admin.cookie, admin.csrf).status == 503 && App("GET", "/api/token", admin.cookie, admin.csrf).status == 503,
		      "stats and token report 503 while the server is stopped");
		Check(Live("/status").status == 0, "the live port is closed after Stop()");
		Check(AsJson(App("GET", "/api/state?autostart=0", admin.cookie, admin.csrf), 200, b) && !(bool)b["running"], "state shows stopped (no autostart with autostart=0)");
	}

	// a VideoServer started with --exit-with-parent ends when its parent is gone (no orphan streams after a portal crash)
	{
		Run("sh -c '" + GetEnv("VIDEOFEED_SERVER_BIN") + " --source " + pat + " --live --exit-with-parent --rtmp-port 0 --http-port 18463 --no-hls --no-mjpeg --bind 127.0.0.1 >/dev/null 2>&1 & sleep 2' ");
		bool gone = false;
		for(int i = 0; i < 20 && !gone; i++) {
			Sleep(500);
			gone = Run("ss -ltn | grep ':18463 '").Find("18463") < 0;
		}
		Check(gone, "a VideoServer started with --exit-with-parent stops after its parent exited");
	}

	// ---- MetaAccount SSO compatibility: the engine's session routes treat videofeed like the other composed sites ----
	{
		TheWebEngine().SetMetaSso(true);          // what --enable-meta-sso does for every composed site
		Reply login = Call(AUTH, VF_APP_PORT, "GET", "/session/login", String(), String(), String(), String());
		Check(login.status == 200 && login.body.Find("session/sso") >= 0 && login.body.Find("type=\"password\"") < 0,
		      "with SSO on the videofeed sign-in page offers MetaAccount and no local password form");
		TheWebEngine().SetMetaSso(false);
	}

	VideoFeedService::The().Stop();
	if(!helper_pid.IsEmpty()) system("kill " + helper_pid + " 2>/dev/null");
	DeleteFolderDeep(scratch);
	Cout() << "\n" << (checks - failures) << " of " << checks << " checks passed\n";
	SetExitCode(failures ? 1 : 0);
	_exit(failures ? 1 : 0);      // the host listener thread keeps running
}
