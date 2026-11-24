#include <limits>
#include <AnnotateApp/AnnotateApp.h>
#include <WebAppHost/WebAppHost.h>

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

static WindowClass Window(const String& id, int w, int h, AnnPoint a, AnnPoint b, AnnPoint c)
{
	WindowClass wc;
	wc.id = id;
	wc.name = "Window " + id;
	wc.width = w;
	wc.height = h;
	wc.anchors.Add(a);
	wc.anchors.Add(b);
	wc.anchors.Add(c);
	return wc;
}

static bool SameRect(const AnnRect& r, int x, int y, int w, int h)
{
	return r.x == x && r.y == y && r.w == w && r.h == h;
}

// ---------------------------------------------------------------------------
// HTTP level: the snap, rescale and extrapolate endpoints through a composed AnnotateApp site.
// The host runs on a worker thread the way the program does (Run finalizes the Skylark views, which the
// engine gateway needs). The stock port is a test port; the app keeps its own DefaultPort (18430).
// ---------------------------------------------------------------------------

static const int ANN_STOCK_PORT = 18321;
static const int ANN_APP_PORT = 18436;   // test port: the real app (18430) may be running
static One<WebServerHost> *s_ann_host = nullptr;
static String ann_host = "192.168.1.50";
static bool   ann_serve = false;   // --serve: seed a demo frame and host the site for a browser, no checks
static void AnnHostMain() { (*s_ann_host)->Run(); }

struct AnnReply {
	int    status = 0;
	String session_cookie;   // "name=value" of the wfs_ Set-Cookie
	String body;
};

// Raw HTTP/1.1 exchange on loopback. The Host is the site public authority, which the gateway pins.
static AnnReply AnnCall(const String& method, const String& path, const String& cookie, const String& csrf,
                        const String& accept, const String& body, const String& ctype)
{
	AnnReply r;
	for(int attempt = 0; attempt < 100 && r.status == 0; attempt++) {
		TcpSocket s;
		s.Timeout(10000);
		if(!s.Connect("127.0.0.1", ANN_APP_PORT)) {
			Sleep(100);
			continue;
		}
		StringBuffer req;
		req << method << ' ' << path << " HTTP/1.1\r\nHost: " << ann_host << ":" << ANN_APP_PORT << "\r\nConnection: close\r\n";
		req << "Content-Type: " << ctype << "\r\n";
		if(accept.GetCount())
			req << "Accept: " << accept << "\r\n";
		if(cookie.GetCount())
			req << "Cookie: " << cookie << "\r\n";
		if(csrf.GetCount())
			req << "x-wf-csrf: " << csrf << "\r\n";
		req << "Content-Length: " << body.GetCount() << "\r\n\r\n" << body;
		s.Put(req);
		StringBuffer all;
		String data;
		while((data = s.Get(4096)).GetCount())
			all << data;
		String text = all;
		int q = text.Find("\r\n\r\n");
		if(q < 0) {
			Sleep(100);
			continue;
		}
		r.body = text.Mid(q + 4);
		Vector<String> lines = Split(text.Left(q), '\n');
		if(lines.GetCount()) {
			Vector<String> st = Split(lines[0], ' ');
			if(st.GetCount() >= 2)
				r.status = ScanInt(st[1]);
		}
		for(int i = 1; i < lines.GetCount(); i++) {
			String line = TrimBoth(lines[i]);
			int c = line.Find(':');
			if(c < 0 || ToLower(TrimBoth(line.Left(c))) != "set-cookie")
				continue;
			String value = TrimBoth(line.Mid(c + 1));
			if(value.StartsWith("wfs_") && r.session_cookie.IsEmpty())
				r.session_cookie = value.Left(value.Find(';') < 0 ? value.GetCount() : value.Find(';'));
		}
	}
	return r;
}

// True when the reply has the wanted status and a JSON body, which goes to out.
static bool AnnJson(const AnnReply& r, int want, ValueMap& out)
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

