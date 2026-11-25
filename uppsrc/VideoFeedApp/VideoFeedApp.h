#ifndef _VideoFeedApp_VideoFeedApp_h_
#define _VideoFeedApp_VideoFeedApp_h_

#include <Core/Core.h>

NAMESPACE_UPP

// ---------------------------------------------------------------------------
// VideoFeedApp: browser playback of a VideoServer live stream.
//
// The webapp supervises one VideoServer process (`VideoServer --live`) and sits in front of it:
//  * the process is started with the HTTP live port bound to all interfaces and an access secret in its
//    environment (VSM_LIVE_SECRET); every request to the live port needs a token (?t=<expiry>.<hmac>)
//  * the signed-in user gets such a token from api/state, so the browser can read the MJPEG / HLS /
//    snapshot streams straight from the live port while the live port itself is never open to anybody
//    who did not pass the portal's session check
//  * playback control (speed presets, pause, step) and the ring metrics go through the live port's
//    control / status endpoints, proxied by this service.
//
// Configuration (environment, read when the service is created):
//   VIDEOFEED_SERVER_BIN   path of the VideoServer binary (no default: the service is unavailable until it is set)
//   VIDEOFEED_MEDIA_DIR    directory whose video files can be played (default ~/Videos)
//   VIDEOFEED_HTTP_PORT    live port of the VideoServer (default 18441)
//   VIDEOFEED_PATTERN_SOURCE  name of the built-in test-pattern source of the VideoServer, also its stream name (default "pattern")
//   VIDEOFEED_BIND         listen address of the live port (default 0.0.0.0)
// ---------------------------------------------------------------------------

struct VideoFeedChannel : Moveable<VideoFeedChannel> {
	String id;       // pattern | camera | file | live
	String title;
};

class VideoFeedService {
public:
	VideoFeedService();
	~VideoFeedService();

	static VideoFeedService& The();

	static Vector<VideoFeedChannel> Channels();
	static bool IsChannel(const String& id);
	static bool ValidCameraDevice(const String& dev);          // /dev/video<N>
	static bool ValidStreamUrl(const String& url);             // rtmp(s)/http(s)/rtsp, no control characters
	static bool ValidMediaName(const String& name);            // plain file name, no path separators

	String ServerBinary() const { return server_bin; }
	bool   ServerAvailable() const;
	String MediaDir() const { return media_dir; }
	int    HttpPort() const { return http_port; }
	Vector<String> ListMedia() const;
	Vector<String> ListCameras() const;

	// Starts (or restarts) the VideoServer for a channel. arg: camera device, media file name, or stream URL.
	bool   Start(const String& channel, const String& arg, String& error);
	void   Stop();
	bool   IsRunning();
	bool   WaitReady(int timeout_ms);
	String Channel() const { return channel; }
	String Arg() const { return arg; }
	String LastError() const { return last_error; }

	// Access token for the live port (default one hour); empty when the server is not running.
	String Token(int ttl_s = 3600);
	// Control command (speed value=2 / preset dir=1 / pause / resume / step n=1 / info) -> VideoServer JSON.
	String Control(const String& cmd, const String& value, String& error);
	// /status of the live port (ring metrics etc.), JSON text.
	String Status(String& error);

	static const char *AppName() { return "live"; }
	static String PatternSource() { String s = GetEnv("VIDEOFEED_PATTERN_SOURCE"); return s.IsEmpty() ? String("pattern") : s; }
	static String StreamName() { return PatternSource(); }

private:
	String BuildCommandDescription() const;
	String Get(const String& path_and_query, int timeout_ms, int& status, String& error);

	Mutex  mu;
	One<LocalProcess> proc;
	String server_bin, media_dir, bind_ip;
	int    http_port = 18441;
	String secret;
	String channel, arg, last_error;
	String log_path;
};

String VideoFeedHmacToken(const String& secret, const String& app, const String& stream, int64 expiry_unix);

END_UPP_NAMESPACE

#endif
