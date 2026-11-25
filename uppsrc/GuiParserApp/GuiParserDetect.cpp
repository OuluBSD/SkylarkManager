#include "GuiParserApp.h"
#include <math.h>

NAMESPACE_UPP

void DetectParams::Normalize()
{
	threshold = clamp(threshold, 1, 254);
	min_w = clamp(min_w, 16, 16384);
	min_h = clamp(min_h, 16, 16384);
	min_area = clamp(min_area, 256, 100000000);
	if(!(aspect_tol >= 0.02)) aspect_tol = 0.02;
	if(aspect_tol > 0.5) aspect_tol = 0.5;
	if(!(alpha >= 0.05)) alpha = 0.05;
	if(alpha > 1.0) alpha = 1.0;
	max_missed = clamp(max_missed, 0, 120);
}

bool DetectParams::Set(const String& name, double v, String& error)
{
	if(!(v == v) || v > 1e9 || v < -1e9) {
		error = name + " must be a finite number";
		return false;
	}
	if(name == "threshold") threshold = (int)floor(v + 0.5);
	else if(name == "min_w") min_w = (int)floor(v + 0.5);
	else if(name == "min_h") min_h = (int)floor(v + 0.5);
	else if(name == "min_area") min_area = (int)floor(v + 0.5);
	else if(name == "aspect_tol") aspect_tol = v;
	else if(name == "alpha") alpha = v;
	else if(name == "max_missed") max_missed = (int)floor(v + 0.5);
	else {
		error = "unknown parameter " + name;
		return false;
	}
	Normalize();
	return true;
}

static void AddClass(Vector<WindowClassSize>& v, const String& name, int w, int h)
{
	WindowClassSize& c = v.Add();
	c.name = name; c.w = w; c.h = h;
}

static Vector<WindowClassSize> LoadClasses()
{
	Vector<WindowClassSize> v;
	String file = GetEnv("GUIPARSER_WINDOW_CLASSES");
	if(!file.IsEmpty()) {
		try {
			Value j = ParseJSON(LoadFile(file));
			if(j.Is<ValueArray>())
				for(const Value& e : ValueArray(j)) {
					if(!e.Is<ValueMap>()) continue;
					ValueMap m = e;
					int w = (int)m["w"], h = (int)m["h"];
					String n = m["name"];
					if(w > 0 && h > 0 && !n.IsEmpty()) AddClass(v, n, w, h);
				}
		}
		catch(Exc&) {}
	}
	if(v.IsEmpty()) {
		AddClass(v, "960x640", 960, 640);
		AddClass(v, "1024x768", 1024, 768);
		AddClass(v, "1280x720", 1280, 720);
		AddClass(v, "1920x1080", 1920, 1080);
	}
	return v;
}

const Vector<WindowClassSize>& KnownWindowClasses()
{
	static Vector<WindowClassSize> *v = new Vector<WindowClassSize>(LoadClasses());   // intentionally leaked
	return *v;
}

String MatchWindowClass(int w, int h)
{
	for(const WindowClassSize& c : KnownWindowClasses())
		if(abs(w - c.w) <= c.w * 3 / 100 && abs(h - c.h) <= c.h * 3 / 100)
			return c.name;
	return String();
}

static const struct { const char *name; double value; } ratios[] = {
	{ "4:3", 4.0 / 3 }, { "3:2", 1.5 }, { "16:10", 1.6 }, { "16:9", 16.0 / 9 },
};

static bool NearestRatio(int w, int h, double tol, String& name)
{
	double ar = (double)w / h;
	int best = -1;
	double best_d = 1e9;
	for(int i = 0; i < 4; i++) {
		double d = fabs(ar - ratios[i].value) / ratios[i].value;
		if(d < best_d) { best_d = d; best = i; }
	}
	if(best < 0 || best_d > tol)
		return false;
	name = ratios[best].name;
	return true;
}

String RgbToGray(const String& rgb, int w, int h)
{
	String g;
	if((int64)rgb.GetCount() != (int64)w * h * 3)
		return g;
	StringBuffer b(w * h);
	const byte *s = (const byte *)~rgb;
	for(int i = 0; i < w * h; i++)
		b[i] = (char)((s[i * 3] * 299 + s[i * 3 + 1] * 587 + s[i * 3 + 2] * 114) / 1000);
	g = b;
	return g;
}

