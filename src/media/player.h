#ifndef CLACK_MEDIA_PLAYER_H
#define CLACK_MEDIA_PLAYER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "core/err.h"

typedef struct MediaPlayer MediaPlayer;

typedef enum {
    MEDIA_PLAYER_LOADING,
    MEDIA_PLAYER_PLAYING,
    MEDIA_PLAYER_ENDED,
    MEDIA_PLAYER_FAILED,
} MediaPlayerState;

typedef struct {
    const uint8_t *planes[3];
    int pitches[3];
    uint32_t width;
    uint32_t height;
} MediaVideoFrame;

typedef struct {
    MediaPlayerState state;
    ErrCode error;
    bool has_video;
    bool is_paused;
    uint32_t width;
    uint32_t height;
    uint32_t position_ms;
    uint32_t duration_ms;
    bool has_new_frame;
    MediaVideoFrame frame;
} MediaPlayerStatus;

#define MEDIA_PLAYER_MAX_SIDE 1280u

ErrCode media_player_open(uint8_t **bytes, size_t len, uint32_t max_side, bool start_paused,
                          MediaPlayer **out_player);
void media_player_close(MediaPlayer **player);

void media_player_set_paused(MediaPlayer *player, bool is_paused);
void media_player_toggle_pause(MediaPlayer *player);
void media_player_seek(MediaPlayer *player, uint32_t position_ms);

MediaPlayerStatus media_player_update(MediaPlayer *player);

#endif
