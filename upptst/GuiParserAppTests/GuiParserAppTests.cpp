#include <GuiParserApp/GuiParserApp.h>
#include <VideoFeedApp/VideoFeedApp.h>
#include <WebAppHost/WebAppHost.h>
#include <stdlib.h>
#include <unistd.h>

using namespace Upp;

static int checks = 0;
static int failures = 0;

static bool Check(bool cond, const String& what)
{
	checks++;
	if(cond)
		Cout() << "ok    " << what << "\n";
	else {
		failures++;
		Cout() << "FAILED: " << what << "\n";
	}
	return cond;
}

// ---------------------------------------------------------------------------
// Synthetic frames: black background, windows filled with a bright textured pattern.
// ---------------------------------------------------------------------------

struct Rng {
	uint32 s;
	Rng(int seed) : s((uint32)seed * 2654435761u + 12345u) {}
	uint32 Get(uint32 n) { s = s * 1664525u + 1013904223u; return (s >> 8) % n; }
};

struct Frame {
	int w, h;
	Buffer<byte> px;
	Frame(int w_, int h_) : w(w_), h(h_) { px.Alloc(w * h); memset(px, 0, w * h); }
	void Window(int x, int y, int ww, int hh, int base = 90, int amp = 40) {
		for(int j = 0; j < hh; j++)
			for(int i = 0; i < ww; i++) {
				int v = base + ((i / 7 + j / 5) % 3) * amp + ((i * 31 + j * 17) % 13);
				px[(y + j) * w + x + i] = (byte)min(255, v);
			}
	}
	void Hole(int x, int y, int ww, int hh, int v = 5) {       // a black area inside a window (dark UI)
		for(int j = 0; j < hh; j++) for(int i = 0; i < ww; i++) px[(y + j) * w + x + i] = (byte)v;
	}
	void Noise(int n, int seed) {
		Rng r(seed);
		for(int i = 0; i < n; i++) px[r.Get(w * h)] = 12 + (byte)r.Get(10);   // below the default threshold
	}
	void Speckle(int n, int seed) {                              // isolated bright pixels
		Rng r(seed);
		for(int i = 0; i < n; i++) px[r.Get(w * h)] = 200;
	}
};

static bool Near(const WindowBox& b, int x, int y, int w, int h, int tol)
{
	return abs(b.x - x) <= tol && abs(b.y - y) <= tol && abs(b.w - w) <= tol && abs(b.h - h) <= tol;
}

static Vector<WindowBox> Detect(const Frame& f, double scale = 1.0, DetectParams p = DetectParams())
{
	Vector<WindowBox> out;
	DetectWindows(f.px, f.w, f.h, scale, p, out);
	return out;
}

