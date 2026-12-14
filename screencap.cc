/*
 *  screencap.cc - Screenshots and screen recordings from inside the game
 *  (screencap.h).
 *
 *  Copyright (C) 2026 Britannia Relit. Distributed under the GNU GPL, version 2
 *  or later, like Exult.
 */

#ifdef HAVE_CONFIG_H
#	include <config.h>
#endif

#include "screencap.h"

#include "AudioMixer.h"
#include "Configuration.h"
#include "gamewin.h"
#include "ignore_unused_variable_warning.h"
#include "imagewin.h"
#include "mouse.h"
#include "utils.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#	ifndef WIN32_LEAN_AND_MEAN
#		define WIN32_LEAN_AND_MEAN
#	endif
#	include <windows.h>
#else
#	include <csignal>
#	include <sys/wait.h>
#endif

namespace {
	using Pentagram::AudioMixer;

	/*
	 *  Running ffmpeg: its output and errors go to a file, and its input
	 *  comes from us through a pipe, or from nowhere.
	 */

	class Process {
#ifdef _WIN32
		HANDLE proc     = nullptr;
		HANDLE in_write = nullptr;

		static std::wstring widen(const std::string& s) {
			const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
			std::wstring w(n > 0 ? n - 1 : 0, L'\0');
			if (n > 1) {
				MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
			}
			return w;
		}
#else
		FILE* pipe = nullptr;
#endif

	public:
		Process()                          = default;
		Process(const Process&)            = delete;
		Process& operator=(const Process&) = delete;

		~Process() {
			finish();
		}