void DetectWindows(const byte *gray, int w, int h, double scale, const DetectParams& pin, Vector<WindowBox>& out)
{
	out.Clear();
	if(!gray || w < 8 || h < 8 || !(scale > 0))
		return;
	DetectParams p = pin;
	p.Normalize();
	const int cell = clamp(min(w, h) / 300, 2, 8);
	const int gx = (w + cell - 1) / cell, gy = (h + cell - 1) / cell;
	Vector<byte> on;
	on.SetCount(gx * gy, 0);
	for(int cy = 0; cy < gy; cy++)
		for(int cx = 0; cx < gx; cx++) {
			int x1 = min(w, (cx + 1) * cell), y1 = min(h, (cy + 1) * cell);
			int n = 0, total = (x1 - cx * cell) * (y1 - cy * cell);
			for(int y = cy * cell; y < y1; y++) {
				const byte *row = gray + (int64)y * w;
				for(int x = cx * cell; x < x1; x++)
					n += row[x] > p.threshold;
			}
			on[cy * gx + cx] = n * 8 >= total;   // at least 1/8 of the cell is not black
		}
	// Connected regions of "on" cells (8-neighbourhood).
	Vector<int> label;
	label.SetCount(gx * gy, 0);
	int next = 0;
	Vector<int> stack;
	for(int s = 0; s < gx * gy; s++) {
		if(!on[s] || label[s])
			continue;
		next++;
		int minx = gx, miny = gy, maxx = -1, maxy = -1, cells = 0;
		stack.Clear();
		stack.Add(s);
		label[s] = next;
		while(stack.GetCount()) {
			int c = stack.Pop();
			int cx = c % gx, cy = c / gx;
			cells++;
			minx = min(minx, cx); maxx = max(maxx, cx);
			miny = min(miny, cy); maxy = max(maxy, cy);
			for(int dy = -1; dy <= 1; dy++)
				for(int dx = -1; dx <= 1; dx++) {
					int nx = cx + dx, ny = cy + dy;
					if(nx < 0 || ny < 0 || nx >= gx || ny >= gy)
						continue;
					int n = ny * gx + nx;
					if(on[n] && !label[n]) {
						label[n] = next;
						stack.Add(n);
					}
				}
		}
		int box_cells = (maxx - minx + 1) * (maxy - miny + 1);
		double fill = (double)cells / box_cells;
		if(fill < 0.5)
			continue;
		// Trim to a pixel box: edge rows and columns need a few pixels above the threshold (not one noisy pixel).
		int px0 = minx * cell, py0 = miny * cell, px1 = min(w, (maxx + 1) * cell), py1 = min(h, (maxy + 1) * cell);
		const int support = 3;
		int x0 = px1, x1 = px0 - 1, y0 = py1, y1 = py0 - 1;
		Vector<int> colc, rowc;
		colc.SetCount(px1 - px0, 0);
		rowc.SetCount(py1 - py0, 0);
		for(int y = py0; y < py1; y++) {
			const byte *row = gray + (int64)y * w;
			for(int x = px0; x < px1; x++)
				if(row[x] > p.threshold) {
					colc[x - px0]++;
					rowc[y - py0]++;
				}
		}
		for(int x = px0; x < px1; x++)
			if(colc[x - px0] >= support) { x0 = min(x0, x); x1 = max(x1, x); }
		for(int y = py0; y < py1; y++)
			if(rowc[y - py0] >= support) { y0 = min(y0, y); y1 = max(y1, y); }
		if(x1 < x0 || y1 < y0)
			continue;
		WindowBox b;
		b.x = (int)floor(x0 * scale + 0.5);
		b.y = (int)floor(y0 * scale + 0.5);
		b.w = (int)floor((x1 + 1 - x0) * scale + 0.5);
		b.h = (int)floor((y1 + 1 - y0) * scale + 0.5);
		b.fill = fill;
		if(b.w < p.min_w || b.h < p.min_h || (int64)b.w * b.h < p.min_area)
			continue;
		if(!NearestRatio(b.w, b.h, p.aspect_tol, b.ratio))
			continue;
		b.window_class = MatchWindowClass(b.w, b.h);
		out.Add(b);
	}
	Sort(out, [](const WindowBox& a, const WindowBox& b) { return a.y != b.y ? a.y < b.y : a.x < b.x; });
}