static void TestDetector()
{
	// 1. one table
	{
		Frame f(1920, 1080);
		f.Window(140, 90, 960, 640);
		Vector<WindowBox> v = Detect(f);
		Check(v.GetCount() == 1 && Near(v[0], 140, 90, 960, 640, 0), "detect: one 960x640 table at (140,90) is found with exact coordinates");
		Check(v.GetCount() == 1 && v[0].window_class == "PokerStars 960x640" && v[0].ratio == "3:2", "detect: it is named PokerStars 960x640 with ratio 3:2");
	}
	// 2. four tables of the four window classes
	{
		Frame f(4000, 2000);
		f.Window(50, 40, 960, 640);
		f.Window(1200, 80, 1024, 768);
		f.Window(2500, 60, 1280, 720);
		f.Window(60, 900, 1920, 1080);
		Vector<WindowBox> v = Detect(f);
		Check(v.GetCount() == 4, "detect: four tables of four classes are found (" + AsString(v.GetCount()) + ")");
		if(v.GetCount() == 4) {
			Check(Near(v[0], 50, 40, 960, 640, 0) && Near(v[1], 2500, 60, 1280, 720, 0) && Near(v[2], 1200, 80, 1024, 768, 0)
			      || Near(v[0], 50, 40, 960, 640, 0), "detect: the first box is the 960x640 table, exact");
			int ps = 0, bet = 0, gg = 0, pkr = 0;
			for(const WindowBox& b : v) {
				ps += b.window_class == "PokerStars 960x640" && Near(b, 50, 40, 960, 640, 0);
				bet += b.window_class == "Bet365 1024x768" && Near(b, 1200, 80, 1024, 768, 0) && b.ratio == "4:3";
				gg += b.window_class == "GGPoker 1280x720" && Near(b, 2500, 60, 1280, 720, 0) && b.ratio == "16:9";
				pkr += b.window_class == "PKR 1920x1080" && Near(b, 60, 900, 1920, 1080, 0) && b.ratio == "16:9";
			}
			Check(ps == 1 && bet == 1 && gg == 1 && pkr == 1, "detect: every table has its exact box, class (PokerStars, Bet365, GGPoker, PKR) and ratio");
		}
	}
	// 3. two and three tables
	{
		Frame f(1920, 1080);
		f.Window(40, 40, 800, 600);
		f.Window(900, 100, 960, 540);
		Vector<WindowBox> v = Detect(f);
		Check(v.GetCount() == 2 && Near(v[0], 40, 40, 800, 600, 0) && Near(v[1], 900, 100, 960, 540, 0), "detect: two tables (4:3 and 16:9) with exact boxes");
		f.Window(300, 700, 640, 360);
		v = Detect(f);
		Check(v.GetCount() == 3 && Near(v[2], 300, 700, 640, 360, 0) && v[2].window_class.IsEmpty() && v[2].ratio == "16:9",
		      "detect: a third 640x360 table is found, unclassified but 16:9");
	}
	// 4. rejections
	{
		Frame f(1920, 1080);
		f.Window(100, 100, 200, 120);       // too small
		f.Window(400, 100, 900, 200);       // too wide for any poker ratio
		f.Window(100, 500, 299, 400);       // narrower than the minimum width
		Check(Detect(f).GetCount() == 0, "filter: a 200x120 box, a 900x200 box and a 299-wide box are all dropped");
		Frame g(1920, 1080);
		g.Noise(20000, 5);
		g.Speckle(40, 9);
		Check(Detect(g).GetCount() == 0, "filter: dark compression noise and isolated bright pixels are not windows");
		Frame d(1920, 1080);
		d.Window(100, 100, 960, 640, 3, 2);   // luminance 3..19: darker than the threshold 24
		Check(Detect(d).GetCount() == 0, "threshold: a window darker than the black threshold is not seen");
		DetectParams low;
		low.threshold = 2;
		Vector<WindowBox> v = Detect(d, 1.0, low);
		Check(v.GetCount() == 1 && Near(v[0], 100, 100, 960, 640, 0), "threshold: lowering the black threshold to 2 finds it with exact coordinates");
	}
	// 5. window with dark areas inside still one window; gap keeps two windows apart
	{
		Frame f(1920, 1080);
		f.Window(100, 100, 960, 640);
		f.Hole(300, 300, 300, 200);
		Vector<WindowBox> v = Detect(f);
		Check(v.GetCount() == 1 && Near(v[0], 100, 100, 960, 640, 0), "detect: a dark area inside a window does not split or shrink it");
		Frame g(1920, 1080);
		g.Window(50, 50, 800, 600);
		g.Window(870, 50, 800, 600);        // 20 pixel gap
		Vector<WindowBox> w = Detect(g);
		Check(w.GetCount() == 2 && Near(w[0], 50, 50, 800, 600, 0) && Near(w[1], 870, 50, 800, 600, 0), "detect: two windows 20 pixels apart stay two windows");
	}
	// 6. analysis at reduced size, reported in source pixels
	{
		Frame f(960, 540);
		f.Window(70, 45, 480, 320);
		Vector<WindowBox> v = Detect(f, 2.0);
		Check(v.GetCount() == 1 && Near(v[0], 140, 90, 960, 640, 2) && v[0].window_class == "PokerStars 960x640",
		      "scale: a window found at half size is reported in source pixels (140,90,960,640)");
	}
	// 7. params
	{
		DetectParams p;
		String error;
		Check(p.Set("threshold", 500, error) && p.threshold == 254, "params: a threshold of 500 is clamped to 254");
		Check(p.Set("threshold", -5, error) && p.threshold == 1, "params: a negative threshold is clamped to 1");
		Check(!p.Set("nonsense", 1, error) && error.Find("unknown") >= 0, "params: an unknown name is refused");
		Check(!p.Set("alpha", std::numeric_limits<double>::quiet_NaN(), error), "params: NaN is refused");
		Check(p.Set("aspect_tol", 9, error) && p.aspect_tol == 0.5 && p.Set("alpha", 0, error) && p.alpha == 0.05, "params: tolerance and smoothing are clamped");
		DetectParams strict;
		strict.min_area = 700000;
		Frame f(1920, 1080);
		f.Window(100, 100, 960, 640);       // area 614400
		Check(Detect(f, 1.0, strict).GetCount() == 0 && Detect(f).GetCount() == 1, "params: a larger minimum area drops the 614400 pixel window");
		DetectParams tight;
		tight.aspect_tol = 0.02;
		Frame g(1920, 1080);
		g.Window(100, 100, 800, 470);       // 1.702: between 16:10 and 16:9
		Check(Detect(g, 1.0, tight).GetCount() == 0 && Detect(g).GetCount() == 1, "params: a tight aspect tolerance drops a box between two ratios");
	}
	// 8. rgb luminance
	{
		String rgb;
		for(int i = 0; i < 4; i++) { rgb.Cat((char)255); rgb.Cat((char)0); rgb.Cat((char)0); }
		String g = RgbToGray(rgb, 2, 2);
		Check(g.GetCount() == 4 && (byte)g[0] == 76, "rgb: red converts to luminance 76");
		Check(RgbToGray(rgb, 3, 3).IsEmpty(), "rgb: a wrong size gives nothing");
	}
}

