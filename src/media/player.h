#ifndef CLACK_MEDIA_PLAYER_H
#define CLACK_MEDIA_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

// Streaming playback of one audio or video attachment.
//
// A decoder thread demuxes and decodes the (in-memory, untrusted) file with
// the hardened FFmpeg source, pushes PCM into an SDL3 audio stream and fills
// a small pool of YUV420P picture slots. The UI thread calls
// media_player_update once per frame: it picks the picture due at the
// current playback time and hands it over for a streaming YUV texture.
//
// Clock: audio is the master (samples actually consumed by the device);
// without audio, or once the audio has run out, a wall clock takes over.
// Backpressure: the demuxer reads compressed packets into one queue per
// stream (containers interleave audio and video in chunks, often a second
// apart). Audio is decoded while less than ~0.5 s is queued for the device;
// video only while a picture slot is free, so a decoded picture is never
// discarded to make room. If the video queue fills up while audio is about
// to starve, video packets are decoded and dropped so sound keeps going.
//
// Requires SDL_INIT_AUDIO for sound (without a device it plays silently).

typedef struct MediaPlayer MediaPlayer;

typedef enum {
    MEDIA_PLAYER_LOADING,  // Decoder thread is opening the file.
    MEDIA_PLAYER_PLAYING,  // Ready (also while paused).
    MEDIA_PLAYER_ENDED,
    MEDIA_PLAYER_FAILED,
} MediaPlayerState;

// One decoded picture, YUV420P (I420). Valid until the next
// media_player_update or media_player_close.
typedef struct {
    const uint8_t *planes[3];
    int pitches[3];
    uint32_t width;
    uint32_t height;
} MediaVideoFrame;

typedef struct {
    MediaPlayerState state;
    ErrCode error;          // When FAILED.
    bool has_video;
    bool is_paused;
    uint32_t width;         // Output picture size, when has_video.
    uint32_t height;
    uint32_t position_ms;
    uint32_t duration_ms;   // 0 when unknown.
    bool has_new_frame;     // `frame` changed since the previous update.
    MediaVideoFrame frame;
} MediaPlayerStatus;

// Largest output picture side (larger videos are scaled down).
#define MEDIA_PLAYER_MAX_SIDE 1280u

// Takes ownership of *bytes (len bytes, from bigbuf_alloc) and sets it to NULL on success.
// Pictures are scaled to fit max_side (pass the on-screen size: decoding
// bigger only costs memory); 0 or anything above MEDIA_PLAYER_MAX_SIDE
// means MEDIA_PLAYER_MAX_SIDE. Playback starts immediately unless start_paused.
ErrCode media_player_open(uint8_t **bytes, size_t len, uint32_t max_side, bool start_paused,
                          MediaPlayer **out_player);
void media_player_close(MediaPlayer **player);

void media_player_set_paused(MediaPlayer *player, bool is_paused);
// Restarts from the beginning when the player has ended.
void media_player_toggle_pause(MediaPlayer *player);
void media_player_seek(MediaPlayer *player, uint32_t position_ms);

// UI thread, once per frame.
MediaPlayerStatus media_player_update(MediaPlayer *player);

#endif