static void TestHttpOperations()
{
	String error;
	String scratch = GetTempFileName("AnnotateAppHttp");
	RealizeDirectory(scratch);
	WebServer s;
	s.Enable("AnnotateApp", error);
	Vector<String> flags;
	flags << "--port" << AsString(ANN_STOCK_PORT) << "--AnnotateApp-port" << AsString(ANN_APP_PORT) << "--site-dir" << scratch << "--public-host" << ann_host;
	if(!s.ParseArgs(flags, error)) {
		Check(false, "http: flags parse (" + error + ")");
		return;
	}
	s_ann_host = new One<WebServerHost>;
	s_ann_host->Create();
	Check(s.Compose(**s_ann_host, error), "http: AnnotateApp composes (" + error + ")");
	Check(s.SetUser("AnnotateApp", "ann", "synthetic-password", error), "http: an annotator account is written");

	EngineSite *site = TheWebEngine().FindSite("AnnotateApp");
	if(!site) {
		Check(false, "http: the site is composed under its id");
		return;
	}
	AnnotateStore st(site->id, site->data_root);
	Check((bool)st.PutWindowClass(Window("cls", 100, 100, AnnPoint(0, 0), AnnPoint(100, 0), AnnPoint(0, 100)), RecordAbsent()),
	      "http: window class cls is stored for the operations");

	static Thread host_thread; // lives to process exit: the listener keeps serving until _Exit
	host_thread.Run(AnnHostMain);
	if(ann_serve) {
		// A 960x640 table picture (RGB): green felt, an oval, card and seat boxes, so regions are visible on it.
		const int W = 960, H = 640;
		String img;
		img.Reserve(W * H * 3);
		for(int y = 0; y < H; y++)
			for(int x = 0; x < W; x++) {
				double dx = (x - W / 2) / 380.0, dy = (y - H / 2) / 230.0;
				bool oval = dx * dx + dy * dy < 1.0;
				bool card = (y > 270 && y < 340 && ((x > 300 && x < 360) || (x > 380 && x < 440) || (x > 460 && x < 520) || (x > 540 && x < 600) || (x > 620 && x < 680)));
				img.Cat((char)(card ? 240 : oval ? 30 : 60));
				img.Cat((char)(card ? 240 : oval ? 110 : 40));
				img.Cat((char)(card ? 230 : oval ? 50 : 30));
			}
		WindowClass big = Window("poker960", W, H, AnnPoint(0, 0), AnnPoint(W, 0), AnnPoint(0, H));
		big.name = "PokerStars 960x640";
		Check((bool)st.PutWindowClass(big, RecordAbsent()), "serve: window class poker960");
		BlobStore blobs(site->id, site->data_root, "annotate-blobs", BlobStore::DefaultMaxBytes);
		BlobRecord stored;
		Check((bool)blobs.Put("tbl1", img, "application/x-raw-rgb8", W, H, String(), RecordAbsent(), stored), "serve: image blob");
		Frame df;
		df.id = "demo";
		df.window_class = "poker960";
		df.image_blob = "tbl1";
		df.content_type = "application/x-raw-rgb8";
		const char *names[] = { "board", "Board", "players", "Players", "pots", "Pots", "buttons", "Buttons" };
		for(int i = 0; i < 8; i += 2) {
			FrameLayer l;
			l.id = names[i]; l.name = names[i + 1];
			df.layers.Add(l);
		}
		Check((bool)st.PutFrame(df, RecordAbsent()), "serve: frame demo");
		struct Seed { const char *id, *layer, *label, *group; int x, y, w, h; };
		static const Seed seeds[] = {
			{ "flop1", "board", "flop1", "", 300, 270, 60, 70 }, { "flop2", "board", "flop2", "", 380, 270, 60, 70 },
			{ "flop3", "board", "flop3", "", 460, 270, 60, 70 }, { "s1name", "players", "seat1_name", "seat1", 420, 520, 120, 24 },
			{ "s2name", "players", "seat2_name", "seat2", 60, 330, 120, 24 }, { "pot", "pots", "main_pot", "", 430, 220, 100, 24 } };
		for(const Seed& sd : seeds) {
			Region rg;
			rg.id = sd.id; rg.frame = "demo"; rg.layer = sd.layer; rg.label = sd.label; rg.slot_group = sd.group;
			rg.rect = AnnRect(sd.x, sd.y, sd.w, sd.h);
			Check((bool)st.PutRegion(rg, RecordAbsent()), String("serve: region ") + sd.id);
		}
		Cout() << "serving AnnotateApp on port " << ANN_APP_PORT << " (account ann, password synthetic-password, frame demo)\n";
		for(;;)
			Sleep(1000);
	}
	const String form = "application/x-www-form-urlencoded";
	const String json = "application/json";

	AnnReply login = AnnCall("POST", "/session/login", "", "", json, "username=ann&password=synthetic-password", form);
	ValueMap login_body;
	Check(AnnJson(login, 200, login_body) && login.session_cookie.StartsWith("wfs_annotateapp=")
	      && String(login_body["csrf"]).GetCount(),
	      "http: the annotator signs in and gets a session cookie and a CSRF token");
	String cookie = login.session_cookie;
	String csrf = String(login_body["csrf"]);

	// Predicted inputs: each must be refused with 400 and the name of the offending field.
	AnnReply snap_big = AnnCall("POST", "/api/ops/snap", cookie, csrf, "", "{\"window_class\":\"cls\",\"x\":4294967301,\"y\":0,\"max_distance\":5}", json);
	Check(snap_big.status == 400 && snap_big.body.Find("x must be a whole number") >= 0,
	      "http: snap with x=4294967301 is refused with 400 and x named (status " + AsString(snap_big.status) + ")");
	AnnReply rescale_big = AnnCall("POST", "/api/ops/rescale", cookie, csrf, "", "{\"from\":\"cls\",\"to\":\"cls\",\"rect\":{\"x\":4294967301,\"y\":0,\"w\":10,\"h\":10}}", json);
	Check(rescale_big.status == 400 && rescale_big.body.Find("rect.x must be a whole number") >= 0,
	      "http: rescale with rect.x=4294967301 is refused with 400 and rect.x named (status " + AsString(rescale_big.status) + ")");
	AnnReply extrap_big = AnnCall("POST", "/api/ops/extrapolate", cookie, csrf, "", "{\"centre\":{\"x\":4294967296,\"y\":0},\"seed\":{\"x\":0,\"y\":0},\"step\":60,\"count\":6}", json);
	Check(extrap_big.status == 400 && extrap_big.body.Find("centre.x must be a whole number") >= 0,
	      "http: extrapolate with centre.x=4294967296 is refused with 400 and centre.x named (status " + AsString(extrap_big.status) + ")");
	AnnReply extrap_step = AnnCall("POST", "/api/ops/extrapolate", cookie, csrf, "", "{\"centre\":{\"x\":0,\"y\":0},\"seed\":{\"x\":10,\"y\":0},\"step\":1e308,\"count\":4}", json);
	Check(extrap_step.status == 400 && extrap_step.body.Find("step must be a finite angle") >= 0,
	      "http: extrapolate with a step of 1e308 is refused with 400 and the step named");

	// Normal requests still succeed.
	ValueMap snap_ok, rescale_ok, extrap_ok;
	AnnReply snap = AnnCall("POST", "/api/ops/snap", cookie, csrf, "", "{\"window_class\":\"cls\",\"x\":1,\"y\":1,\"max_distance\":5}", json);
	Check(AnnJson(snap, 200, snap_ok) && (bool)snap_ok["snapped"] && (int)snap_ok["x"] == 0 && (int)snap_ok["y"] == 0,
	      "http: a normal snap returns 200 with the anchor it snapped to");
	AnnReply rescale = AnnCall("POST", "/api/ops/rescale", cookie, csrf, "", "{\"from\":\"cls\",\"to\":\"cls\",\"rect\":{\"x\":10,\"y\":10,\"w\":20,\"h\":20}}", json);
	Check(AnnJson(rescale, 200, rescale_ok) && (int)rescale_ok["x"] == 10 && (int)rescale_ok["w"] == 20,
	      "http: a normal rescale returns 200 with the rectangle");
	AnnReply extrap = AnnCall("POST", "/api/ops/extrapolate", cookie, csrf, "", "{\"centre\":{\"x\":100,\"y\":100},\"seed\":{\"x\":200,\"y\":100},\"step\":90,\"count\":4}", json);
	Check(AnnJson(extrap, 200, extrap_ok) && ValueArray(extrap_ok["slots"]).GetCount() == 4,
	      "http: a normal extrapolate returns 200 with four slots");

	// ---- Task 07: canvas page, detail route, polygon regions, save and delete over HTTP ----
	String raw;
	for(int i = 0; i < 100 * 100; i++)
		raw.Cat((char)(i % 251));
	AnnReply up = AnnCall("POST", "/blobs/img1?width=100&height=100", cookie, csrf, "", raw, "application/x-raw-gray8");
	Check(up.status == 201, "canvas: the frame image uploads as a raw gray blob (status " + AsString(up.status) + ")");
	Frame fr;
	fr.id = "f1";
	fr.window_class = "cls";
	fr.image_blob = "img1";
	fr.content_type = "application/x-raw-gray8";
	FrameLayer lb, lp;
	lb.id = "board"; lb.name = "Board";
	lp.id = "players"; lp.name = "Players";
	fr.layers.Add(lb);
	fr.layers.Add(lp);
	Check((bool)st.PutFrame(fr, RecordAbsent()), "canvas: frame f1 with layers board and players is stored");

	AnnReply page = AnnCall("GET", "/frame/f1", cookie, csrf, "text/html", "", json);
	Check(page.status == 200 && page.body.Find("id=\"an-canvas\"") >= 0 && page.body.Find("data-tool=\"bbox\"") >= 0
	      && page.body.Find("data-tool=\"polygon\"") >= 0 && page.body.Find("data-tool=\"select\"") >= 0
	      && page.body.Find("data-tool=\"delete\"") >= 0 && page.body.Find("Save Regions") >= 0 && page.body.Find("Export crops") >= 0
	      && page.body.Find("js/annotate") >= 0 && page.body.Find("window.AN=") >= 0,
	      "canvas: the frame page has the canvas, the four tools, Save Regions and Export crops");
	AnnReply js = AnnCall("GET", "/js/annotate", cookie, csrf, "", "", json);
	Check(js.status == 200 && js.body.Find("api/regions") >= 0 && js.body.Find("SeatBase") < 0 && js.body.Find("SEAT") >= 0,
	      "canvas: the script route serves the editor script");
	AnnReply nojs = AnnCall("GET", "/frame/f1", "", "", "text/html", "", json);
	Check(nojs.body.Find("id=\"an-canvas\"") < 0, "canvas: without a session the page has no canvas");

	ValueMap det;
	AnnReply d1 = AnnCall("GET", "/api/frames/detail/f1", cookie, csrf, "", "", json);
	Check(AnnJson(d1, 200, det) && (int)ValueMap(det["image"])["width"] == 100 && String(ValueMap(det["image"])["blob"]) == "img1"
	      && ValueArray(ValueMap(det["frame"])["layers"]).GetCount() == 2 && (int)ValueMap(det["window_class"])["height"] == 100,
	      "canvas: detail returns the image size, layers and window class");
	AnnReply d404 = AnnCall("GET", "/api/frames/detail/nope", cookie, csrf, "", "", json);
	Check(d404.status == 404, "canvas: detail of an unknown frame is 404");
	AnnReply raw_get = AnnCall("GET", "/blobs/img1", cookie, csrf, "", "", json);
	Check(raw_get.status == 200 && raw_get.body.GetCount() == 10000 && raw_get.body == raw,
	      "canvas: the raw pixels are served back byte for byte");

	// A bbox region saved as the canvas does it: no revision for a new record.
	ValueMap put1;
	AnnReply r1 = AnnCall("POST", "/api/regions", cookie, csrf, "",
	      "{\"id\":\"rg1\",\"frame\":\"f1\",\"layer\":\"board\",\"rect\":{\"x\":10,\"y\":20,\"w\":30,\"h\":15},\"polygon\":[],\"label\":\"flop1\",\"slot_group\":\"\",\"text_hint\":\"\"}", json);
	Check(AnnJson(r1, 201, put1) && String(put1["revision"]).GetCount(), "canvas: a new bbox region is saved and answers with its revision");
	// A polygon region: the rect is its bounding box.
	AnnReply r2 = AnnCall("POST", "/api/regions", cookie, csrf, "",
	      "{\"id\":\"rg2\",\"frame\":\"f1\",\"layer\":\"players\",\"rect\":{\"x\":50,\"y\":50,\"w\":20,\"h\":30},\"polygon\":[{\"x\":50,\"y\":50},{\"x\":70,\"y\":60},{\"x\":55,\"y\":80}],\"label\":\"seat1_name\",\"slot_group\":\"seat1\",\"text_hint\":\"\"}", json);
	Check(r2.status == 201, "canvas: a polygon region is saved (status " + AsString(r2.status) + ")");
	AnnReply r2bad = AnnCall("POST", "/api/regions", cookie, csrf, "",
	      "{\"id\":\"rg3\",\"frame\":\"f1\",\"layer\":\"players\",\"rect\":{\"x\":0,\"y\":0,\"w\":5,\"h\":5},\"polygon\":[{\"x\":50,\"y\":50},{\"x\":70,\"y\":60},{\"x\":55,\"y\":80}],\"label\":\"x\"}", json);
	Check(r2bad.status == 400 && r2bad.body.Find("bounding box") >= 0, "canvas: a polygon whose rect is not its bounding box is refused");
	AnnReply r2out = AnnCall("POST", "/api/regions", cookie, csrf, "",
	      "{\"id\":\"rg4\",\"frame\":\"f1\",\"layer\":\"players\",\"rect\":{\"x\":90,\"y\":90,\"w\":20,\"h\":20},\"label\":\"out\"}", json);
	Check(r2out.status == 400, "canvas: a region outside the window class is refused");
	AnnReply r2two = AnnCall("POST", "/api/regions", cookie, csrf, "",
	      "{\"id\":\"rg5\",\"frame\":\"f1\",\"layer\":\"players\",\"rect\":{\"x\":0,\"y\":0,\"w\":9,\"h\":9},\"polygon\":[{\"x\":0,\"y\":0},{\"x\":9,\"y\":9}],\"label\":\"two\"}", json);
	Check(r2two.status == 400 && r2two.body.Find("3 to 256") >= 0, "canvas: a polygon of two points is refused");

	// Moving the bbox: update with the current revision; a stale revision conflicts.
	String rev1 = String(put1["revision"]);
	ValueMap put1b;
	AnnReply r1b = AnnCall("POST", "/api/regions?revision=" + rev1, cookie, csrf, "",
	      "{\"id\":\"rg1\",\"frame\":\"f1\",\"layer\":\"board\",\"rect\":{\"x\":12,\"y\":22,\"w\":30,\"h\":15},\"label\":\"flop1\"}", json);
	Check(AnnJson(r1b, 201, put1b) && String(put1b["revision"]) != rev1, "canvas: a dragged region saves with its revision and gets a new one");
	AnnReply r1stale = AnnCall("POST", "/api/regions?revision=" + rev1, cookie, csrf, "",
	      "{\"id\":\"rg1\",\"frame\":\"f1\",\"layer\":\"board\",\"rect\":{\"x\":1,\"y\":1,\"w\":30,\"h\":15},\"label\":\"flop1\"}", json);
	Check(r1stale.status == 409, "canvas: a stale revision is a 409 conflict");

	ValueMap lst;
	AnnReply l1 = AnnCall("GET", "/api/frames/regions/f1", cookie, csrf, "", "", json);
	ValueArray rows = AnnJson(l1, 200, lst) ? ValueArray(lst["regions"]) : ValueArray();
	bool poly_ok = false, moved_ok = false;
	for(int i = 0; i < rows.GetCount(); i++) {
		ValueMap m = rows[i];
		if(String(m["id"]) == "rg2")
			poly_ok = ValueArray(m["polygon"]).GetCount() == 3 && (int)ValueMap(ValueArray(m["polygon"])[1])["x"] == 70;
		if(String(m["id"]) == "rg1")
			moved_ok = (int)ValueMap(m["rect"])["x"] == 12;
	}
	Check(rows.GetCount() == 2 && poly_ok && moved_ok, "canvas: the list returns both regions, the polygon points and the moved rect");

	// Delete takes the current revision.
	AnnReply del_no = AnnCall("POST", "/api/regions/delete", cookie, csrf, "", "{\"id\":\"rg1\"}", json);
	Check(del_no.status == 400, "canvas: deleting without a revision is refused");
	AnnReply del_stale = AnnCall("POST", "/api/regions/delete?revision=" + rev1, cookie, csrf, "", "{\"id\":\"rg1\"}", json);
	Check(del_stale.status == 409, "canvas: deleting with a stale revision is a 409");
	AnnReply del_ok = AnnCall("POST", "/api/regions/delete?revision=" + String(put1b["revision"]), cookie, csrf, "", "{\"id\":\"rg1\"}", json);
	Check(del_ok.status == 200, "canvas: deleting with the current revision succeeds (status " + AsString(del_ok.status) + ")");
	ValueMap lst2;
	AnnReply l2 = AnnCall("GET", "/api/frames/regions/f1", cookie, csrf, "", "", json);
	Check(AnnJson(l2, 200, lst2) && ValueArray(lst2["regions"]).GetCount() == 1, "canvas: one region is left after the delete");
	AnnReply nocsrf = AnnCall("POST", "/api/regions/delete?revision=x", cookie, "", "", "{\"id\":\"rg2\"}", json);
	Check(nocsrf.status == 403 || nocsrf.status == 400 || nocsrf.status == 401, "canvas: delete without the CSRF token is refused (status " + AsString(nocsrf.status) + ")");

	// Export crops from the canvas page: the polygon region's bounding box is cropped.
	AnnReply ex = AnnCall("POST", "/api/frames/export/f1", cookie, csrf, "", "{}", json);
	ValueMap exm;
	Check(AnnJson(ex, 200, exm) && ValueArray(exm["crops"]).GetCount() == 1 && (int)ValueMap(ValueMap(ValueArray(exm["crops"])[0])["rect"])["w"] == 20,
	      "canvas: Export crops returns a manifest with the polygon region's bounding box");

	DeleteFolderDeep(scratch);
}