static void TestTracker()
{
	DetectParams p;
	WindowTracker t;
	Vector<WindowBox> f;
	f.Add(WindowBox(100, 100, 960, 640));
	t.Update(f, p);
	Check(t.ConfirmedCount() == 0, "tracker: a window seen once is only a candidate");
	t.Update(f, p);
	Vector<TrackedWindow> c = t.Confirmed();
	Check(c.GetCount() == 1 && c[0].id == 1, "tracker: seen twice it is confirmed as Table 1");
	// jitter: raw coordinates jump by +-4, smoothed ones move less
	Rng r(3);
	double raw_var = 0, sm_var = 0;
	int n = 0;
	for(int i = 0; i < 60; i++) {
		Vector<WindowBox> g;
		int jx = (int)r.Get(9) - 4, jy = (int)r.Get(9) - 4;
		g.Add(WindowBox(100 + jx, 100 + jy, 960, 640));
		t.Update(g, p);
		c = t.Confirmed();
		if(i >= 10 && c.GetCount() == 1) {
			raw_var += (double)jx * jx;
			sm_var += (c[0].x - 100) * (c[0].x - 100);
			n++;
		}
	}
	Check(c.GetCount() == 1 && c[0].id == 1, "tracker: Table 1 keeps its id through 60 jittering frames");
	Check(n > 0 && sm_var < raw_var * 0.6, "tracker: the smoothed x jitters clearly less than the raw x (" + AsString(sm_var / max(n, 1)) + " vs " + AsString(raw_var / max(n, 1)) + ")");
	// second window
	Vector<WindowBox> two;
	two.Add(WindowBox(100, 100, 960, 640));
	two.Add(WindowBox(1200, 100, 640, 360));
	t.Update(two, p);
	Check(t.ConfirmedCount() == 1, "tracker: a new window is not confirmed on its first frame");
	t.Update(two, p);
	c = t.Confirmed();
	Check(c.GetCount() == 2 && c[0].id == 1 && c[1].id == 2, "tracker: the new window becomes Table 2 on its second frame, Table 1 unchanged");
	// order swap in the detections does not swap ids
	Vector<WindowBox> swapped;
	swapped.Add(WindowBox(1200, 100, 640, 360));
	swapped.Add(WindowBox(100, 100, 960, 640));
	t.Update(swapped, p);
	c = t.Confirmed();
	Check(c.GetCount() == 2 && c[0].x < 200 && c[1].x > 1000, "tracker: ids follow the windows, not the order of the detections");
	// disappearance: kept for max_missed frames
	Vector<WindowBox> one;
	one.Add(WindowBox(100, 100, 960, 640));
	for(int i = 0; i < p.max_missed; i++)
		t.Update(one, p);
	Check(t.ConfirmedCount() == 2, "tracker: a missing window is kept for " + AsString(p.max_missed) + " frames");
	t.Update(one, p);
	c = t.Confirmed();
	Check(c.GetCount() == 1 && c[0].id == 1, "tracker: one more missed frame drops Table 2");
	// id reuse
	Vector<WindowBox> third;
	third.Add(WindowBox(100, 100, 960, 640));
	third.Add(WindowBox(1300, 500, 800, 450));
	t.Update(third, p);
	t.Update(third, p);
	c = t.Confirmed();
	Check(c.GetCount() == 2 && c[1].id == 2, "tracker: the freed number 2 is reused for the next new window");
	// single-frame false detection is never confirmed
	WindowTracker u;
	Vector<WindowBox> real, ghost;
	real.Add(WindowBox(100, 100, 960, 640));
	ghost = clone(real);
	ghost.Add(WindowBox(1300, 600, 600, 400));
	u.Update(real, p); u.Update(real, p);
	u.Update(ghost, p);
	u.Update(real, p); u.Update(real, p);
	Check(u.ConfirmedCount() == 1, "tracker: a one-frame false detection never becomes a window");
	// a window that stays put with no detections at all for a long time is dropped, tracker cleared
	for(int i = 0; i < 30; i++) u.Update(Vector<WindowBox>(), p);
	Check(u.ConfirmedCount() == 0, "tracker: with nothing detected for 30 frames no window remains");
	Check(fabs(BoxIou(0, 0, 10, 10, 0, 0, 10, 10) - 1) < 1e-9 && BoxIou(0, 0, 10, 10, 20, 20, 5, 5) == 0
	      && fabs(BoxIou(0, 0, 10, 10, 5, 0, 10, 10) - 1.0 / 3) < 1e-9, "tracker: IoU of equal, disjoint and half-overlapping boxes is 1, 0 and 1/3");
}