		bool start(const std::vector<std::string>& args, const std::string& out_file, bool with_input) {
#ifdef _WIN32
			std::wstring cmd;
			for (const std::string& a : args) {
				if (!cmd.empty()) {
					cmd += L' ';
				}
				// (Nothing passed here has quotes in it or ends in a backslash.)
				cmd += L'"' + widen(a) + L'"';
			}
			SECURITY_ATTRIBUTES sa = {};
			sa.nLength             = sizeof(sa);
			sa.bInheritHandle      = TRUE;
			HANDLE out = CreateFileW(widen(out_file).c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
			HANDLE in_read = nullptr;
			if (with_input) {
				if (!CreatePipe(&in_read, &in_write, &sa, 1 << 20)) {
					in_read = in_write = nullptr;
				} else {
					SetHandleInformation(in_write, HANDLE_FLAG_INHERIT, 0);
				}
			} else {
				in_read = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
			}
			STARTUPINFOW si = {};
			si.cb           = sizeof(si);
			si.dwFlags      = STARTF_USESTDHANDLES;
			si.hStdInput    = in_read;
			si.hStdOutput   = out;
			si.hStdError    = out;
			PROCESS_INFORMATION pi = {};
			const BOOL          ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
			if (in_read && in_read != INVALID_HANDLE_VALUE) {
				CloseHandle(in_read);
			}
			if (out != INVALID_HANDLE_VALUE) {
				CloseHandle(out);
			}
			if (!ok) {
				if (in_write) {
					CloseHandle(in_write);
					in_write = nullptr;
				}
				return false;
			}
			CloseHandle(pi.hThread);
			proc = pi.hProcess;
			return !with_input || in_write;
#else
			auto quote = [](const std::string& a) {
				std::string q = "'";
				for (const char c : a) {
					q += c == '\'' ? std::string("'\\''") : std::string(1, c);
				}
				return q + "'";
			};
			std::string cmd;
			for (const std::string& a : args) {
				if (!cmd.empty()) {
					cmd += ' ';
				}
				cmd += quote(a);
			}
			const std::string redirect = " >" + quote(out_file) + " 2>&1";
			if (with_input) {
				// (ffmpeg gone, a write would kill us.)
				std::signal(SIGPIPE, SIG_IGN);
				pipe = popen((cmd + redirect).c_str(), "w");
				return pipe != nullptr;
			}
			const int status = std::system((cmd + redirect + " </dev/null").c_str());
			last_status      = (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
			return true;
#endif
		}

		bool write(const void* data, size_t len) {
#ifdef _WIN32
			const auto* p = static_cast<const char*>(data);
			while (len > 0 && in_write) {
				DWORD done = 0;
				if (!WriteFile(in_write, p, DWORD(std::min<size_t>(len, 1 << 24)), &done, nullptr) || done == 0) {
					return false;
				}
				p += done;
				len -= done;
			}
			return len == 0;
#else
			return pipe && std::fwrite(data, 1, len, pipe) == len;
#endif
		}

		// Close its input and wait for it.  Output: its exit code (-1 if it
		// didn't run).
		int finish() {
#ifdef _WIN32
			if (in_write) {
				CloseHandle(in_write);
				in_write = nullptr;
			}
			if (proc) {
				WaitForSingleObject(proc, INFINITE);
				DWORD code = DWORD(-1);
				GetExitCodeProcess(proc, &code);
				CloseHandle(proc);
				proc        = nullptr;
				last_status = int(code);
			}
#else
			if (pipe) {
				const int status = pclose(pipe);
				pipe             = nullptr;
				last_status      = (status != -1 && WIFEXITED(status)) ? WEXITSTATUS(status) : -1;
			}
#endif
			return last_status;
		}

		int last_status = -1;
	};

	// Run a program to its end.  Output: its exit code (-1 if it didn't run).
	int run(const std::vector<std::string>& args, const std::string& out_file) {
		Process p;
		if (!p.start(args, out_file, false)) {
			return -1;
		}
		return p.finish();
	}

	std::string read_file(const std::string& path) {
		std::ifstream     in(path, std::ios::binary);
		std::stringstream ss;
		ss << in.rdbuf();
		return ss.str();
	}

	std::string temp_path(const char* name) {
		const char* tmp = SDL_GetUserFolder(SDL_FOLDER_HOME);
#ifdef _WIN32
		if (const char* t = std::getenv("TEMP")) {
			return std::string(t) + "\\" + name;
		}
#else
		if (const char* t = std::getenv("TMPDIR")) {
			return std::string(t) + "/" + name;
		}
		if (U7exists("/tmp")) {
			return std::string("/tmp/") + name;
		}
#endif
		return std::string(tmp ? tmp : "") + name;
	}

	/*
	 *  Where things go.
	 */

	std::string config_string(const char* key, const char* fallback = "") {
		std::string v;
		if (config) {
			config->value(key, v, fallback);
		} else {
			v = fallback;
		}
		return v;
	}

	// The folder for shots or videos (made if it isn't there).
	std::string capture_folder(const char* key, SDL_Folder kind) {
		std::string dir = config_string(key);
		if (dir.empty()) {
			if (const char* base = SDL_GetUserFolder(kind)) {
				dir = std::string(base) + "Britannia Relit";
			} else {
				dir = get_system_path("<SAVEGAME>") + "/screenshots";
			}
		}
		while (dir.size() > 1 && (dir.back() == '/' || dir.back() == '\\')) {
			dir.pop_back();
		}
		U7mkdir(dir.c_str(), 0755, true);
		return dir;
	}

	// relit_2026-12-11_14-03-22 (with _2, _3... if that's taken).
	std::string new_name(const std::string& dir, const char* ext) {
		const std::time_t now = std::time(nullptr);
		std::tm           tm{};
#ifdef _WIN32
		localtime_s(&tm, &now);
#else
		localtime_r(&now, &tm);
#endif
		char stamp[64];
		std::strftime(stamp, sizeof(stamp), "relit_%Y-%m-%d_%H-%M-%S", &tm);
		std::string name = stamp;
		for (int i = 2; U7exists(dir + "/" + name + ext) && i < 1000; i++) {
			name = std::string(stamp) + "_" + std::to_string(i);
		}
		return name;
	}

	/*
	 *  Notices (drawn over the presented frame, so never recorded).
	 */

	std::string notice_text;
	Uint64      notice_until = 0;
	Uint64      flash_start  = 0;    // A screenshot's flash.
	bool        overlay_shown = false;

	constexpr Uint64 ms_ns      = 1000000;
	constexpr Uint64 flash_time = 220 * ms_ns;

	void notice(const std::string& text, int ms = 3000) {
		std::cout << "[capture] " << text << std::endl;
		notice_text  = text;
		notice_until = SDL_GetTicksNS() + Uint64(ms) * ms_ns;
	}

	/*
	 *  ffmpeg, and the encoder it's to use.
	 */

	struct Encoder {
		const char*              name;
		std::vector<std::string> args;
	};

	std::string ffmpeg_path;        // Found (empty: not yet looked for).
	bool        ffmpeg_missing = false;
	Encoder     encoder        = {nullptr, {}};

	bool find_ffmpeg() {
		if (!ffmpeg_path.empty()) {
			return true;
		}
		if (ffmpeg_missing) {
			return false;
		}
		const std::string log = temp_path("relit_ffmpeg_probe.txt");
		std::vector<std::string> tries;
		const std::string        set = config_string("config/capture/ffmpeg");
		if (!set.empty()) {
			tries.push_back(set);
		}
#ifdef _WIN32
		const char* exe = "ffmpeg.exe";
#else
		const char* exe = "ffmpeg";
#endif
		if (const char* base = SDL_GetBasePath()) {
			const std::string next_to = std::string(base) + exe;
			if (U7exists(next_to)) {
				tries.push_back(next_to);
			}
		}
		tries.emplace_back(exe);
#ifdef __APPLE__
		// (An app started from the Finder doesn't have Homebrew on its PATH.)
		tries.emplace_back("/opt/homebrew/bin/ffmpeg");
		tries.emplace_back("/usr/local/bin/ffmpeg");
#endif
		for (const std::string& t : tries) {
			if (run({t, "-hide_banner", "-version"}, log) == 0) {
				ffmpeg_path = t;
				break;
			}
		}
		if (ffmpeg_path.empty()) {
			ffmpeg_missing = true;
			std::remove(log.c_str());
			return false;
		}
		// The encoders, best first: those listed are tried on a tiny clip,
		// as a hardware one is listed whether or not the hardware's there.
		static const Encoder candidates[] = {
				{          "libx264", {"-preset", "veryfast", "-crf", "18"}},
				// (No B-frames: with NVENC's own choice of them OpenH264, the stock decoder of Fedora and
				// RHEL, shows one frame twice at every key frame, a hitch every two seconds.)
				{       "h264_nvenc", {"-preset", "p5", "-rc", "vbr", "-cq", "19", "-b:v", "0", "-bf", "0"}},
				{"h264_videotoolbox",                            {"-b:v", "20M"}},
				{          "h264_mf",                            {"-b:v", "20M"}},
				{      "libopenh264",                            {"-b:v", "20M"}},
				{            "mpeg4",                              {"-q:v", "2"}},
		};
		const std::string wanted = config_string("config/capture/encoder");
		if (!wanted.empty()) {
			encoder = {nullptr, {}};
			for (const Encoder& e : candidates) {
				if (wanted == e.name) {
					encoder = e;
				}
			}
			if (!encoder.name) {
				static std::string name;
				name    = wanted;
				encoder = {name.c_str(), {}};
			}
		} else {
			run({ffmpeg_path, "-hide_banner", "-encoders"}, log);
			const std::string list = read_file(log);
			for (const Encoder& e : candidates) {
				if (list.find(std::string(" ") + e.name + " ") == std::string::npos) {
					continue;
				}
				std::vector<std::string> test
						= {ffmpeg_path, "-hide_banner", "-loglevel", "error", "-f", "lavfi", "-i", "color=c=black:s=256x144:r=30:d=0.2", "-c:v", e.name};
				test.insert(test.end(), e.args.begin(), e.args.end());
				test.insert(test.end(), {"-pix_fmt", "yuv420p", "-f", "null", "-"});
				if (run(test, log) == 0) {
					encoder = e;
					break;
				}
			}
		}
		std::remove(log.c_str());
		if (!encoder.name) {
			ffmpeg_path.clear();
			ffmpeg_missing = true;
			return false;
		}
		std::cout << "[capture] Videos by " << ffmpeg_path << " with " << encoder.name << std::endl;
		return true;
	}

	/*
	 *  The game's sound, as it's mixed (on the audio thread).
	 */

	std::mutex          pcm_mutex;
	std::vector<sint16> pcm;
	int                 pcm_rate     = 0;
	int                 pcm_channels = 0;
	bool                pcm_on       = false;

	void audio_tap(const sint16* samples, size_t frames, int rate, int channels) {
		const std::lock_guard<std::mutex> lock(pcm_mutex);
		if (!pcm_on) {
			return;
		}
		if (pcm_rate == 0) {
			pcm_rate     = rate;
			pcm_channels = channels;
		}
		if (rate == pcm_rate && channels == pcm_channels) {
			pcm.insert(pcm.end(), samples, samples + frames * channels);
		}
	}

	/*
	 *  The microphone, from SDL's default recording device (its own track
	 *  in the video): mono, 48 kHz, read as SDL hands it over.
	 */

	constexpr int       mic_rate = 48000;
	std::mutex          mic_mutex;
	std::vector<sint16> mic;
	SDL_AudioStream*    mic_stream  = nullptr;
	Uint64              mic_t0      = 0;    // The recording's start (ns).
	bool                mic_started = false;
	std::string         mic_name;    // The device's.

	void SDLCALL mic_callback(void* userdata, SDL_AudioStream* stream, int additional, int total) {
		ignore_unused_variable_warning(userdata, additional, total);
		sint16 buf[4096];
		for (;;) {
			const int got = SDL_GetAudioStreamData(stream, buf, sizeof(buf));
			if (got <= 0) {
				break;
			}
			const size_t                      n = size_t(got) / sizeof(sint16);
			const std::lock_guard<std::mutex> lock(mic_mutex);
			if (!mic_started) {
				// It starts late (the device takes a moment to open): silence
				// up to where this first piece began, so it's in time.
				mic_started        = true;
				const Uint64 now   = SDL_GetTicksNS();
				const Uint64 piece = Uint64(n) * 1000000000ULL / mic_rate;
				if (now > mic_t0 + piece) {
					mic.assign(size_t((now - mic_t0 - piece) * mic_rate / 1000000000ULL), 0);
				}
			}
			mic.insert(mic.end(), buf, buf + n);
		}
	}

	// What's done to the microphone's track when the video's made.
	// config/capture/microphone_level: "auto" (default) brings speech up to
	// a steady loudness (-16 LUFS, a little over the game's sound), and
	// clearer: the rumble and some of the boom cut, a wide, gentle lift
	// round 2.5 kHz (a webcam's microphone sounds muffled without it) and
	// a light compressor.  Nothing stronger: more top end makes it shrill,
	// and a gate against the room's echo cuts off the ends of words.  A
	// number is a fixed gain in dB; 0 leaves it as it was recorded.
	std::string microphone_filter() {
		const std::string level = config_string("config/capture/microphone_level", "auto");
		if (level == "auto") {
			return "highpass=f=90,equalizer=f=300:t=q:w=0.7:g=-3,equalizer=f=2500:t=q:w=0.5:g=6,"
				   "acompressor=threshold=-22dB:ratio=2:attack=10:release=200:makeup=1,loudnorm=I=-16:TP=-1.5:LRA=11";
		}
		const double db = std::atof(level.c_str());
		if (db == 0.0) {
			return "";
		}
		char gain[64];
		std::snprintf(gain, sizeof(gain), "volume=%.1fdB,alimiter=limit=0.89", db);
		return gain;
	}

	// Output: false if there's no microphone to record.
	bool open_microphone(Uint64 t0) {
		if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
			return false;
		}
		{
			const std::lock_guard<std::mutex> lock(mic_mutex);
			mic.clear();
			mic_t0      = t0;
			mic_started = false;
		}
		const SDL_AudioSpec spec = {SDL_AUDIO_S16, 1, mic_rate};
		mic_stream               = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_RECORDING, &spec, mic_callback, nullptr);
		if (!mic_stream) {
			std::cerr << "[capture] No microphone: " << SDL_GetError() << std::endl;
			SDL_ClearError();
			SDL_QuitSubSystem(SDL_INIT_AUDIO);
			return false;
		}
		SDL_ResumeAudioStreamDevice(mic_stream);
		const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(mic_stream));
		mic_name = name ? name : "";
		std::cout << "[capture] Microphone: " << (name ? name : "(default)") << std::endl;
		return true;
	}

	void close_microphone() {
		if (mic_stream) {
			SDL_DestroyAudioStream(mic_stream);
			mic_stream = nullptr;
			SDL_QuitSubSystem(SDL_INIT_AUDIO);
		}
	}

	bool mic_has_sound() {
		const std::lock_guard<std::mutex> lock(mic_mutex);
		return mic_started;
	}

	/*
	 *  Waking a webcam's microphone: some webcams (an OBSBOT's) sleep when
	 *  no one's watching, and their microphone sleeps with them.  If the
	 *  microphone's sent nothing a moment after a recording starts, the
	 *  camera of the same make is opened (its pictures thrown away) until
	 *  the microphone's sound comes, for a few seconds at most; if the
	 *  camera's awake and the microphone still quiet, the microphone's
	 *  opened again.  config/capture/wake_camera: yes (default) or no.
	 */

	enum class Wake {
		watching,    // For the microphone's first sound.
		waking,      // The camera's open.
		done
	};

	Wake        wake_state       = Wake::done;
	SDL_Camera* wake_cam         = nullptr;
	Uint64      wake_until       = 0;    // When to give up (ns).
	Uint64      wake_first_frame = 0;    // When the camera first showed a picture.
	bool        wake_reopened    = false;

	void close_wake_camera() {
		if (wake_cam) {
			SDL_CloseCamera(wake_cam);
			wake_cam = nullptr;
			SDL_QuitSubSystem(SDL_INIT_CAMERA);
			std::cout << "[capture] Camera closed (the microphone " << (mic_has_sound() ? "woke" : "stayed quiet") << ")"
					  << std::endl;
		}
		wake_state = Wake::done;
	}

	// The camera of the microphone's make ("OBSBOT Meet 2 Analog Stereo"
	// goes with "OBSBOT Meet 2: OBSBOT Meet 2 St"), opened.
	bool open_wake_camera() {
		const std::string make = mic_name.substr(0, mic_name.find(' '));
		if (make.empty() || !SDL_InitSubSystem(SDL_INIT_CAMERA)) {
			return false;
		}
		int           count = 0;
		SDL_CameraID* ids   = SDL_GetCameras(&count);
		for (int i = 0; ids && i < count && !wake_cam; i++) {
			const char* name = SDL_GetCameraName(ids[i]);
			if (name && std::strncmp(name, make.c_str(), make.size()) == 0) {
				wake_cam = SDL_OpenCamera(ids[i], nullptr);
				if (wake_cam) {
					std::cout << "[capture] The microphone's quiet: waking the camera (" << name << ")" << std::endl;
				}
			}
		}
		SDL_free(ids);
		if (!wake_cam) {
			SDL_QuitSubSystem(SDL_INIT_CAMERA);
			return false;
		}
		return true;
	}

	// Once a frame while recording.
	void tick_wake(Uint64 t0) {
		const Uint64 now = SDL_GetTicksNS();
		if (wake_state == Wake::watching && now > t0 + 600 * ms_ns) {
			if (mic_has_sound() || !open_wake_camera()) {
				wake_state = Wake::done;
				return;
			}
			wake_state       = Wake::waking;
			wake_until       = now + 6000 * ms_ns;
			wake_first_frame = 0;
			wake_reopened    = false;
			notice("Waking the camera's microphone...", 2000);
		}
		if (wake_state != Wake::waking) {
			return;
		}
		// (Its pictures must be taken, or it stops sending them.)
		Uint64 stamp = 0;
		while (SDL_Surface* frame = SDL_AcquireCameraFrame(wake_cam, &stamp)) {
			SDL_ReleaseCameraFrame(wake_cam, frame);
			if (!wake_first_frame) {
				wake_first_frame = now;
			}
		}
		if (mic_has_sound() || now > wake_until) {
			close_wake_camera();
			return;
		}
		if (wake_first_frame && !wake_reopened && now > wake_first_frame + 1000 * ms_ns) {
			// Awake, but the microphone opened while it slept stays quiet.
			wake_reopened = true;
			close_microphone();
			open_microphone(t0);
		}
	}

	/*
	 *  A recording: frames go from the main thread to a writer thread,
	 *  which pipes them to ffmpeg, keeps the sound, and at the end makes
	 *  the video.
	 */

	struct Frame {
		std::vector<unsigned char> pixels;     // Empty: the last frame again.
		int                        repeats;    // Times it's shown.
	};

	struct Recording {
		// Set before the writer starts.
		std::string dir, name;    // The video's dir/name.mp4.
		int         fps = 30;
		bool        sound = true;
		bool        microphone = false;    // Recording it (on a second track).
		std::string mic_filter;            // ffmpeg filters for its track.
		Uint64      t0    = 0;    // When it started (ns).
		long long   sent  = 0;    // Frames handed over (repeats counted).
		int         width = 0, height = 0, bpp = 4;
		std::string pix_fmt;

		std::thread             writer;
		std::mutex              mutex;
		std::condition_variable wake;
		std::deque<Frame>       queue;
		bool                    stopping = false;
		std::atomic<bool>       broken{false};    // ffmpeg stopped taking frames.
		std::atomic<bool>       done{false};
		std::string             result;    // The notice when done.

		std::string part(const char* what) const {
			return dir + "/" + name + "." + what;
		}

		void write_all();
	};

	std::unique_ptr<Recording> rec;    // Being recorded or being saved.
	bool                       recording = false;

	void Recording::write_all() {
		const std::string video = part("part.mkv");
		const std::string sound_file = part("part.pcm");
		const std::string mic_file   = part("part.mic.pcm");
		const std::string log   = part("log.txt");
		std::vector<std::string> args = {ffmpeg_path, "-hide_banner", "-loglevel", "error", "-y",
										 "-f", "rawvideo", "-pix_fmt", pix_fmt, "-s", std::to_string(width) + "x" + std::to_string(height),
										 "-framerate", std::to_string(fps), "-i", "-", "-c:v", encoder.name};
		args.insert(args.end(), encoder.args.begin(), encoder.args.end());
		// (Above 30 fps at 1080p NVENC marks its stream level 4.2, in a form OpenH264 can't read: that's
		// the only H.264 decoder of a stock Fedora or RHEL, so the video wouldn't play there.  5.1 it reads.)
		if (fps > 30 && encoder.name == std::string("h264_nvenc")) {
			args.insert(args.end(), {"-level", "5.1"});
		}
		args.insert(args.end(), {"-g", std::to_string(fps * 2), "-pix_fmt", "yuv420p", video});
		Process ff;
		if (!ff.start(args, log, true)) {
			broken = true;
		}
		std::FILE*                 snd = sound ? std::fopen(sound_file.c_str(), "wb") : nullptr;
		std::FILE*                 micf = microphone ? std::fopen(mic_file.c_str(), "wb") : nullptr;
		std::vector<sint16>        samples;
		std::vector<unsigned char> last;
		long long                  frames_written = 0;
		for (;;) {
			Frame f   = {{}, 0};
			bool  end = false;
			{
				std::unique_lock<std::mutex> lock(mutex);
				wake.wait_for(lock, std::chrono::milliseconds(100), [this] {
					return stopping || !queue.empty();
				});
				if (!queue.empty()) {
					f = std::move(queue.front());
					queue.pop_front();
				} else if (stopping) {
					end = true;
				}
			}
			{
				const std::lock_guard<std::mutex> lock(pcm_mutex);
				samples.swap(pcm);
			}
			if (snd && !samples.empty()) {
				std::fwrite(samples.data(), sizeof(sint16), samples.size(), snd);
			}
			samples.clear();
			{
				const std::lock_guard<std::mutex> lock(mic_mutex);
				samples.swap(mic);
			}
			if (micf && !samples.empty()) {
				std::fwrite(samples.data(), sizeof(sint16), samples.size(), micf);
			}
			samples.clear();
			if (end) {
				break;
			}
			if (!f.pixels.empty()) {
				last = std::move(f.pixels);
			}
			for (int i = 0; i < f.repeats && !broken && !last.empty(); i++) {
				if (!ff.write(last.data(), last.size())) {
					broken = true;
				} else {
					frames_written++;
				}
			}
		}
		const int status = ff.finish();
		int       rate   = 0;
		int       channels = 0;
		{
			const std::lock_guard<std::mutex> lock(pcm_mutex);
			rate     = pcm_rate;
			channels = pcm_channels;
		}
		long sound_bytes = 0;
		if (snd) {
			sound_bytes = std::ftell(snd);
			std::fclose(snd);
		}
		long mic_bytes = 0;
		if (micf) {
			mic_bytes = std::ftell(micf);
			std::fclose(micf);
		}
		const std::string out = dir + "/" + name + ".mp4";
		if (status != 0 || frames_written == 0) {
			std::remove(sound_file.c_str());
			std::remove(mic_file.c_str());
			if (frames_written == 0) {
				std::remove(video.c_str());
			}
			result = "The video couldn't be made (see " + log + ")";
			std::cerr << "[capture] ffmpeg failed (" << status << "): " << read_file(log) << std::endl;
			done = true;
			return;
		}
		// Lay in the sound: the game's as the first track (played by
		// default), the microphone as a second; and write an MP4 that starts
		// playing at once.
		std::vector<std::string> mux    = {ffmpeg_path, "-hide_banner", "-loglevel", "error", "-y", "-i", video};
		std::vector<std::string> tracks;    // Their titles.
		std::vector<std::string> maps   = {"-map", "0:v"};
		if (sound_bytes > 0 && rate > 0) {
			mux.insert(mux.end(), {"-f", "s16le", "-ar", std::to_string(rate), "-ac", std::to_string(channels), "-i", sound_file});
			tracks.emplace_back("Game");
		}
		if (mic_bytes > 0) {
			mux.insert(mux.end(), {"-f", "s16le", "-ar", std::to_string(mic_rate), "-ac", "1", "-i", mic_file});
			tracks.emplace_back("Microphone");
		}
		if (tracks.empty()) {
			mux.insert(mux.end(), {"-c", "copy"});
		} else {
			for (size_t i = 0; i < tracks.size(); i++) {
				maps.insert(maps.end(), {"-map", std::to_string(i + 1) + ":a"});
			}
			mux.insert(mux.end(), maps.begin(), maps.end());
			mux.insert(mux.end(), {"-c:v", "copy", "-c:a", "aac", "-b:a", "192k", "-shortest"});
			for (size_t i = 0; i < tracks.size(); i++) {
				const std::string a = std::to_string(i);
				// (Padded, so each track runs to the picture's end.)
				std::string filter = "apad";
				if (tracks[i] == "Microphone" && !mic_filter.empty()) {
					filter = mic_filter + ",aresample=" + std::to_string(mic_rate) + "," + filter;
				}
				mux.insert(mux.end(), {"-filter:a:" + a, filter});
				// (Players show an MP4 track's handler name.)
				mux.insert(mux.end(), {"-metadata:s:a:" + a, "title=" + tracks[i], "-metadata:s:a:" + a, "handler_name=" + tracks[i],
									   "-disposition:a:" + a, i == 0 ? "default" : "0"});
			}
		}
		mux.insert(mux.end(), {"-movflags", "+faststart", out});
		if (run(mux, log) == 0) {
			std::remove(video.c_str());
			std::remove(sound_file.c_str());
			std::remove(mic_file.c_str());
			std::remove(log.c_str());
			const double secs = double(frames_written) / fps;
			char         len[32];
			std::snprintf(len, sizeof(len), "%d:%02d", int(secs) / 60, int(secs) % 60);
			result = "Video saved (" + std::string(len) + "): " + name + ".mp4";
			if (microphone && mic_bytes == 0) {
				result += " - but the microphone sent no sound";
				std::cerr << "[capture] The microphone was open but sent no sound" << std::endl;
			}
			std::cout << "[capture] " << out << std::endl;
		} else {
			// Keep what there is: the picture, if not the sound.
			const std::string kept = dir + "/" + name + ".mkv";
			std::rename(video.c_str(), kept.c_str());
			std::remove(sound_file.c_str());
			std::remove(mic_file.c_str());
			result = "Video saved without sound: " + name + ".mkv";
			std::cerr << "[capture] Laying in the sound failed: " << read_file(log) << std::endl;
		}
		done = true;
	}

	// For clips made by script: every frame shown is a frame of the video, whatever the clock says, and
	// none is dropped when the encoder's behind.  (The script's run then has the clock step a frame's
	// time for each frame shown, so the clip is even however long a frame takes to draw.)
	bool frame_locked() {
		static const bool locked = std::getenv("EXULT_CAPTURE_LOCKED") != nullptr;
		return locked;
	}

	void stop_recording(const char* why = nullptr) {
		if (!recording) {
			return;
		}
		recording = false;
		AudioMixer::set_tap(nullptr);
		close_wake_camera();
		close_microphone();
		{
			const std::lock_guard<std::mutex> lock(pcm_mutex);
			pcm_on = false;
		}
		if (!rec->writer.joinable()) {
			// Not a frame came in.
			rec.reset();
			notice(why ? why : "Recording stopped");
			return;
		}
		// Shown to the end: the last frame up to now.
		const auto due = frame_locked() ? rec->sent
										: static_cast<long long>((SDL_GetTicksNS() - rec->t0) * Uint64(rec->fps) / 1000000000ULL) + 1;
		{
			const std::lock_guard<std::mutex> lock(rec->mutex);
			if (due > rec->sent) {
				rec->queue.push_back({{}, int(due - rec->sent)});
				rec->sent = due;
			}
			rec->stopping = true;
		}
		rec->wake.notify_one();
		notice(why ? why : "Saving the video...", 60000);
	}

	// Pass on the frame about to be shown, if one's due.
	void capture_frame(SDL_Renderer* renderer, int border) {
		Recording&      r   = *rec;
		const auto due = frame_locked() ? r.sent + 1
										: static_cast<long long>((SDL_GetTicksNS() - r.t0) * Uint64(r.fps) / 1000000000ULL) + 1;
		if (due <= r.sent) {
			return;
		}
		SDL_Surface* surf = SDL_RenderReadPixels(renderer, nullptr);
		if (!surf) {
			stop_recording("Recording stopped: the screen couldn't be read");
			return;
		}
		// Bytes in the order ffmpeg names them.
		const char* fmt = nullptr;
		int         bpp = 4;
		switch (surf->format) {
		case SDL_PIXELFORMAT_RGBA32:
			fmt = "rgba";
			break;
		case SDL_PIXELFORMAT_BGRA32:
			fmt = "bgra";
			break;
		case SDL_PIXELFORMAT_RGBX32:
			fmt = "rgb0";
			break;
		case SDL_PIXELFORMAT_BGRX32:
			fmt = "bgr0";
			break;
		case SDL_PIXELFORMAT_RGB24:
			fmt = "rgb24";
			bpp = 3;
			break;
		case SDL_PIXELFORMAT_BGR24:
			fmt = "bgr24";
			bpp = 3;
			break;
		default: {
			SDL_Surface* conv = SDL_ConvertSurface(surf, SDL_PIXELFORMAT_RGBA32);
			SDL_DestroySurface(surf);
			surf = conv;
			fmt  = "rgba";
			if (!surf) {
				stop_recording("Recording stopped: the screen couldn't be read");
				return;
			}
		}
		}
		// As a screenshot has it, less the edge; even, as H.264 wants.
		border         = std::max(0, std::min(border, std::min(surf->w, surf->h) / 4));
		const int w    = (surf->w - 2 * border) & ~1;
		const int h    = (surf->h - 2 * border) & ~1;
		const bool first = r.width == 0;
		if (first) {
			r.width   = w;
			r.height  = h;
			r.bpp     = bpp;
			r.pix_fmt = fmt;
		} else if (w != r.width || h != r.height || fmt != r.pix_fmt) {
			SDL_DestroySurface(surf);
			stop_recording("Recording stopped: the window changed size");
			return;
		}
		Frame f = {std::vector<unsigned char>(size_t(w) * h * bpp), int(due - r.sent)};
		if (w > 0 && h > 0 && SDL_LockSurface(surf)) {
			const auto* src = static_cast<const unsigned char*>(surf->pixels) + border * surf->pitch + border * bpp;
			for (int y = 0; y < h; y++) {
				std::memcpy(f.pixels.data() + size_t(y) * w * bpp, src + size_t(y) * surf->pitch, size_t(w) * bpp);
			}
			SDL_UnlockSurface(surf);
		}
		SDL_DestroySurface(surf);
		r.sent = due;
		if (first) {
			r.queue.push_back(std::move(f));
			r.writer = std::thread([&r] {
				r.write_all();
			});
			return;
		}
		while (frame_locked()) {
			{
				const std::lock_guard<std::mutex> lock(r.mutex);
				if (r.queue.size() < 6) {
					break;
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		{
			const std::lock_guard<std::mutex> lock(r.mutex);
			// Behind: this frame's time goes to the last one sent.
			if (r.queue.size() >= 6) {
				r.queue.back().repeats += f.repeats;
			} else {
				r.queue.push_back(std::move(f));
			}
		}
		r.wake.notify_one();
	}

	/*
	 *  Drawing the notices (with SDL's little built-in font, scaled up).
	 */

	void draw_text(SDL_Renderer* renderer, float x, float y, const std::string& text, Uint8 alpha) {
		SDL_SetRenderDrawColor(renderer, 0, 0, 0, Uint8(alpha * 3 / 4));
		SDL_RenderDebugText(renderer, x + 1, y + 1, text.c_str());
		SDL_SetRenderDrawColor(renderer, 255, 248, 232, alpha);
		SDL_RenderDebugText(renderer, x, y, text.c_str());
	}

	void draw_overlay(SDL_Renderer* renderer) {
		const Uint64 now   = SDL_GetTicksNS();
		const bool   flash = flash_start && now < flash_start + flash_time;
		const bool   note  = now < notice_until;
		overlay_shown      = recording || flash || note;
		if (!overlay_shown) {
			return;
		}
		int                             ow = 0;
		int                             oh = 0;
		SDL_RendererLogicalPresentation mode;
		SDL_GetRenderLogicalPresentation(renderer, &ow, &oh, &mode);
		if (ow <= 0 || oh <= 0) {
			SDL_GetCurrentRenderOutputSize(renderer, &ow, &oh);
		}
		Uint8 cr, cg, cb, ca;
		SDL_GetRenderDrawColor(renderer, &cr, &cg, &cb, &ca);
		SDL_BlendMode blend;
		SDL_GetRenderDrawBlendMode(renderer, &blend);
		float sx, sy;
		SDL_GetRenderScale(renderer, &sx, &sy);
		SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);

		if (flash) {
			const float t = float(now - flash_start) / float(flash_time);
			SDL_SetRenderDrawColor(renderer, 255, 255, 255, Uint8(110 * (1 - t) * (1 - t)));
			SDL_RenderFillRect(renderer, nullptr);
		}
		// The text's scale: 8 pixel letters, about 1/45 of the height.
		const float s = std::max(1.0f, std::floor(oh / 360.0f));
		SDL_SetRenderScale(renderer, sx * s, sy * s);
		const float w = ow / s;
		if (recording && rec) {
			// A red light (blinking) and the time, top left (the clock is top right).
			const Uint64 secs = (now - rec->t0) / 1000000000ULL;
			char         len[32];
			std::snprintf(len, sizeof(len), "REC %d:%02d%s", int(secs / 60), int(secs % 60), mic_stream ? "  MIC" : "");
			const float tx = 22;
			const float ty = 8;
			SDL_SetRenderDrawColor(renderer, 0, 0, 0, 110);
			const SDL_FRect back = {tx - 16, ty - 4, 8.0f * std::strlen(len) + 22, 16};
			SDL_RenderFillRect(renderer, &back);
			if ((now / 500000000ULL) % 2 == 0) {
				SDL_SetRenderDrawColor(renderer, 230, 40, 30, 255);
				for (int dy = -3; dy <= 3; dy++) {
					const float half = std::sqrt(12.25f - dy * dy);
					SDL_RenderLine(renderer, tx - 8 - half, ty + 4 + dy, tx - 8 + half, ty + 4 + dy);
				}
			}
			draw_text(renderer, tx, ty, len, 255);
		}
		if (note) {
			// Fading out over its last half second, centred at the top (the portraits are at the bottom).
			const Uint64 left  = notice_until - now;
			const Uint8  alpha = left > 500 * ms_ns ? 255 : Uint8(255 * left / (500 * ms_ns));
			const float  tw    = 8.0f * notice_text.size();
			const float  tx    = std::max(4.0f, (w - tw) / 2);
			const float  ty    = recording ? 30.0f : 10.0f;    // (Under the REC light.)
			SDL_SetRenderDrawColor(renderer, 0, 0, 0, Uint8(alpha * 2 / 5));
			const SDL_FRect back = {tx - 6, ty - 5, tw + 12, 18};
			SDL_RenderFillRect(renderer, &back);
			draw_text(renderer, tx, ty, notice_text, alpha);
		}
		SDL_SetRenderScale(renderer, sx, sy);
		SDL_SetRenderDrawBlendMode(renderer, blend);
		SDL_SetRenderDrawColor(renderer, cr, cg, cb, ca);
	}

	void on_present(SDL_Renderer* renderer, int border) {
		if (recording && rec) {
			capture_frame(renderer, border);
		}
		draw_overlay(renderer);
	}

	void install_hook() {
		Image_window::present_hook = on_present;
	}
}    // namespace

namespace Screen_capture {
	void screenshot(bool silent) {
		Game_window* gwin = Game_window::get_instance();
		if (!gwin || !gwin->get_win()) {
			return;
		}
		install_hook();
		const std::string dir  = capture_folder("config/capture/pictures", SDL_FOLDER_PICTURES);
		const std::string name = new_name(dir, ".png");
		const std::string path = dir + "/" + name + ".png";
		// Without the mouse pointer, and without our notices (they're drawn
		// only when a frame's presented).
		Mouse* mouse = Mouse::mouse();
		if (mouse) {
			mouse->hide();
		}
		gwin->paint();
		SDL_IOStream* dst = SDL_IOFromFile(path.c_str(), "wb");
		const bool    ok  = dst && gwin->get_win()->screenshot(dst, false);
		if (mouse) {
			mouse->show();
		}
		gwin->set_painted();
		if (!ok) {
			std::remove(path.c_str());
			if (!silent) {
				notice("The screenshot couldn't be saved");
			}
			return;
		}
		std::cout << "[capture] " << path << std::endl;
		if (!silent) {
			flash_start = SDL_GetTicksNS();
			notice("Screenshot saved: " + name + ".png");
		}
	}

	void toggle_recording() {
		install_hook();
		if (recording) {
			stop_recording();
			return;
		}
		if (rec) {
			notice("Still saving the last video...");
			return;
		}
		if (!find_ffmpeg()) {
			notice("Recording needs ffmpeg: put it next to the game or on the PATH", 6000);
			return;
		}
		rec       = std::make_unique<Recording>();
		rec->dir  = capture_folder("config/capture/videos", SDL_FOLDER_VIDEOS);
		rec->name = new_name(rec->dir, ".mp4");
		int fps   = 30;
		if (config) {
			config->value("config/capture/fps", fps, 30);
		}
		rec->fps         = std::clamp(fps, 10, 60);
		rec->sound       = config_string("config/capture/sound", "yes") != "no";
		rec->t0          = SDL_GetTicksNS();
		recording        = true;
		notice_until     = 0;
		if (rec->sound) {
			{
				const std::lock_guard<std::mutex> lock(pcm_mutex);
				pcm.clear();
				pcm_rate     = 0;
				pcm_channels = 0;
				pcm_on       = true;
			}
			AudioMixer::set_tap(audio_tap);
		}
		if (config_string("config/capture/microphone", "yes") != "no") {
			rec->microphone = open_microphone(rec->t0);
			rec->mic_filter = microphone_filter();
			wake_state      = rec->microphone && config_string("config/capture/wake_camera", "yes") != "no" ? Wake::watching
																									   : Wake::done;
			if (!rec->microphone) {
				notice("No microphone found: recording without it");
			}
		}
		std::cout << "[capture] Recording " << rec->dir << "/" << rec->name << ".mp4 at " << rec->fps << " fps" << std::endl;
		if (Game_window* gwin = Game_window::get_instance()) {
			gwin->set_painted();
		}
	}

	bool is_recording() {
		return recording;
	}

	void update() {
		if (recording && rec && mic_stream) {
			tick_wake(rec->t0);
		}
		if (rec && rec->broken && recording) {
			stop_recording("Recording stopped: ffmpeg quit");
		}
		if (rec && !recording && rec->done) {
			rec->writer.join();
			notice(rec->result, 5000);
			rec.reset();
		}
		// Keep the notices and the REC light moving (and take them off).
		const Uint64 now    = SDL_GetTicksNS();
		const bool   wanted = recording || now < notice_until || (flash_start && now < flash_start + flash_time);
		if (wanted || overlay_shown) {
			if (Game_window* gwin = Game_window::get_instance()) {
				gwin->set_painted();
			}
		}
	}

	void shutdown() {
		if (recording) {
			stop_recording();
		}
		if (rec) {
			std::cout << "[capture] Saving the video..." << std::endl;
			if (rec->writer.joinable()) {
				rec->writer.join();
			}
			std::cout << "[capture] " << rec->result << std::endl;
			rec.reset();
		}
		Image_window::present_hook = nullptr;
		AudioMixer::set_tap(nullptr);
	}
}    // namespace Screen_capture
