#include <ReviewApp/ReviewApp.h>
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

static ReviewItem Item(const String& id, const String& label)
{
	ReviewItem it;
	it.id = id;
	it.image_blob = "img-" + id;
	it.source_ref = "source-" + id;
	it.proposed_label = label;
	return it;
}


// ---------------------------------------------------------------------------
// HTTP level: the grid page, its script, decisions from the tiles and the crop blobs, through a composed site.
// Run with --serve to host a seeded demo site (account rev / synthetic-password) for a browser run.
// ---------------------------------------------------------------------------

static const int RV_STOCK_PORT = 18322;
static const int RV_APP_PORT = 18426;   // test port: the real app (18420) may be running
static One<WebServerHost> *s_rv_host = nullptr;
static String rv_host = "192.168.1.50";
static void RvHostMain() { (*s_rv_host)->Run(); }

struct RvReply {
	int    status = 0;
	String session_cookie;
	String content_type;
	String body;
};

static RvReply RvCall(const String& method, const String& path, const String& cookie, const String& csrf,
                      const String& body, const String& ctype)
{
	RvReply r;
	for(int attempt = 0; attempt < 100 && r.status == 0; attempt++) {
		TcpSocket s;
		s.Timeout(10000);
		if(!s.Connect("127.0.0.1", RV_APP_PORT)) {
			Sleep(100);
			continue;
		}
		StringBuffer req;
		req << method << ' ' << path << " HTTP/1.1\r\nHost: " << rv_host << ":" << RV_APP_PORT << "\r\nConnection: close\r\n";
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

static bool RvJson(const RvReply& r, int want, ValueMap& out)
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

// A small gray PNG made of stored deflate blocks (no compression library needed).
static String PngGray(int w, int h, int seed)
{
	static uint32 table[256];
	if(!table[1])
		for(uint32 n = 0; n < 256; n++) {
			uint32 v = n;
			for(int k = 0; k < 8; k++)
				v = (v & 1) ? 0xEDB88320u ^ (v >> 1) : v >> 1;
			table[n] = v;
		}
	auto crc = [&](const String& s) { uint32 v = 0xFFFFFFFFu; for(byte b : s) v = table[(v ^ b) & 255] ^ (v >> 8); return v ^ 0xFFFFFFFFu; };
	auto be32 = [](uint32 v) { String s; s.Cat((char)(v >> 24)); s.Cat((char)(v >> 16)); s.Cat((char)(v >> 8)); s.Cat((char)v); return s; };
	auto chunk = [&](const char *type, const String& data) { String body = String(type) + data; return be32(data.GetCount()) + body + be32(crc(body)); };
	String raw;
	for(int y = 0; y < h; y++) {
		raw.Cat((char)0);
		for(int x = 0; x < w; x++)
			raw.Cat((char)(((x / 3 + y / 3 + seed) % 2) ? 230 : 40 + seed * 7));
	}
	String z;
	z.Cat((char)0x78); z.Cat((char)0x01);
	for(int pos = 0; pos < raw.GetCount(); ) {
		int n = min(65535, raw.GetCount() - pos);
		z.Cat((char)(pos + n >= raw.GetCount() ? 1 : 0));
		z.Cat((char)(n & 255)); z.Cat((char)(n >> 8)); z.Cat((char)(~n & 255)); z.Cat((char)((~n >> 8) & 255));
		z.Cat(raw.Mid(pos, n));
		pos += n;
	}
	uint32 a = 1, b = 0;
	for(byte c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
	z << be32((b << 16) | a);
	String ihdr = be32(w) + be32(h);
	ihdr.Cat((char)8); ihdr.Cat((char)0); ihdr.Cat((char)0); ihdr.Cat((char)0); ihdr.Cat((char)0);
	return String("\x89PNG\r\n\x1a\n", 8) + chunk("IHDR", ihdr) + chunk("IDAT", z) + chunk("IEND", String());
}

static bool rv_serve = false;

static void SeedDemo(EngineSite& site, ReviewQueue& q)
{
	int created = 0;
	Vector<ReviewLabel> seed;
	{
		static const struct { const char *id, *name; bool text; } kinds[] = {
			{ "reject", "REJECT", false }, { "escalate", "ESCALATE", false }, { "low", "LOW", false },
			{ "high", "HIGH", false }, { "defer", "DEFER", false },
			{ "amount", "amount", true }, { "ratio", "ratio", true }, { "other", "other", true } };
		int pos = 0;
		for(const auto& k : kinds) { ReviewLabel l; l.id = k.id; l.name = k.name; l.requires_text = k.text; l.position = ++pos; seed.Add(l); }
	}
	Check((bool)q.SeedActionLabels(seed, created) && created == 8, "seed: the eight seed labels are created");
	int again = -1;
	Check((bool)q.SeedActionLabels(seed, again) && again == 0, "seed: seeding again creates nothing");
	static const char *regions[] = { "region_a", "region_b", "region_c", "region_d", "region_e" };
	static const char *raws[] = { "7", "h", "12.50", "D", "REJECT", "A", "s", "0.15", "", "ESCALATE", "4,3%", "K" };
	static const char *props[] = { "", "", "other", "", "reject", "", "", "amount", "", "escalate", "ratio", "" };
	BlobStore blobs(site.id, site.data_root, "review-blobs", BlobStore::DefaultMaxBytes);
	for(int i = 1; i <= 12; i++) {
		String id = Format("c%03d", i);
		BlobRecord stored;
		Check((bool)blobs.Put("crop-" + id, PngGray(24 + (i % 3) * 8, 10, i), "image/png", 24 + (i % 3) * 8, 10, String(), RecordAbsent(), stored),
		      "seed: crop blob " + id);
		ReviewItem it;
		it.id = id;
		it.image_blob = "crop-" + id;
		it.source_ref = "corpus/" + id;
		it.proposed_label = props[i - 1];
		it.region = regions[(i - 1) % 5];
		it.window = (i % 2) ? "960x640" : "1280x720";
		it.count = i * 3;
		it.ocr_raw = raws[i - 1];
		Check((bool)q.Enqueue(it), "seed: item " + id);
	}
}

CONSOLE_APP_MAIN
{
	for(const String& a : CommandLine())
		if(a == "--serve")
			rv_serve = true;
	if(GetEnv("RV_PUBLIC_HOST").GetCount())
		rv_host = GetEnv("RV_PUBLIC_HOST");
	String root = AppendFileName(GetCurrentDirectory(), "review-selftest-data");
	DeleteFolderDeep(root);
	RealizeDirectory(root);
	ReviewQueue q("selftest", root);

	ReviewLabel a; a.id = "a"; a.name = "Label A";
	ReviewLabel b; b.id = "b"; b.name = "Label B";
	ReviewLabel c; c.id = "c"; c.name = "Label C (needs text)"; c.requires_text = true;
	Check(q.PutLabel(a, RecordAbsent()) && q.PutLabel(b, RecordAbsent()) && q.PutLabel(c, RecordAbsent()),
	      "labels: three labels are stored with RecordAbsent");
	Check(!q.PutLabel(a, RecordAbsent()) && !q.PutLabel(a, "7") && !q.PutLabel(a, ""),
	      "labels: a new label over an existing id, a stale revision and an empty revision are refused");
	Vector<ReviewLabel> labels;
	Check(q.ListLabels(labels) && labels.GetCount() == 3, "labels: the label set lists all three");

	for(int i = 1; i <= 5; i++) {
		String id = "r" + AsString(i);
		Check((bool)q.Enqueue(Item(id, i % 2 ? "a" : "b")), "queue: enqueue " + id);
	}
	Check(!q.Enqueue(Item("r1", "a")), "queue: an existing item id is refused");
	Check(!q.Enqueue(Item("x1", "zzz")), "label: an unknown proposed label is refused on enqueue");
	Check(!q.Enqueue(Item("../bad", "a")), "queue: an unsafe item id is refused");

	ReviewPage page;
	Check(q.Page("", 0, 2, page) && page.total == 5 && page.items.GetCount() == 2
	      && page.items[0].id == "r1" && page.items[1].id == "r2",
	      "paging: the first page holds two items of five, sorted by id");
	Check(q.Page("", 4, 2, page) && page.total == 5 && page.items.GetCount() == 1 && page.items[0].id == "r5",
	      "paging: the last page holds the remaining item");
	Check(q.Page("", 9, 2, page) && page.total == 5 && page.items.IsEmpty(),
	      "paging: an offset past the end gives an empty page with the total");
	Check(!q.Page("", 0, 0, page) && !q.Page("", 0, 101, page) && !q.Page("", -1, 2, page)
	      && !q.Page("bogus", 0, 2, page),
	      "paging: a zero or oversized limit, a negative offset and a bad filter are refused");

	// accept: confirms the proposed label
	ReviewItem out;
	Check(q.Get("r1", out) && out.revision == "1", "decision: a new item starts at revision 1");
	Check(q.Decide("r1", "accept", "", "", "alice", out.revision, out)
	      && out.status == "accept" && out.label == "a" && out.reviewer == "alice" && out.revision == "2",
	      "decision accept: keeps the proposed label, records the reviewer and advances the revision");

	// correct: another known label
	Check(q.Get("r2", out) && q.Decide("r2", "correct", "c", "note", "bob", out.revision, out)
	      && out.status == "correct" && out.label == "c" && out.text == "note" && out.reviewer == "bob",
	      "decision correct: the chosen label replaces the proposed one");
	Check(q.Get("r3", out) && !q.Decide("r3", "correct", "", "", "bob", out.revision, out)
	      && q.Get("r3", out) && out.status == "open",
	      "decision correct: a correction without a label is refused and the item stays open");

	// requires_text: accept and correct with label c need text
	Check(q.Get("r5", out) && !q.Decide("r5", "correct", "c", "", "bob", out.revision, out),
	      "label text: a label that requires text is refused when the text is empty");

	// reject: drops the label, keeps the text
	Check(q.Get("r4", out) && q.Decide("r4", "reject", "", "blurred", "carol", out.revision, out)
	      && out.status == "reject" && out.label.IsEmpty() && out.text == "blurred",
	      "decision reject: the label is cleared and the note kept");

	// uncertain: stays for later review
	Check(q.Get("r3", out) && q.Decide("r3", "uncertain", "", "two people", "carol", out.revision, out)
	      && out.status == "uncertain" && out.label.IsEmpty() && out.revision == "2",
	      "decision uncertain: no label, the note is kept, the revision advances");

	// revision conflict: a stale revision is refused and leaves the record unchanged
	ReviewItem stale;
	StoreResult conflict = q.Decide("r1", "reject", "", "", "dave", "1", stale);
	ReviewItem now;
	Check(!conflict && conflict.conflict && q.Get("r1", now) && now.status == "accept" && now.revision == "2",
	      "revision conflict: a stale revision is refused and the record is unchanged");
	Check(!q.Decide("r1", "reject", "", "", "dave", "", stale), "revision conflict: an empty revision is refused");

	// unknown label refused
	Check(q.Get("r5", out) && !q.Decide("r5", "correct", "zzz", "", "bob", out.revision, out)
	      && q.Get("r5", now) && now.status == "open",
	      "unknown label: a label that is not in the set is refused and nothing changes");

	Check(!q.Decide("r5", "maybe", "", "", "bob", out.revision, out), "decision: an unknown decision is refused");
	Check(!q.Decide("r5", "reject", "", "", "", out.revision, out), "decision: a missing reviewer is refused");
	Check(!q.Decide("missing", "reject", "", "", "bob", "1", out), "decision: an unknown item is refused");

	// filtered paging after decisions
	Check(q.Page("open", 0, 10, page) && page.total == 1 && page.items[0].id == "r5",
	      "paging: one item is still open (r5); the uncertain item is not open");
	Check(q.Page("accept", 0, 10, page) && page.total == 1 && page.items[0].id == "r1",
	      "paging: the accept filter lists the accepted item");

	WebApp *app = CreateWebapp("ReviewApp");
	Check(app && app->Id() == "ReviewApp" && app->DefaultPort() == 18420,
	      "webapp: ReviewApp is registered from its .icpp and creates its app");
	delete app;


	// ---- HTTP: composed site ----
	{
		String error;
		String scratch = GetTempFileName("ReviewAppHttp");
		RealizeDirectory(scratch);
		WebServer s;
		s.Enable("ReviewApp", error);
		Vector<String> flags;
		flags << "--port" << AsString(RV_STOCK_PORT) << "--ReviewApp-port" << AsString(RV_APP_PORT)
		      << "--site-dir" << scratch << "--public-host" << rv_host;
		if(!s.ParseArgs(flags, error)) {
			Check(false, "http: flags parse (" + error + ")");
			return;
		}
		s_rv_host = new One<WebServerHost>;
		s_rv_host->Create();
		Check(s.Compose(**s_rv_host, error), "http: ReviewApp composes (" + error + ")");
		Check(s.SetUser("ReviewApp", "rev", "synthetic-password", error), "http: a reviewer account is written");
		EngineSite *site = TheWebEngine().FindSite("ReviewApp");
		if(!site) {
			Check(false, "http: the site is composed");
			return;
		}
		ReviewQueue hq(site->id, site->data_root);
		SeedDemo(*site, hq);
		static Thread host_thread;
		host_thread.Run(RvHostMain);
		if(rv_serve) {
			Cout() << "serving ReviewApp on port " << RV_APP_PORT << " (account rev, password synthetic-password)\n";
			for(;;)
				Sleep(1000);
		}
		const String form = "application/x-www-form-urlencoded";
		RvReply login = RvCall("POST", "/session/login", "", "", "username=rev&password=synthetic-password", form);
		ValueMap lb;
		Check(RvJson(login, 200, lb) && login.session_cookie.StartsWith("wfs_reviewapp=") && String(lb["csrf"]).GetCount(),
		      "http: the reviewer signs in");
		String cookie = login.session_cookie, csrf = String(lb["csrf"]);

		RvReply page = RvCall("GET", "/", cookie, csrf, "", form);
		Check(page.status == 200 && page.body.Find("id=\"rv-grid\"") >= 0 && page.body.Find("id=\"rv-region\"") >= 0
		      && page.body.Find("id=\"rv-onlynew\"") >= 0 && page.body.Find("id=\"rv-onlynoexact\"") >= 0
		      && page.body.Find("id=\"rv-jump\"") >= 0 && page.body.Find("id=\"rv-progress\"") >= 0 && page.body.Find("js/review") >= 0,
		      "grid: the page has the grid, the region filter, the two checkboxes, jump and progress");
		Check(RvCall("GET", "/", "", "", "", form).body.Find("id=\"rv-grid\"") < 0, "grid: without a session there is no grid");
		RvReply js = RvCall("GET", "/js/review", cookie, csrf, "", form);
		Check(js.status == 200 && js.body.Find("api/items/decide") >= 0 && js.body.Find("data-cls") >= 0 && js.body.Find("#a33") < 0,
		      "grid: the script route serves the tile script");
		RvReply table = RvCall("GET", "/table", cookie, csrf, "", form);
		Check(table.status == 200 && table.body.Find("<th>Item</th>") >= 0 && table.body.Find("c001") >= 0, "grid: the old table view is still at /table");

		ValueMap lst;
		RvReply items = RvCall("GET", "/api/items?limit=100", cookie, csrf, "", form);
		Check(RvJson(items, 200, lst) && (int)lst["total"] == 12 && String(ValueMap(ValueArray(lst["items"])[2])["region"]) == "region_c"
		      && String(ValueMap(ValueArray(lst["items"])[0])["ocr_raw"]) == "7" && (int)ValueMap(ValueArray(lst["items"])[0])["count"] == 3,
		      "grid: items carry region, window, count and the raw OCR text");
		RvReply labs = RvCall("GET", "/api/labels", cookie, csrf, "", form);
		ValueMap lm;
		Check(RvJson(labs, 200, lm) && ValueArray(lm["labels"]).GetCount() == 8, "grid: the label set holds the eight action classes");
		Check(RvCall("POST", "/api/labels/seed-actions", cookie, csrf, "", form).status == 403, "grid: seeding the classes is admin only");

		RvReply png = RvCall("GET", "/blobs/crop-c001", cookie, csrf, "", form);
		Check(png.status == 200 && png.content_type.StartsWith("image/png") && png.body == PngGray(32, 10, 1),
		      "grid: a crop is served as image/png, byte for byte");

		auto Rev = [&](const String& id) { ValueMap m; RvJson(RvCall("GET", "/api/items/" + id, cookie, csrf, "", form), 200, m); return String(m["revision"]); };
		auto Decide = [&](const String& id, const String& decision, const String& label, const String& text, const String& rev, ValueMap& out) {
			return RvCall("POST", "/api/items/decide", cookie, csrf,
			              "id=" + id + "&decision=" + decision + "&label=" + label + "&text=" + UrlEncode(text) + "&revision=" + rev, form);
			(void)out;
		};
		ValueMap d;
		// reject button on c005 (proposed reject): accept with the canonical text
		RvReply d1 = Decide("c005", "accept", "reject", "REJECT", Rev("c005"), d);
		Check(RvJson(d1, 200, d) && String(d["status"]) == "accept" && String(d["label"]) == "reject" && String(d["text"]) == "REJECT"
		      && String(d["reviewer"]).GetCount(), "tile: the reject button accepts the proposal with the canonical text");
		// high on c001 (no proposal): correct
		RvReply d2 = Decide("c001", "correct", "high", "HIGH", Rev("c001"), d);
		Check(RvJson(d2, 200, d) && String(d["status"]) == "correct" && String(d["label"]) == "high", "tile: high on an item without a proposal is a correction");
		// gain without text refused, with text accepted
		RvReply d3 = Decide("c008", "accept", "amount", "", Rev("c008"), d);
		Check(d3.status == 400 && d3.body.Find("requires text") >= 0, "tile: gain without the exact text is refused");
		RvReply d4 = Decide("c008", "accept", "amount", "+0.15", Rev("c008"), d);
		Check(RvJson(d4, 200, d) && String(d["text"]) == "+0.15", "tile: gain with +0.15 is saved");
		// text edit keeps the label and advances the revision
		String before = String(d["revision"]);
		RvReply d5 = Decide("c008", "accept", "amount", "+0.25", before, d);
		Check(RvJson(d5, 200, d) && String(d["text"]) == "+0.25" && String(d["revision"]) != before, "tile: editing the exact text re-saves under the new revision");
		// stale revision
		RvReply d6 = Decide("c008", "accept", "amount", "+0.30", before, d);
		Check(d6.status == 409, "tile: a stale revision is a 409 conflict");
		// skip = reject
		RvReply d7 = Decide("c009", "reject", "", "", Rev("c009"), d);
		Check(RvJson(d7, 200, d) && String(d["status"]) == "reject" && String(d["label"]).IsEmpty(), "tile: skip is a reject without a label");
		// CSRF
		RvReply d8 = RvCall("POST", "/api/items/decide", cookie, "", "id=c002&decision=reject&revision=" + Rev("c002"), form);
		Check(d8.status != 200, "tile: a decision without the CSRF token is refused (status " + AsString(d8.status) + ")");
		Check(RvJson(RvCall("GET", "/api/items/c002", cookie, csrf, "", form), 200, d) && String(d["status"]) == "open", "tile: the refused decision changed nothing");
		RvReply d9 = Decide("c003", "correct", "nosuch", "x", Rev("c003"), d);
		Check(d9.status == 400, "tile: an unknown class is refused");
		ValueMap fin;
		Check(RvJson(RvCall("GET", "/api/items?status=open&limit=100", cookie, csrf, "", form), 200, fin) && (int)fin["total"] == 8, "grid: eight items are still open (four were decided)");

		DeleteFolderDeep(scratch);
	}

	DeleteFolderDeep(root);
	Cout() << "\nchecks: " << checks << ", failures: " << failures << "\n";
	Cout().Flush();
	_Exit(failures ? 1 : 0);   // the site listener thread runs until process exit
}
