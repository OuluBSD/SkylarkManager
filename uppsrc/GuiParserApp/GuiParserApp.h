#ifndef _GuiParserApp_GuiParserApp_h_
#define _GuiParserApp_GuiParserApp_h_

#include <Core/Core.h>

NAMESPACE_UPP

// ---------------------------------------------------------------------------
// GuiParserApp: finds application windows on a black background in live video.
//
// Stage 1 (this version): the windows sit on a black background. A frame is thresholded on luminance, the
// non-black cells are grouped into connected regions (after a one-cell closing), each region is trimmed to a
// pixel bounding box, and regions that are too small, not rectangular enough or not of a common window aspect
// ratio (4:3, 3:2, 16:10, 16:9) are dropped. A region whose size matches a known window class (by default
// 960x640, 1024x768, 1280x720, 1920x1080; GUIPARSER_WINDOW_CLASSES names a JSON file [{"name","w","h"}] that replaces
// them) gets its name.
// A tracker keeps window ids ("Table 1", ...) from frame to frame by IoU matching, smooths the coordinates
// with an exponential average and drops a window only after it was missing for several frames.
// The service feeds the detector from the live stream of the VideoFeed service (MJPEG of the VideoServer)
// through one ffmpeg process that delivers small gray frames; coordinates are reported in source pixels.
// ---------------------------------------------------------------------------

struct DetectParams {
	int    threshold = 24;         // luminance above this is "not black" (1..254)
	int    min_w = 300;            // smallest window, source pixels
	int    min_h = 200;
	int    min_area = 60000;       // smallest window area, source pixels squared
	double aspect_tol = 0.15;      // relative distance to the nearest common window aspect ratio
	double alpha = 0.5;            // tracker smoothing: weight of the new measurement (0.05..1)
	int    max_missed = 10;        // frames a confirmed window may be missing before it is dropped

	void Normalize();              // clamps every field into its range
	bool Set(const String& name, double value, String& error);   // by field name; refuses unknown names and NaN
};

struct WindowBox : Moveable<WindowBox> {
	int    x = 0, y = 0, w = 0, h = 0;
	String window_class;           // matched class name, or empty
	String ratio;                  // "4:3", "3:2", "16:10", "16:9"
	double fill = 0;               // share of the box that is not black (0..1)

	WindowBox() {}
	WindowBox(int x_, int y_, int w_, int h_) : x(x_), y(y_), w(w_), h(h_) {}
};

struct WindowClassSize : Moveable<WindowClassSize> {
	String name;
	int w = 0, h = 0;
};
// Built-in sizes, or the file named by GUIPARSER_WINDOW_CLASSES (JSON array of {"name","w","h"}) when it is readable.
const Vector<WindowClassSize>& KnownWindowClasses();
String MatchWindowClass(int w, int h);   // within 3% on both sides, else empty

// One frame: gray8 pixels (w*h). scale = source pixels per analysis pixel (boxes are returned in source pixels).
void DetectWindows(const byte *gray, int w, int h, double scale, const DetectParams& p, Vector<WindowBox>& out);
// Luminance (0..255) from rgb8 pixels.
String RgbToGray(const String& rgb, int w, int h);

struct TrackedWindow : Moveable<TrackedWindow> {
	int    id = 0;                 // "Table <id>"
	double x = 0, y = 0, w = 0, h = 0;   // smoothed
	WindowBox raw;                 // last measurement
	String window_class, ratio;
	int    hits = 0, missed = 0, age = 0;
	bool   confirmed = false;
	int    seen_frame = 0;
};

class WindowTracker {
public:
	// A window is confirmed after two matches. Boxes are matched to tracks by IoU >= 0.3.
	void Update(const Vector<WindowBox>& found, const DetectParams& p);
	void Clear() { tracks.Clear(); frame = 0; }
	int  Frame() const { return frame; }
	int  ConfirmedCount() const;
	Vector<TrackedWindow> Confirmed() const;   // sorted by id
private:
	Vector<TrackedWindow> tracks;
	int frame = 0;
};

double BoxIou(double ax, double ay, double aw, double ah, double bx, double by, double bw, double bh);

struct GuiParserMetrics {
	bool   running = false;
	String source;                 // description, never contains a token
	String error;
	int    frame_w = 0, frame_h = 0;   // source size
	int    analysis_w = 0, analysis_h = 0;
	int64  frames = 0;
	double fps = 0;                // processed frames per second (last seconds)
	double detect_ms = 0;          // time spent in the detector for the last frame
	double age_ms = 0;             // time since the last frame was processed
	int    tables = 0;
};

class GuiParserService {
public:
	static GuiParserService& The();
	~GuiParserService();

	DetectParams Params();
	void         SetParams(const DetectParams& p);
	void         Snapshot(Vector<TrackedWindow>& windows, GuiParserMetrics& m);
	void         Start();          // starts the follower thread (idempotent)
	void         Stop();
	// ffmpeg input of the current source; empty when there is none. Test hook: GUIPARSER_SOURCE ("lavfi:<graph>" or a URL).
	static String ResolveSource(String& description);

private:
	GuiParserService() {}
	void Run();
	bool Follow(const String& input, bool lavfi, const String& description, int generation);

	Mutex mu;
	DetectParams params;
	WindowTracker tracker;
	GuiParserMetrics metrics;
	Vector<TrackedWindow> windows;
	Thread thread;
	volatile bool stop = false, started = false;
	int64 last_frame_ms = 0;
	Vector<double> frame_times;
};

END_UPP_NAMESPACE

#endif
