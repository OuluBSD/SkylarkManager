#include "GuiParserApp.h"
#include <VideoFeedApp/VideoFeedApp.h>
#include <math.h>

NAMESPACE_UPP

static String ShQuote(const String& s)
{
	String r = "'";
	for(char c : s) {
		if(c == '\'') r << "'\\''";
		else r.Cat(c);
	}
	r << "'";
	return r;
}

GuiParserService& GuiParserService::The()
{
	static GuiParserService *s = new GuiParserService;   // lives to process exit: the thread uses it
	return *s;
}

GuiParserService::~GuiParserService()
{
	Stop();
}

DetectParams GuiParserService::Params()
{
	Mutex::Lock __(mu);
	return params;
}

void GuiParserService::SetParams(const DetectParams& p)
{
	Mutex::Lock __(mu);
	params = p;
	params.Normalize();
}

void GuiParserService::Snapshot(Vector<TrackedWindow>& w, GuiParserMetrics& m)
{
	Mutex::Lock __(mu);
	w.Clear();
	for(const TrackedWindow& t : windows)
		w.Add(t);
	m = metrics;
	m.age_ms = last_frame_ms ? (double)(msecs() - last_frame_ms) : 0;
	m.tables = windows.GetCount();
}

void GuiParserService::Start()
{
	Mutex::Lock __(mu);
	if(started)
		return;
	started = true;
	stop = false;
	thread.Run([this] { Run(); });
}

void GuiParserService::Stop()
{
	{
		Mutex::Lock __(mu);
		if(!started)
			return;
		stop = true;
	}
	thread.Wait();
	Mutex::Lock __(mu);
	started = false;
	metrics.running = false;
}

String GuiParserService::ResolveSource(String& description)
{
	String env = TrimBoth(GetEnv("GUIPARSER_SOURCE"));
	if(env.GetCount()) {
		description = env.StartsWith("lavfi:") ? "test source (lavfi)" : "test source";
		return env;
	}
	VideoFeedService& vf = VideoFeedService::The();
	if(!vf.IsRunning())
		return String();
	String token = vf.Token(6 * 3600);
	if(token.IsEmpty())
		return String();
	description = "VideoFeed " + vf.Channel() + (vf.Arg().GetCount() ? " (" + vf.Arg() + ")" : String());
	return "http://127.0.0.1:" + AsString(vf.HttpPort()) + "/" + VideoFeedService::AppName() + "/"
	       + VideoFeedService::StreamName() + ".mjpeg?t=" + token;
}

// Runs one ffmpeg until it ends, the service stops or the source changes. Returns false when it could not start.
bool GuiParserService::Follow(const String& input, bool lavfi, const String& description, int generation)
{
	String spec = lavfi ? input.Mid(6) : input;
	String probe = "timeout 12 ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0 ";
	if(lavfi) probe << "-f lavfi ";
	probe << "-i " << ShQuote(spec) << " 2>/dev/null";
	Vector<String> probe_args;
	probe_args << "-c" << probe;
	String out = TrimBoth(Sys("/bin/sh", probe_args));
	int comma = out.Find(',');
	int sw = comma > 0 ? ScanInt(out.Left(comma)) : 0;
	int sh = comma > 0 ? ScanInt(TrimBoth(out.Mid(comma + 1))) : 0;
	if(sw < 16 || sh < 16 || sw > 16384 || sh > 16384) {
		Mutex::Lock __(mu);
		metrics.error = "cannot read the video size of the source"; RLOG("probe failed: " << probe << " -> [" << out << "]");
		return false;
	}
	int aw = min(sw, 960) & ~1;
	int ah = ((int)floor((double)sh * aw / sw + 0.5)) & ~1;
	if(ah < 8) ah = 8;
	double scale = (double)sw / aw;
	String vf = "fps=10,scale=" + AsString(aw) + ":" + AsString(ah) + ",format=gray";
	String cmd = "i=3; while [ $i -lt 256 ]; do eval \"exec $i>&-\"; i=$((i+1)); done; exec ffmpeg -nostdin -v error ";
	if(lavfi) cmd << "-re -f lavfi ";
	cmd << "-i " << ShQuote(spec) << " -vf " << ShQuote(vf) << " -f rawvideo -pix_fmt gray - 2>/dev/null";
	LocalProcess proc;
	proc.ConvertCharset(false);   // raw frame bytes
	Vector<String> args;
	args << "-c" << cmd;
	if(!proc.Start("/bin/sh", args)) {
		Mutex::Lock __(mu);
		metrics.error = "cannot start ffmpeg";
		return false;
	}
	{
		Mutex::Lock __(mu);
		tracker.Clear();
		windows.Clear();
		frame_times.Clear();
		metrics = GuiParserMetrics();
		metrics.running = true;
		metrics.source = description;
		metrics.frame_w = sw; metrics.frame_h = sh;
		metrics.analysis_w = aw; metrics.analysis_h = ah;
	}
	const int frame_bytes = aw * ah;
	String buf;
	int64 last_check = msecs();
	Vector<WindowBox> found;
	while(!stop) {
		String chunk;
		proc.Read(chunk);
		if(chunk.GetCount())
			buf.Cat(chunk);
		else {
			if(!proc.IsRunning())
				break;
			Sleep(4);
		}
		if(buf.GetCount() > frame_bytes * 8)      // never fall behind: keep only the newest frames
			buf.Remove(0, buf.GetCount() - frame_bytes * 2);
		while(buf.GetCount() >= frame_bytes) {
			String frame = buf.Left(frame_bytes);
			buf.Remove(0, frame_bytes);
			if(buf.GetCount() >= frame_bytes)       // a newer frame is waiting: skip this one
				continue;
			DetectParams p = Params();
			int64 t0 = usecs();
			DetectWindows((const byte *)~frame, aw, ah, scale, p, found);
			double ms = (usecs() - t0) / 1000.0;
			Mutex::Lock __(mu);
			tracker.Update(found, p);
			windows = tracker.Confirmed();
			int64 now = msecs();
			last_frame_ms = now;
			frame_times.Add((double)now);
			while(frame_times.GetCount() > 1 && now - frame_times[0] > 3000)
				frame_times.Remove(0);
			metrics.frames++;
			metrics.detect_ms = ms;
			metrics.fps = frame_times.GetCount() > 1 ? (frame_times.GetCount() - 1) * 1000.0 / (frame_times.Top() - frame_times[0]) : 0;
			metrics.error.Clear();
		}
		if(msecs() - last_check > 1000) {
			last_check = msecs();
			String d;
			String now_input = ResolveSource(d);
			if(now_input.IsEmpty() || d != description)
				break;      // the feed stopped or changed: start over
		}
	}
	bool ended = !stop && !proc.IsRunning();
	proc.Kill();
	Mutex::Lock __(mu);
	if(ended)
		metrics.error = "the video stream ended";
	metrics.running = false;
	windows.Clear();
	return true;
}

void GuiParserService::Run()
{
	int generation = 0;
	while(!stop) {
		String description;
		String input = ResolveSource(description);
		if(input.IsEmpty()) {
			{
				Mutex::Lock __(mu);
				if(metrics.running || metrics.error.IsEmpty())
					metrics.error = "no video feed is running";
				metrics.running = false;
				windows.Clear();
			}
			for(int i = 0; i < 10 && !stop; i++) Sleep(50);
			continue;
		}
		bool ok = Follow(input, input.StartsWith("lavfi:"), description, ++generation);
		for(int i = 0; i < (ok ? 10 : 20) && !stop; i++) Sleep(50);
	}
}

END_UPP_NAMESPACE