// ---------------------------------------------------------------------------
// HTTP level (composed site) and live detection from a synthetic ffmpeg stream.
// --serve hosts the site for a browser run (accounts adm and viewer, password synthetic-password), no checks.
// ---------------------------------------------------------------------------

static const int GP_STOCK_PORT = 18323;
static const int GP_APP_PORT = 18457;
static One<WebServerHost> *s_gp_host = nullptr;
static String gp_host = "192.168.1.50";
static bool gp_serve = false;
static void GpHostMain() { (*s_gp_host)->Run(); }

struct GpReply {
	int    status = 0;
	String session_cookie;
	String content_type;
	String body;
};

static GpReply GpCall(const String& method, const String& path, const String& cookie, const String& csrf,
                      const String& body, const String& ctype)
{
	GpReply r;
	for(int attempt = 0; attempt < 100 && r.status == 0; attempt++) {
		TcpSocket s;
		s.Timeout(10000);
		if(!s.Connect("127.0.0.1", GP_APP_PORT)) {
			Sleep(100);
			continue;
		}
		StringBuffer req;
		req << method << ' ' << path << " HTTP/1.1\r\nHost: " << gp_host << ":" << GP_APP_PORT << "\r\nConnection: close\r\n";
		req << "Content-Type: " << ctype << "\r\nAccept: " << (path.StartsWith("/session/") ? "application/json" : "*/*") << "\r\n";
		if(cookie.GetCount())
			req << "Cookie: " << cookie << "\r\n";
		if(csrf.GetCount())
			req << "x-wf-csrf: " << csrf << "\r\n";
		req << "Content-Length: " << body.GetCount() << "\r\n\r\n" << body;
		s.Put(req);
		StringBuffer all;
		for(;;) {
			String chunk = s.Get(65536);
			if(chunk.IsEmpty())
				break;
			all.Cat(chunk);
		}
		String text = all;
		if(text.StartsWith("HTTP/1.1 "))
			r.status = ScanInt(text.Mid(9, 3));
		int head_end = text.Find("\r\n\r\n");
		String head = head_end >= 0 ? text.Left(head_end) : text;
		r.body = head_end >= 0 ? text.Mid(head_end + 4) : String();
		Vector<String> lines = Split(head, '\n');
		for(int i = 1; i < lines.GetCount(); i++) {
			String line = TrimBoth(lines[i]);
			int colon = line.Find(':');
			if(colon < 0)
				continue;
			String name = ToLower(TrimBoth(line.Left(colon))), value = TrimBoth(line.Mid(colon + 1));
			if(name == "set-cookie" && value.StartsWith("wfs_") && r.session_cookie.IsEmpty())
				r.session_cookie = value.Left(value.Find(';') < 0 ? value.GetCount() : value.Find(';'));
			else if(name == "content-type")
				r.content_type = value;
		}
	}
	return r;
}

