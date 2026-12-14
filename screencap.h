/*
 *  screencap.h - Screenshots and screen recordings from inside the game.
 *
 *  Copyright (C) 2026 Britannia Relit. Distributed under the GNU GPL, version 2
 *  or later, like Exult.
 *
 *  A key (F12) saves the screen as it's shown, lighting and all, as a PNG;
 *  another (Shift-F12) starts and stops a video of it, with the game's
 *  sound and, on a second sound track, the microphone (the REC light
 *  says MIC while it's on).  Shots go to the user's pictures folder and
 *  videos to their videos folder, each in a "Britannia Relit" folder,
 *  named by the date and time.  The mouse pointer is left out of shots but kept in videos.
 *
 *  Frames are read off the renderer just before they're presented
 *  (Image_window::present_hook), so the recorder's own marks (the REC
 *  light, its notices) are drawn after and never end up in a shot or a
 *  video.  The sound is taken from the mixer (AudioMixer::set_tap).  The
 *  video is made at a steady frame rate from the wall clock: a frame shown
 *  longer is repeated, so picture and sound stay together however fast
 *  the game draws.
 *
 *  Videos are encoded by ffmpeg, run as a separate program: the frames are
 *  piped to it while recording (H.264, by the best encoder it has that
 *  works here), and when the recording stops the sound is laid in and the
 *  result written as an MP4.  ffmpeg is looked for next to the game, then
 *  on the PATH.
 *
 *  Settings (exult.cfg):
 *    config/capture/pictures   folder for screenshots
 *    config/capture/videos     folder for videos
 *    config/capture/fps        video frame rate (default 30; 10 to 60)
 *    config/capture/ffmpeg     the ffmpeg program to use
 *    config/capture/encoder    an ffmpeg video encoder to use instead of
 *                              the one picked (e.g. libx264, h264_nvenc)
 *    config/capture/sound      record the sound (yes/no, default yes)
 *    config/capture/microphone record the microphone too, as a second
 *                              sound track (yes/no, default yes)
 *    config/capture/microphone_level  its loudness: auto (default:
 *                              speech brought up to a steady level and
 *                              made a little clearer), a gain in dB, or
 *                              0 (as is)
 *    config/capture/wake_camera  if the microphone's quiet when a video
 *                              starts, open the camera of its make for a
 *                              moment to wake it (webcams that sleep;
 *                              yes/no, default yes)
 */
#ifndef SCREENCAP_H
#define SCREENCAP_H

namespace Screen_capture {
	// Save a screenshot now.  silent: no notice on the screen.
	void screenshot(bool silent = false);

	// Start or stop recording a video.
	void toggle_recording();

	bool is_recording();

	// Once a frame from the main loop: notices, and a finished video.
	void update();

	// When the game ends: a video being recorded is finished and saved
	// (waits for it).
	void shutdown();
}    // namespace Screen_capture

#endif