double BoxIou(double ax, double ay, double aw, double ah, double bx, double by, double bw, double bh)
{
	double ix = max(0.0, min(ax + aw, bx + bw) - max(ax, bx));
	double iy = max(0.0, min(ay + ah, by + bh) - max(ay, by));
	double inter = ix * iy, uni = aw * ah + bw * bh - inter;
	return uni > 0 ? inter / uni : 0;
}

void WindowTracker::Update(const Vector<WindowBox>& found, const DetectParams& pin)
{
	DetectParams p = pin;
	p.Normalize();
	frame++;
	Vector<bool> used;
	used.SetCount(found.GetCount(), false);
	Vector<bool> matched;
	matched.SetCount(tracks.GetCount(), false);
	// Greedy matching, best IoU first.
	for(;;) {
		double best = 0.3;
		int bt = -1, bf = -1;
		for(int t = 0; t < tracks.GetCount(); t++) {
			if(matched[t]) continue;
			const TrackedWindow& tw = tracks[t];
			for(int f = 0; f < found.GetCount(); f++) {
				if(used[f]) continue;
				double iou = BoxIou(tw.x, tw.y, tw.w, tw.h, found[f].x, found[f].y, found[f].w, found[f].h);
				if(iou > best) { best = iou; bt = t; bf = f; }
			}
		}
		if(bt < 0) break;
		matched[bt] = true;
		used[bf] = true;
		TrackedWindow& tw = tracks[bt];
		const WindowBox& b = found[bf];
		tw.x += p.alpha * (b.x - tw.x);
		tw.y += p.alpha * (b.y - tw.y);
		tw.w += p.alpha * (b.w - tw.w);
		tw.h += p.alpha * (b.h - tw.h);
		tw.raw = b;
		tw.window_class = b.window_class;
		tw.ratio = b.ratio;
		tw.hits++;
		tw.missed = 0;
		tw.age++;
		tw.seen_frame = frame;
	}
	for(int t = 0; t < tracks.GetCount(); t++)
		if(!matched[t]) {
			tracks[t].missed++;
			tracks[t].age++;
		}
	// Drop: a candidate that missed once, a confirmed window that missed too long.
	for(int t = tracks.GetCount() - 1; t >= 0; t--)
		if((!tracks[t].confirmed && tracks[t].missed >= 1) || tracks[t].missed > p.max_missed)
			tracks.Remove(t);
	// New candidates.
	for(int f = 0; f < found.GetCount(); f++)
		if(!used[f]) {
			TrackedWindow tw;
			tw.x = found[f].x; tw.y = found[f].y; tw.w = found[f].w; tw.h = found[f].h;
			tw.raw = found[f];
			tw.window_class = found[f].window_class;
			tw.ratio = found[f].ratio;
			tw.hits = 1;
			tw.age = 1;
			tw.seen_frame = frame;
			tracks.Add(pick(tw));
		}
	// Confirm after two matches; the id is the lowest free number.
	for(int t = 0; t < tracks.GetCount(); t++) {
		if(tracks[t].confirmed || tracks[t].hits < 2)
			continue;
		int id = 1;
		for(;;) {
			bool taken = false;
			for(const TrackedWindow& o : tracks)
				if(o.confirmed && o.id == id) taken = true;
			if(!taken) break;
			id++;
		}
		tracks[t].id = id;
		tracks[t].confirmed = true;
	}
}

int WindowTracker::ConfirmedCount() const
{
	int n = 0;
	for(const TrackedWindow& t : tracks)
		n += t.confirmed;
	return n;
}

Vector<TrackedWindow> WindowTracker::Confirmed() const
{
	Vector<TrackedWindow> v;
	for(const TrackedWindow& t : tracks)
		if(t.confirmed)
			v.Add(clone(t));
	Sort(v, [](const TrackedWindow& a, const TrackedWindow& b) { return a.id < b.id; });
	return v;
}

END_UPP_NAMESPACE