CONSOLE_APP_MAIN
{
	for(const String& a : CommandLine())
		if(a == "--serve")
			ann_serve = true;
	if(GetEnv("ANN_PUBLIC_HOST").GetCount())
		ann_host = GetEnv("ANN_PUBLIC_HOST");
	// Window classes: a 200x100 source with anchors at its corners, and targets for the rescale tests.
	WindowClass src = Window("src", 100, 100, AnnPoint(0, 0), AnnPoint(100, 0), AnnPoint(0, 100));
	WindowClass dbl = Window("dbl", 200, 100, AnnPoint(0, 0), AnnPoint(200, 0), AnnPoint(0, 50));
	WindowClass moved = Window("moved", 300, 200, AnnPoint(5, 5), AnnPoint(205, 5), AnnPoint(5, 55));
	WindowClass line = Window("line", 100, 100, AnnPoint(0, 0), AnnPoint(50, 50), AnnPoint(90, 90));
	WindowClass off = Window("off", 100, 100, AnnPoint(0, 0), AnnPoint(120, 0), AnnPoint(0, 10));
	String error;

	Check(ValidateWindowClass(src, error), "window class: three anchors inside the window are valid");
	Check(!ValidateWindowClass(line, error) && error.Find("one line") >= 0,
	      "window class: three anchors on one line are refused");
	Check(!ValidateWindowClass(off, error) && error.Find("outside") >= 0,
	      "window class: an anchor outside the window is refused");

	// Snapping: the nearest anchor, with a distance limit.
	AnnPoint snapped;
	int index = -1;
	Check(SnapToAnchor(dbl, AnnPoint(190, 8), 0, snapped, index) && snapped.x == 200 && snapped.y == 0 && index == 1,
	      "snap: (190,8) snaps to anchor 1 at (200,0), the nearest");
	Check(SnapToAnchor(src, AnnPoint(3, 96), 0, snapped, index) && snapped.x == 0 && snapped.y == 100 && index == 2,
	      "snap: (3,96) snaps to anchor 2 at (0,100)");
	Check(!SnapToAnchor(src, AnnPoint(50, 50), 10, snapped, index) && snapped.x == 50 && snapped.y == 50 && index == -1,
	      "snap: a point farther than the limit is left where it is");
	Check(SnapToAnchor(src, AnnPoint(6, 8), 10, snapped, index) && snapped.x == 0 && snapped.y == 0 && index == 0,
	      "snap: a point within the limit (distance 10) snaps to anchor 0");

	// Rescale: the affine map from the source anchors to the target anchors.
	AnnRect out;
	Check(RescaleRect(src, dbl, AnnRect(10, 10, 20, 20), out, error) && SameRect(out, 20, 5, 40, 10),
	      "rescale: (10,10,20,20) from 100x100 to 200x100 with y scaled by one half is (20,5,40,10)");
	Check(RescaleRect(src, moved, AnnRect(10, 10, 20, 20), out, error) && SameRect(out, 25, 10, 40, 10),
	      "rescale: the same rectangle moved by the anchor offset (5,5) and scaled by two and one half is (25,10,40,10)");
	Check(RescaleRect(dbl, src, AnnRect(20, 5, 40, 10), out, error) && SameRect(out, 10, 10, 20, 20),
	      "rescale: the mapping back returns the original rectangle (10,10,20,20)");
	Check(!RescaleRect(src, line, AnnRect(0, 0, 10, 10), out, error) && error.Find("one line") >= 0,
	      "rescale: a target window class with collinear anchors is refused");
	Check(!RescaleRect(src, dbl, AnnRect(0, 0, 0, 10), out, error), "rescale: an empty rectangle is refused");

	// Radial slot extrapolation around a centre, one step per slot.
	Vector<AnnPoint> slots;
	Check(ExtrapolateSlots(AnnPoint(100, 100), AnnPoint(200, 100), 90, 4, slots, error)
	      && slots.GetCount() == 4 && slots[0].x == 200 && slots[0].y == 100
	      && slots[1].x == 100 && slots[1].y == 200 && slots[2].x == 0 && slots[2].y == 100
	      && slots[3].x == 100 && slots[3].y == 0,
	      "extrapolate: four slots at 90 degree steps from (200,100) around (100,100) are the four compass points");
	Check(ExtrapolateSlots(AnnPoint(0, 0), AnnPoint(10, 0), 60, 6, slots, error) && slots.GetCount() == 6
	      && slots[1].x == 5 && slots[1].y == 9 && slots[3].x == -10 && slots[3].y == 0,
	      "extrapolate: six slots at 60 degree steps on radius 10 give (5,9) and (-10,0) at steps 1 and 3");
	Check(!ExtrapolateSlots(AnnPoint(5, 5), AnnPoint(5, 5), 30, 3, slots, error),
	      "extrapolate: a seed at the centre is refused");
	Check(!ExtrapolateSlots(AnnPoint(5, 5), AnnPoint(9, 5), 30, 0, slots, error),
	      "extrapolate: a count of zero is refused");
	Check(!ExtrapolateSlots(AnnPoint(0, 0), AnnPoint(10, 0), 1e308, 4, slots, error) && error.Find("step") >= 0,
	      "extrapolate: a step of 1e308 degrees is refused, not allowed to overflow to NaN slots");
	Check(!ExtrapolateSlots(AnnPoint(0, 0), AnnPoint(10, 0), std::numeric_limits<double>::quiet_NaN(), 4, slots, error),
	      "extrapolate: a NaN step is refused");
	Check(!ExtrapolateSlots(AnnPoint(0, 0), AnnPoint(10, 0), std::numeric_limits<double>::infinity(), 4, slots, error),
	      "extrapolate: an infinite step is refused");
	Check(!ExtrapolateSlots(AnnPoint(0, 0), AnnPoint(10, 0), 361, 4, slots, error)
	      && ExtrapolateSlots(AnnPoint(0, 0), AnnPoint(10, 0), -360, 4, slots, error) && slots.GetCount() == 4,
	      "extrapolate: a step of 361 degrees is refused and a full turn backwards (-360) is accepted");

	// JSON numbers: out-of-range, fractional, non-finite and non-numeric values are refused, never cast to int.
	// The inputs are the ones the operation endpoints would receive (rescale x, extrapolate centre.x).
	int jv = 0;
	String jerr;
	Check(!JsonToInt(Value(4294967301.0), "rect.x", jv, jerr) && jerr.Find("rect.x") >= 0,
	      "json: a rescale x of 4294967301 is refused by name, not cast to an int");
	Check(!JsonToInt(Value(4294967296.0), "centre.x", jv, jerr) && jerr.Find("centre.x") >= 0,
	      "json: an extrapolate centre.x of 4294967296 is refused by name, not cast to an int");
	Check(!JsonToInt(Value(2147483648.0), "x", jv, jerr) && !JsonToInt(Value(-2147483649.0), "x", jv, jerr),
	      "json: values one past either end of the int range are refused");
	Check(!JsonToInt(Value(1.9), "count", jv, jerr) && jerr.Find("whole number") >= 0,
	      "json: a fractional count is refused instead of truncated to 1");
	Check(!JsonToInt(Value("12"), "x", jv, jerr) && jerr.Find("must be a number") >= 0,
	      "json: a string is refused, not converted");
	Check(JsonToInt(Value(), "x", jv, jerr) && jv == 0 && JsonToInt(Value(-2147483648.0), "x", jv, jerr) && jv == -2147483647 - 1
	      && JsonToInt(Value(12.0), "x", jv, jerr) && jv == 12,
	      "json: an absent field reads as 0, and in-range whole numbers are accepted at both ends");
	AnnRect card = CentredRect(AnnPoint(100, 200), 20, 10);
	Check(SameRect(card, 90, 195, 20, 10), "extrapolate: a slot rectangle is centred on its point");

	// Crop export: a 4x4 gray frame whose pixel value is y*4+x.
	String raw;
	for(int y = 0; y < 4; y++)
		for(int x = 0; x < 4; x++)
			raw.Cat((char)(y * 4 + x));
	Vector<Region> regions;
	Region rg;
	rg.id = "r1"; rg.frame = "f1"; rg.layer = "base"; rg.rect = AnnRect(1, 1, 2, 2); rg.label = "marker";
	regions.Add(rg);
	rg.id = "r2"; rg.rect = AnnRect(0, 0, 1, 1); rg.label = "corner";
	regions.Add(rg);
	Vector<CropResult> crops;
	String manifest;
	Vector<FrameLayer> no_layers;
	Check(ExportCrops("f1", raw, 4, 4, "application/x-raw-gray8", no_layers, regions, crops, manifest, error)
	      && crops.GetCount() == 2 && crops[0].bytes == String("\x05\x06\x09\x0a", 4) && crops[0].byte_size == 4,
	      "export: the 2x2 crop at (1,1) holds the pixels 5, 6, 9, 10 in row order");
	Check(crops[1].bytes == String("\x00", 1) && crops[1].checksum == BlobStore::Checksum(String("\x00", 1)),
	      "export: a 1x1 crop at (0,0) holds pixel 0 and its checksum is the SHA-256 of those bytes");
	ValueMap parsed = ParseJSON(manifest);
	ValueArray rows = parsed["crops"];
	Check(parsed["frame_id"] == "f1" && rows.GetCount() == 2 && String(rows[0]["label"]) == "marker"
	      && String(rows[0]["checksum"]) == crops[0].checksum && (int)rows[0]["byte_size"] == 4
	      && (int)rows[0]["rect"]["w"] == 2 && String(parsed["frame_checksum"]) == BlobStore::Checksum(raw),
	      "export: the manifest lists the frame, each rectangle, label, checksum and byte size");

	regions.Clear();
	rg.id = "bad"; rg.rect = AnnRect(3, 3, 2, 2); rg.label = "outside";
	regions.Add(rg);
	Check(!ExportCrops("f1", raw, 4, 4, "application/x-raw-gray8", no_layers, regions, crops, manifest, error)
	      && error.Find("outside the frame") >= 0,
	      "export: a rectangle past the frame edge is refused");
	// A large width or height must not wrap x + w (or y + h) negative and pass: the bounds test is a subtraction.
	regions.Clear();
	rg.id = "wide"; rg.rect = AnnRect(1, 0, 2147483647, 1); rg.label = "wide";
	regions.Add(rg);
	Check(!ExportCrops("f1", raw, 4, 4, "application/x-raw-gray8", no_layers, regions, crops, manifest, error)
	      && error.Find("outside the frame") >= 0,
	      "export: a region at the far edge with a width of INT_MAX is refused, not wrapped into range");
	regions.Clear();
	rg.id = "tall"; rg.rect = AnnRect(0, 1, 1, 2147483647); rg.label = "tall";
	regions.Add(rg);
	Check(!ExportCrops("f1", raw, 4, 4, "application/x-raw-gray8", no_layers, regions, crops, manifest, error)
	      && error.Find("outside the frame") >= 0,
	      "export: a region with a height of INT_MAX below the top edge is refused, not wrapped into range");
	Check(!ExportCrops("f1", raw, 4, 4, "image/png", no_layers, regions, crops, manifest, error)
	      && !ExportCrops("f1", raw.Left(15), 4, 4, "application/x-raw-gray8", no_layers, regions, crops, manifest, error),
	      "export: an unsupported content type and a frame of the wrong size are refused");

	// RGB frames use three bytes per pixel.
	String rgb;
	for(int i = 0; i < 2 * 2 * 3; i++)
		rgb.Cat((char)(i + 1));
	regions.Clear();
	rg.id = "p"; rg.rect = AnnRect(1, 0, 1, 2); rg.label = "column";
	regions.Add(rg);
	Check(ExportCrops("rgb", rgb, 2, 2, "application/x-raw-rgb8", no_layers, regions, crops, manifest, error)
	      && crops[0].bytes == String("\x04\x05\x06\x0a\x0b\x0c", 6),
	      "export: an rgb column crop takes three bytes per pixel");

	// A hidden layer is switched off for the frame: its regions are neither cropped nor listed in the manifest.
	Vector<FrameLayer> layers;
	FrameLayer shown_layer;
	shown_layer.id = "base"; shown_layer.name = "Base";
	FrameLayer hidden_layer;
	hidden_layer.id = "ghost"; hidden_layer.name = "Ghost"; hidden_layer.visible = false;
	layers.Add(shown_layer);
	layers.Add(hidden_layer);
	regions.Clear();
	Region on_shown;
	on_shown.id = "shown"; on_shown.frame = "f1"; on_shown.layer = "base"; on_shown.rect = AnnRect(0, 0, 1, 1); on_shown.label = "visible";
	regions.Add(on_shown);
	Region on_hidden;
	on_hidden.id = "secret"; on_hidden.frame = "f1"; on_hidden.layer = "ghost"; on_hidden.rect = AnnRect(2, 2, 1, 1); on_hidden.label = "hidden";
	regions.Add(on_hidden);
	Check(ExportCrops("f1", raw, 4, 4, "application/x-raw-gray8", layers, regions, crops, manifest, error)
	      && crops.GetCount() == 1 && crops[0].region == "shown" && manifest.Find("secret") < 0
	      && manifest.Find("visible") >= 0,
	      "export: a region on a hidden layer is not exported and not listed in the manifest");
	Check(ExportCrops("f1", raw, 4, 4, "application/x-raw-gray8", no_layers, regions, crops, manifest, error)
	      && crops.GetCount() == 2,
	      "export: with no layer list every region is exported, as before");

	// Store: frames and regions are checked against their window class and layers.
	String root = AppendFileName(GetCurrentDirectory(), "annotate-selftest-data");
	DeleteFolderDeep(root);
	RealizeDirectory(root);
	AnnotateStore store("selftest", root);
	Check(store.PutWindowClass(src, RecordAbsent()) && store.PutWindowClass(dbl, RecordAbsent()),
	      "store: window classes are stored");
	Check(!store.PutWindowClass(line, RecordAbsent()) && !store.PutWindowClass(src, "9"),
	      "store: an invalid window class and a stale revision are refused");

	Frame f;
	f.id = "f1";
	f.window_class = "src";
	FrameLayer base; base.id = "base"; base.name = "Base";
	f.layers.Add(base);
	Check((bool)store.PutFrame(f, RecordAbsent()), "store: a frame with a known window class is stored");
	Frame g;
	g.id = "f2";
	g.window_class = "nowhere";
	Check(!store.PutFrame(g, RecordAbsent()), "store: a frame with an unknown window class is refused");

	Region r1;
	r1.id = "a1"; r1.frame = "f1"; r1.layer = "base"; r1.rect = AnnRect(10, 10, 20, 20); r1.label = "box";
	r1.slot_group = "row";
	Check((bool)store.PutRegion(r1, RecordAbsent()), "store: a region inside the window class is stored");
	Region r2 = r1;
	r2.id = "a2"; r2.layer = "missing";
	Check(!store.PutRegion(r2, RecordAbsent()), "store: a region on a layer that the frame does not have is refused");
	Region r3 = r1;
	r3.id = "a3"; r3.rect = AnnRect(90, 90, 20, 20);
	Check(!store.PutRegion(r3, RecordAbsent()), "store: a region past the window edge is refused");
	Region r3w = r1;
	r3w.id = "a3w"; r3w.rect = AnnRect(1, 10, 2147483647, 20);
	Check(!store.PutRegion(r3w, RecordAbsent()) && !store.GetRegion("a3w", r3w),
	      "store: a region with a width of INT_MAX at the far edge is refused, not wrapped into range");
	Region r4 = r1;
	r4.id = "a4"; r4.label = "";
	Check(!store.PutRegion(r4, RecordAbsent()), "store: a region without a label is refused");

	Vector<Region> listed;
	Check(store.ListRegions("f1", listed) && listed.GetCount() == 1 && listed[0].rect.w == 20,
	      "store: the regions of a frame are listed");

	// Dependents: region a1 (10,10,20,20) sits on layer "base" of frame f1, whose window class is "src".
	WindowClass src_now;
	Check(store.GetWindowClass("src", src_now) && src_now.width == 100, "dependents: the current window class is read back");
	WindowClass shrunk = Window("src", 25, 25, AnnPoint(0, 0), AnnPoint(25, 0), AnnPoint(0, 25));
	StoreResult shrink = store.PutWindowClass(shrunk, src_now.revision);
	Check(!shrink && shrink.error.Find("cannot be resized to 25x25") >= 0 && shrink.error.Find("'a1'") >= 0,
	      "dependents: a window class cannot shrink under a region that is still on it, and the error names it");
	WindowClass fits = Window("src", 35, 35, AnnPoint(0, 0), AnnPoint(35, 0), AnnPoint(0, 35));
	Check((bool)store.PutWindowClass(fits, src_now.revision),
	      "dependents: a window class may shrink to a size that all its regions still fit");

	// Frames are moveable, not copied: each edit reads the frame into a fresh object with its revision.
	Frame no_layer;
	Check((bool)store.GetFrame("f1", no_layer), "dependents: the current frame is read back");
	no_layer.layers.Clear();
	StoreResult drop = store.PutFrame(no_layer, no_layer.revision);
	Check(!drop && drop.error.Find("layer 'base'") >= 0 && drop.error.Find("cannot be removed") >= 0
	      && drop.error.Find("'a1'") >= 0,
	      "dependents: a frame cannot drop a layer that a region is on, and the error names the layer and the region");

	Frame more;
	Check((bool)store.GetFrame("f1", more), "dependents: the frame is read back before adding a layer");
	FrameLayer extra;
	extra.id = "extra"; extra.name = "Extra";
	more.layers.Add(extra);
	Check((bool)store.PutFrame(more, more.revision), "dependents: a frame may add a layer");

	Frame less;
	Check((bool)store.GetFrame("f1", less), "dependents: the frame with the added layer is read back");
	less.layers.Clear();
	less.layers.Add(base);
	Check((bool)store.PutFrame(less, less.revision), "dependents: a frame may drop a layer that no region is on");

	WebApp *app = CreateWebapp("AnnotateApp");
	Check(app && app->Id() == "AnnotateApp" && app->DefaultPort() == 18430,
	      "webapp: AnnotateApp is registered from its .icpp and creates its app");
	delete app;

	DeleteFolderDeep(root);
	TestHttpOperations();
	Cout() << "\nchecks: " << checks << ", failures: " << failures << "\n";
	fflush(stdout);
	// The listener thread keeps serving; exit without running static destructors under it.
	_Exit(failures ? 1 : 0);
}
