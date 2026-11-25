#include "VideoFeedApp.h"
#include <unistd.h>
#include <sys/stat.h>

NAMESPACE_UPP

// HMAC-SHA256 token, compatible with the live port of VideoServer (MakeLiveToken / CheckLiveToken there):
// "<expiry>.<hex HMAC-SHA256(secret, "videofeed:<app>/<stream>:<expiry>")>".
static String HmacSha256Hex(const String& key_in, const String& msg)
{
	byte k[64];
	memset(k, 0, sizeof(k));
	if(key_in.GetCount() > 64) SHA256(k, key_in);
	else memcpy(k, ~key_in, key_in.GetCount());
	String ipad, opad;
	for(int i = 0; i < 64; i++) { ipad.Cat((char)(k[i] ^ 0x36)); opad.Cat((char)(k[i] ^ 0x5C)); }
	byte inner[32], outer[32];
	SHA256(inner, ipad + msg);
	SHA256(outer, opad + String((const char *)inner, 32));
	return HexString(String((const char *)outer, 32));
}

String VideoFeedHmacToken(const String& secret, const String& app, const String& stream, int64 expiry_unix)
{
	String e = AsString(expiry_unix);
	return e + "." + HmacSha256Hex(secret, "videofeed:" + app + "/" + stream + ":" + e);
}

static String RandomSecret()
{
	String s;
	FILE *f = fopen("/dev/urandom", "rb");
	if(f) {
		byte b[32];
		if(fread(b, 1, sizeof(b), f) == sizeof(b)) s = HexString(String((const char *)b, sizeof(b)));
		fclose(f);
	}
	if(s.IsEmpty())
		s = SHA256String(AsString(msecs()) + AsString((int)getpid()) + AsString(Random()));
	return s;
}

VideoFeedService::VideoFeedService()
{
	String home = GetHomeDirectory();
	server_bin = GetEnv("VIDEOFEED_SERVER_BIN");
		media_dir = GetEnv("VIDEOFEED_MEDIA_DIR");
	if(media_dir.IsEmpty()) media_dir = AppendFileName(home, "Videos");
	bind_ip = GetEnv("VIDEOFEED_BIND");
	if(bind_ip.IsEmpty()) bind_ip = "0.0.0.0";
	String p = GetEnv("VIDEOFEED_HTTP_PORT");
	if(!p.IsEmpty() && StrInt(p) > 0 && StrInt(p) < 65536) http_port = StrInt(p);
	secret = RandomSecret();
	log_path = AppendFileName(GetTempPath(), "videofeed-" + AsString((int)getpid()) + ".log");
}

VideoFeedService::~VideoFeedService()
{
	Stop();
	FileDelete(log_path);
}

VideoFeedService& VideoFeedService::The()
{
	static VideoFeedService *s = new VideoFeedService;      // intentionally leaked: outlives the engine at exit
	return *s;
}

Vector<VideoFeedChannel> VideoFeedService::Channels()
{
	Vector<VideoFeedChannel> v;
	VideoFeedChannel c;
	c.id = "live";   c.title = "Live stream (network URL)"; v.Add(c);
	c.id = "camera"; c.title = "Camera (/dev/video0)";      v.Add(c);
	c.id = "file";   c.title = "File";                      v.Add(c);
	c.id = "pattern"; c.title = "Test pattern";              v.Add(c);
	return v;
}

bool VideoFeedService::IsChannel(const String& id)
{
	for(const VideoFeedChannel& c : Channels())
		if(c.id == id) return true;
	return false;
}

bool VideoFeedService::ValidCameraDevice(const String& dev)
{
	if(!dev.StartsWith("/dev/video") || dev.GetCount() < 11 || dev.GetCount() > 14) return false;
	for(int i = 10; i < dev.GetCount(); i++)
		if(!IsDigit(dev[i])) return false;
	return true;
}

bool VideoFeedService::ValidStreamUrl(const String& url)
{
	if(url.GetCount() < 8 || url.GetCount() > 500) return false;
	if(!(url.StartsWith("rtmp://") || url.StartsWith("rtmps://") || url.StartsWith("http://") ||
	     url.StartsWith("https://") || url.StartsWith("rtsp://")))
		return false;
	for(int i = 0; i < url.GetCount(); i++)
		if((byte)url[i] <= 32 || (byte)url[i] >= 127) return false;
	return true;
}

bool VideoFeedService::ValidMediaName(const String& name)
{
	if(name.IsEmpty() || name.GetCount() > 200 || name[0] == '.') return false;
	for(int i = 0; i < name.GetCount(); i++) {
		int c = (byte)name[i];
		if(c == '/' || c == '\\' || c < 32 || c == 127) return false;
	}
	return true;
}

bool VideoFeedService::ServerAvailable() const
{
	struct stat st;
	return stat(server_bin, &st) == 0 && S_ISREG(st.st_mode) && access(server_bin, X_OK) == 0;
}

Vector<String> VideoFeedService::ListMedia() const
{
	Vector<String> v;
	FindFile ff(AppendFileName(media_dir, "*"));
	while(ff) {
		if(ff.IsFile()) {
			String n = ff.GetName();
			String e = ToLower(GetFileExt(n));
			if(ValidMediaName(n) && (e == ".mp4" || e == ".mkv" || e == ".webm" || e == ".avi" || e == ".mov" || e == ".flv" || e == ".m4v" || e == ".ts"))
				v.Add(n);
		}
		ff.Next();
	}
	Sort(v);
	return v;
}

Vector<String> VideoFeedService::ListCameras() const
{
	Vector<String> v;
	FindFile ff("/dev/video*");
	while(ff) {
		String n = "/dev/" + ff.GetName();
		if(ValidCameraDevice(n)) v.Add(n);
		ff.Next();
	}
	Sort(v);
	return v;
}