static bool GpJson(const GpReply& r, int want, ValueMap& out)
{
	if(r.status != want)
		return false;
	try {
		out = ParseJSON(r.body);
	}
	catch(Exc&) {
		return false;
	}
	return true;
}


static String GraphSource()
{
	// 1920x1080 black, three tables: 960x640 at (60,40), 640x360 at (1100,60), 640x360 at (1100±30, 560)
	return "color=c=black:s=1920x1080:r=10[bg];"
	       "testsrc2=s=960x640:r=10[a];testsrc2=s=640x360:r=10[b];testsrc2=s=640x360:r=10[c];"
	       "[bg][a]overlay=x=60:y=40[t1];[t1][b]overlay=x=1100:y=60[t2];[t2][c]overlay=x='1100+30*sin(t)':y=560";
}

static void TestHttp()
{
	String error;
	String scratch = GetTempFileName("GuiParserHttp");
	RealizeDirectory(scratch);
	bool have_ffmpeg = system("ffmpeg -version >/dev/null 2>&1") == 0 && system("ffprobe -version >/dev/null 2>&1") == 0;
	static String live_source = "lavfi:" + GraphSource();
	if(!gp_serve && have_ffmpeg)
		setenv("GUIPARSER_SOURCE", live_source, 1);
	if(gp_serve) {
		setenv("VIDEOFEED_HTTP_PORT", "18458", 1);
		setenv("VIDEOFEED_MEDIA_DIR", "/tmp/kilo/gp/media", 1);
	}
	WebServer s;
	s.Enable("guiparser", error);
	Vector<String> flags;
	flags << "--port" << AsString(GP_STOCK_PORT) << "--guiparser-port" << AsString(GP_APP_PORT)
	      << "--site-dir" << scratch << "--public-host" << gp_host;
	if(!s.ParseArgs(flags, error)) {
		Check(false, "http: flags parse (" + error + ")");
		return;
	}
	s_gp_host = new One<WebServerHost>;
	s_gp_host->Create();
	Check(s.Compose(**s_gp_host, error), "http: guiparser composes (" + error + ")");
	Check(s.SetUser("guiparser", "viewer", "synthetic-password", error), "http: a viewer account is written");
	EngineSite *site = TheWebEngine().FindSite("guiparser");
	if(!site) { Check(false, "http: the site is composed"); return; }
	{
		Vector<String> roles;
		roles.Add("admin");
		String uid;
		bool existed = false;
		StoreResult cr = site->Accounts().CreateUser("adm", "synthetic-password", "adm", roles, uid, existed);
		Check((bool)cr, "http: an admin account is written");
	}
	static Thread host_thread;
	host_thread.Run(GpHostMain);
	if(gp_serve) {
		Cout() << "serving GuiParserApp on port " << GP_APP_PORT << " (accounts adm / viewer, password synthetic-password)\n";
		for(;;)
			Sleep(1000);
	}
	const String form = "application/x-www-form-urlencoded", json = "application/json";
	GpReply anon = GpCall("GET", "/api/state", "", "", "", form);
	Check(anon.status == 401, "http: without a session api/state is 401 (status " + AsString(anon.status) + ")");
	GpReply login = GpCall("POST", "/session/login", "", "", "username=viewer&password=synthetic-password", form);
	ValueMap lb;
	Check(GpJson(login, 200, lb) && login.session_cookie.StartsWith("wfs_guiparser="), "http: the viewer signs in");
	String cookie = login.session_cookie, csrf = String(lb["csrf"]);
	GpReply alogin = GpCall("POST", "/session/login", "", "", "username=adm&password=synthetic-password", form);
	ValueMap alb;
	Check(GpJson(alogin, 200, alb), "http: the admin signs in");
	String acookie = alogin.session_cookie, acsrf = String(alb["csrf"]);

	GpReply page = GpCall("GET", "/", cookie, csrf, "", form);
	Check(page.status == 200 && page.body.Find("id=\"gp-overlay\"") >= 0 && page.body.Find("id=\"gp-threshold\"") >= 0
	      && page.body.Find("id=\"gp-min_area\"") >= 0 && page.body.Find("id=\"gp-aspect_tol\"") >= 0 && page.body.Find("id=\"gp-metrics\"") >= 0
	      && page.body.Find("id=\"gp-list\"") >= 0 && page.body.Find("js/guiparser") >= 0,
	      "page: the live view, overlay canvas, window list, the three tuning sliders and the metrics are there");
	Check(GpCall("GET", "/", "", "", "", form).body.Find("id=\"gp-overlay\"") < 0, "page: without a session there is no viewer");
	GpReply js = GpCall("GET", "/js/guiparser", cookie, csrf, "", form);
	Check(js.status == 200 && js.body.Find("api/windows") >= 0 && js.body.Find("mjpeg") >= 0, "page: the script route serves the overlay script");

	ValueMap st;
	GpReply state = GpCall("GET", "/api/state", cookie, csrf, "", form);
	Check(GpJson(state, 200, st) && (int)ValueMap(st["params"])["threshold"] == 24 && (int)ValueMap(st["params"])["min_w"] == 300
	      && !(bool)st["is_admin"], "api: state carries the default tuning (threshold 24) and is_admin false for a viewer");
	Check(GpCall("POST", "/api/feed/start", cookie, csrf, "{\"channel\":\"poker\"}", json).status == 403, "api: starting the feed needs the admin role");
	Check(GpCall("POST", "/api/feed/stop", cookie, csrf, "{}", json).status == 403, "api: stopping the feed needs the admin role");

	// stateless detection of a posted frame
	Frame f(1280, 720);
	f.Window(100, 60, 640, 480);
	f.Window(800, 100, 400, 300);
	String body((const char *)~f.px, f.w * f.h);
	ValueMap det;
	GpReply d1 = GpCall("POST", "/api/detect?w=1280&h=720", cookie, csrf, body, "application/octet-stream");
	Check(GpJson(d1, 200, det) && ValueArray(det["windows"]).GetCount() == 2
	      && (int)ValueMap(ValueArray(det["windows"])[0])["x"] == 100 && (int)ValueMap(ValueArray(det["windows"])[0])["w"] == 640
	      && String(ValueMap(ValueArray(det["windows"])[1])["name"]) == "Table 2", "api: detect finds the two posted windows with exact boxes");
	GpReply d2 = GpCall("POST", "/api/detect?w=1280&h=720&min_area=300000", cookie, csrf, body, "application/octet-stream");
	Check(GpJson(d2, 200, det) && ValueArray(det["windows"]).GetCount() == 1, "api: a min_area in the query drops the smaller window");
	GpReply d3 = GpCall("POST", "/api/detect?w=1280&h=700", cookie, csrf, body, "application/octet-stream");
	Check(d3.status == 400, "api: a body that does not match w x h is refused");
	Check(GpCall("POST", "/api/detect?w=3&h=3", cookie, csrf, "123456789", "application/octet-stream").status == 400, "api: a tiny frame size is refused");
	Check(GpCall("POST", "/api/detect?w=1280&h=720", "", "", body, "application/octet-stream").status == 401, "api: detect without a session is 401");
	Check(GpCall("POST", "/api/detect?w=1280&h=720", cookie, "", body, "application/octet-stream").status != 200, "api: detect without the CSRF token is refused");
	String rgb;
	for(int i = 0; i < f.w * f.h; i++) { char g = (char)f.px[i]; rgb.Cat(g); rgb.Cat(g); rgb.Cat(g); }
	GpReply d4 = GpCall("POST", "/api/detect?w=1280&h=720&format=rgb", cookie, csrf, rgb, "application/octet-stream");
	Check(GpJson(d4, 200, det) && ValueArray(det["windows"]).GetCount() == 2, "api: an rgb frame is accepted too");

	// tuning
	ValueMap pm;
	GpReply p1 = GpCall("POST", "/api/params", cookie, csrf, "{\"threshold\":30,\"min_area\":50000}", json);
	Check(GpJson(p1, 200, pm) && (int)ValueMap(pm["params"])["threshold"] == 30 && (int)ValueMap(pm["params"])["min_area"] == 50000, "api: tuning is changed");
	GpReply p2 = GpCall("POST", "/api/params", cookie, csrf, "{\"threshold\":1000}", json);
	Check(GpJson(p2, 200, pm) && (int)ValueMap(pm["params"])["threshold"] == 254, "api: an out-of-range threshold is clamped");
	Check(GpCall("POST", "/api/params", cookie, csrf, "{\"bogus\":1}", json).status == 400, "api: an unknown tuning name is refused");
	Check(GpCall("POST", "/api/params", cookie, csrf, "{\"threshold\":\"high\"}", json).status == 400, "api: a non-numeric tuning value is refused");
	Check(GpCall("POST", "/api/params", cookie, csrf, "[1]", json).status == 400, "api: a body that is not an object is refused");
	Check(GpCall("POST", "/api/params", cookie, "", "{\"threshold\":40}", json).status != 200, "api: tuning without the CSRF token is refused");
	GpCall("POST", "/api/params", cookie, csrf, "{\"threshold\":24,\"min_area\":60000}", json);

	// live detection from the synthetic stream
	if(!have_ffmpeg) {
		Cout() << "skip  live detection (ffmpeg / ffprobe not found)\n";
		return;
	}
	ValueArray wins;
	ValueMap live;
	bool three = false;
	int64 deadline = msecs() + 25000;
	while(msecs() < deadline) {
		GpReply w = GpCall("GET", "/api/windows", cookie, csrf, "", form);
		if(GpJson(w, 200, live)) {
			wins = live["windows"];
			if(wins.GetCount() == 3) { three = true; break; }
		}
		Sleep(300);
	}
	if(!three) {
		GpReply dbg = GpCall("GET", "/api/windows", cookie, csrf, "", form);
		Cout() << "debug: " << dbg.body << "\n";
	}
	Check(three, "live: three table windows are found in the synthetic 1920x1080 stream (" + AsString(wins.GetCount()) + ")");
	if(three) {
		ValueMap a = wins[0], b = wins[1], c = wins[2];
		Check(String(a["name"]) == "Table 1" && String(b["name"]) == "Table 2" && String(c["name"]) == "Table 3", "live: they are Table 1, 2, 3");
		Check(abs((int)a["x"] - 60) <= 6 && abs((int)a["y"] - 40) <= 6 && abs((int)a["w"] - 960) <= 8 && abs((int)a["h"] - 640) <= 8 && String(a["window_class"]) == "PokerStars 960x640",
		      "live: Table 1 is the 960x640 PokerStars window at (60,40)");
		Check(abs((int)b["x"] - 1100) <= 6 && abs((int)b["y"] - 60) <= 6 && abs((int)b["w"] - 640) <= 8 && String(b["ratio"]) == "16:9",
		      "live: Table 2 is the 640x360 window at (1100,60)");
		Check((int)c["x"] >= 1060 && (int)c["x"] <= 1140 && abs((int)c["y"] - 560) <= 6 && abs((int)c["w"] - 640) <= 8, "live: Table 3 is the moving 640x360 window near (1100,560)");
		ValueMap lm = ValueMap(live["metrics"]);
		Check((bool)lm["running"] && (int)lm["frame_w"] == 1920 && (int)lm["frame_h"] == 1080 && (double)lm["fps"] > 2.0 && (double)lm["detect_ms"] > 0
		      && (int)lm["tables"] == 3 && String(lm["source"]).Find("t=") < 0, "live: metrics show fps, the detector time, 1920x1080 and 3 tables, no token in the source text");
		// the moving window keeps its id while its x changes
		int x0 = (int)c["x"], xmin = x0, xmax = x0;
		bool ids_ok = true;
		for(int i = 0; i < 12; i++) {
			Sleep(250);
			ValueMap w2;
			if(!GpJson(GpCall("GET", "/api/windows", cookie, csrf, "", form), 200, w2)) continue;
			ValueArray a2 = w2["windows"];
			if(a2.GetCount() != 3) { ids_ok = false; continue; }
			ValueMap t3 = a2[2];
			ids_ok = ids_ok && String(t3["name"]) == "Table 3";
			xmin = min(xmin, (int)t3["x"]); xmax = max(xmax, (int)t3["x"]);
		}
		Check(ids_ok && xmax - xmin >= 8, "live: the moving window stays Table 3 while its x moves by " + AsString(xmax - xmin) + " pixels");
		// tuning acts on the live stream: a huge minimum area removes every window, then they return
		GpCall("POST", "/api/params", cookie, csrf, "{\"min_area\":1500000}", json);
		bool none = false;
		for(int i = 0; i < 40 && !none; i++) {
			Sleep(250);
			ValueMap w3;
			none = GpJson(GpCall("GET", "/api/windows", cookie, csrf, "", form), 200, w3) && ValueArray(w3["windows"]).GetCount() == 0;
		}
		Check(none, "live: raising the minimum area to 1.5 Mpx removes all windows within a few seconds");
		GpCall("POST", "/api/params", cookie, csrf, "{\"min_area\":60000}", json);
		bool back = false;
		for(int i = 0; i < 40 && !back; i++) {
			Sleep(250);
			ValueMap w3;
			back = GpJson(GpCall("GET", "/api/windows", cookie, csrf, "", form), 200, w3) && ValueArray(w3["windows"]).GetCount() == 3;
		}
		Check(back, "live: restoring it brings the three windows back");
	}
}

CONSOLE_APP_MAIN
{
	for(const String& a : CommandLine())
		if(a == "--serve")
			gp_serve = true;
	if(GetEnv("GP_PUBLIC_HOST").GetCount())
		gp_host = GetEnv("GP_PUBLIC_HOST");
	if(!gp_serve) {
		TestDetector();
		TestTracker();
		WebApp *app = CreateWebapp("guiparser");
		Check(app && app->Id() == "guiparser" && app->DefaultPort() == 18450, "webapp: guiparser is registered and defaults to port 18450");
		delete app;
	}
	TestHttp();
	Cout() << "\nchecks: " << checks << ", failures: " << failures << "\n";
	Cout().Flush();
	_Exit(failures ? 1 : 0);
}