bool VideoFeedService::IsRunning()
{
	Mutex::Lock __(mu);
	if(proc && !proc->IsRunning()) {
		last_error = "VideoServer exited (see " + log_path + ")";
		proc.Clear();
	}
	return (bool)proc;
}

void VideoFeedService::Stop()
{
	Mutex::Lock __(mu);
	if(proc) {
		proc->Kill();
		int64 end = msecs() + 2000;
		while(proc->IsRunning() && msecs() < end) Sleep(20);
		proc.Clear();
	}
}

bool VideoFeedService::Start(const String& ch, const String& a, String& error)
{
	if(!IsChannel(ch)) { error = "unknown channel"; return false; }
	Vector<String> args;
	args << "--live" << "--exit-with-parent" << "--rtmp-port" << "0" << "--http-port" << AsString(http_port) << "--bind" << bind_ip;
	String source_arg = a;
	if(ch == "pattern") {
		args << "--source" << PatternSource();
	}
	else if(ch == "camera") {
		if(source_arg.IsEmpty()) source_arg = "/dev/video0";
		if(!ValidCameraDevice(source_arg)) { error = "invalid camera device"; return false; }
		args << "--device" << source_arg << "--size" << "640x480" << "--fps" << "30";
	}
	else if(ch == "file") {
		if(!ValidMediaName(source_arg)) { error = "invalid file name"; return false; }
		String full = AppendFileName(media_dir, source_arg);
		if(!FileExists(full)) { error = "file not found in the media directory"; return false; }
		args << "--video" << full;
	}
	else if(ch == "live") {
		if(!ValidStreamUrl(source_arg)) { error = "stream URL must be rtmp(s)://, http(s):// or rtsp:// without spaces"; return false; }
		args << "--url" << source_arg;
	}
	if(!ServerAvailable()) {
		error = "VideoServer binary not found or not executable: " + server_bin;
		return false;
	}
	Stop();
	Mutex::Lock __(mu);
	// stdout/stderr go to a log file: LocalProcess pipes would stall the child once they fill up
	Vector<String> sh;
	// close every inherited descriptor above stderr first (the portal's listening sockets must not leak into the child)
	sh << "-c" << "i=3; while [ $i -lt 256 ]; do eval \"exec $i>&-\"; i=$((i+1)); done; exec \"$0\" \"$@\" >>\"" + log_path + "\" 2>&1" << server_bin;
	for(const String& s : args) sh << s;
	setenv("VSM_LIVE_SECRET", secret, 1);
	proc.Create();
	if(!proc->Start("/bin/sh", sh)) {
		proc.Clear();
		error = "cannot start VideoServer";
		last_error = error;
		return false;
	}
	channel = ch;
	arg = source_arg;
	last_error.Clear();
	return true;
}

String VideoFeedService::Get(const String& path_and_query, int timeout_ms, int& status, String& error)
{
	HttpRequest req("http://127.0.0.1:" + AsString(http_port) + path_and_query);
	req.Timeout(timeout_ms);
	String body = req.Execute();
	status = req.GetStatusCode();
	if(req.IsError() || status == 0) {
		error = req.GetErrorDesc().IsEmpty() ? String("no answer from VideoServer") : req.GetErrorDesc();
		return String();
	}
	return body;
}

bool VideoFeedService::WaitReady(int timeout_ms)
{
	int64 end = msecs() + timeout_ms;
	while(msecs() < end) {
		if(!IsRunning()) return false;
		int status = 0;
		String err;
		String body = Get("/status?t=" + Token(60), 1000, status, err);
		if(status == 200 && body.Find("\"flv_video_tags\"") >= 0) {
			// ready when the encoder has produced video (HLS segment written or frames fed)
			Value v = ParseJSON(body);
			if(v.Is<ValueMap>() && (int64)((ValueMap)v)["frames_fed"] > 5 && (int64)((ValueMap)v)["flv_video_tags"] > 2 &&
			   (int64)((ValueMap)v)["mjpeg_frames"] > 0)
				return true;
		}
		Sleep(250);
	}
	return false;
}

String VideoFeedService::Token(int ttl_s)
{
	return VideoFeedHmacToken(secret, AppName(), StreamName(), (int64)time(nullptr) + ttl_s);
}

String VideoFeedService::Control(const String& cmd, const String& value, String& error)
{
	if(!IsRunning()) { error = "video server is not running"; return String(); }
	static const char *allowed[] = { "speed", "preset", "pause", "resume", "step", "info" };
	bool ok = false;
	for(const char *a : allowed) if(cmd == a) ok = true;
	if(!ok) { error = "unknown command"; return String(); }
	String q = "/" + String(AppName()) + "/control?cmd=" + cmd;
	if(cmd == "speed") q << "&value=" << UrlEncode(value);
	else if(cmd == "preset") q << "&dir=" << (StrInt(value) >= 0 ? "1" : "-1");
	else if(cmd == "step") q << "&n=" << clamp(StrInt(value.IsEmpty() ? String("1") : value), 1, 60);
	q << "&t=" << Token(60);
	int status = 0;
	String body = Get(q, 3000, status, error);
	if(status != 200 && error.IsEmpty()) error = "video server answered " + AsString(status);
	return body;
}

String VideoFeedService::Status(String& error)
{
	if(!IsRunning()) { error = "video server is not running"; return String(); }
	int status = 0;
	String body = Get("/status?t=" + Token(60), 2000, status, error);
	if(status != 200 && error.IsEmpty()) error = "video server answered " + AsString(status);
	return body;
}

END_UPP_NAMESPACE
