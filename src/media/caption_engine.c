#include "media/caption_engine.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "core/log.h"
#include "media/call_dsp.h"

#define CAPTION_FRAME_SAMPLES     (CALL_AUDIO_FRAME_SAMPLES / CALL_DSP_DECIM)
#define CAPTION_FRAMES_PER_SECOND (1000u / CALL_AUDIO_FRAME_MS)
#define CAPTION_CLIP_FRAMES       (6u * CAPTION_FRAMES_PER_SECOND)
#define CAPTION_PADDED_FRAMES     (CAPTION_FRAMES_PER_SECOND + CAPTION_FRAMES_PER_SECOND / 4u)
#define CAPTION_PAUSE_FRAMES      (CAPTION_FRAMES_PER_SECOND / 2u)
#define CAPTION_MIN_VOICED_FRAMES (CAPTION_FRAMES_PER_SECOND / 4u)
#define CAPTION_VOICE_LEVEL       0.08f

_Static_assert(CALL_AUDIO_RATE / CALL_DSP_DECIM == CAPTIONS_SAMPLE_RATE, "captions are cut from decimated call audio");
_Static_assert(CAPTION_CLIP_FRAMES * CAPTION_FRAME_SAMPLES <= CAPTIONS_MAX_PCM_SAMPLES, "a clip must fit one run");

typedef struct {
    uint64_t speaker_id;
    int16_t *pcm;
    uint32_t frames;
    uint32_t voiced_frames;
    uint32_t quiet_frames;
} CaptionClip;

struct CaptionEngine {
    pthread_mutex_t lock;
    pthread_cond_t has_work;
    pthread_t thread;
    atomic_bool should_stop;
    char whisper_bin[CAPTIONS_PATH_BYTES];
    char model_path[CAPTIONS_PATH_BYTES];
    CaptionClip speaking[CAPTION_MAX_SPEAKERS];
    CaptionClip clips[CAPTION_MAX_CLIPS];
    uint32_t clip_count;
    CaptionResult results[CAPTION_MAX_RESULTS];
    uint32_t result_count;
    bool has_failed;
};

static void clip_free(CaptionClip *clip) {
    free(clip->pcm);
    memset(clip, 0, sizeof(*clip));
}

static CaptionClip *caption_find_speaking(CaptionEngine *e, uint64_t speaker_id) {
    for (uint32_t i = 0; i < CAPTION_MAX_SPEAKERS; i++) {
        if (e->speaking[i].pcm != NULL && e->speaking[i].speaker_id == speaker_id) {
            return &e->speaking[i];
        }
    }
    return NULL;
}

static CaptionClip *caption_start_speaking(CaptionEngine *e, uint64_t speaker_id) {
    for (uint32_t i = 0; i < CAPTION_MAX_SPEAKERS; i++) {
        CaptionClip *clip = &e->speaking[i];
        if (clip->pcm == NULL) {
            clip->pcm = calloc((size_t)CAPTION_CLIP_FRAMES * CAPTION_FRAME_SAMPLES, sizeof(int16_t));
            clip->speaker_id = speaker_id;
            return (clip->pcm != NULL) ? clip : NULL;
        }
    }
    return NULL;
}

static void caption_queue_clip(CaptionEngine *e, CaptionClip *clip) {
    if (clip->voiced_frames < CAPTION_MIN_VOICED_FRAMES) {
        clip_free(clip);
        return;
    }
    if (e->clip_count == CAPTION_MAX_CLIPS) {
        clip_free(&e->clips[0]);
        memmove(&e->clips[0], &e->clips[1], sizeof(CaptionClip) * (CAPTION_MAX_CLIPS - 1u));
        e->clip_count--;
    }
    e->clips[e->clip_count++] = *clip;
    memset(clip, 0, sizeof(*clip));
    pthread_cond_signal(&e->has_work);
}

static void clip_append(CaptionClip *clip, const int16_t *frame, bool is_voiced) {
    int16_t *out = &clip->pcm[(size_t)clip->frames * CAPTION_FRAME_SAMPLES];
    for (uint32_t i = 0; frame != NULL && i < CAPTION_FRAME_SAMPLES; i++) {
        const int16_t *in = &frame[i * CALL_DSP_DECIM];
        out[i] = (int16_t)(((int32_t)in[0] + in[1] + in[2]) / (int32_t)CALL_DSP_DECIM);
    }
    clip->frames++;
    clip->voiced_frames += is_voiced ? 1u : 0u;
    clip->quiet_frames = is_voiced ? 0u : clip->quiet_frames + 1u;
}

void caption_engine_push(CaptionEngine *e, uint64_t speaker_id, const int16_t *frame) {
    if (e == NULL) {
        return;
    }
    bool is_voiced = call_dsp_frame_level(frame) >= CAPTION_VOICE_LEVEL;
    pthread_mutex_lock(&e->lock);
    CaptionClip *clip = caption_find_speaking(e, speaker_id);
    if (clip == NULL && is_voiced) {
        clip = caption_start_speaking(e, speaker_id);
    }
    if (clip != NULL) {
        clip_append(clip, frame, is_voiced);
        if (clip->quiet_frames >= CAPTION_PAUSE_FRAMES || clip->frames >= CAPTION_CLIP_FRAMES) {
            caption_queue_clip(e, clip);
        }
    }
    pthread_mutex_unlock(&e->lock);
}

void caption_engine_end_speaker(CaptionEngine *e, uint64_t speaker_id) {
    if (e == NULL) {
        return;
    }
    pthread_mutex_lock(&e->lock);
    CaptionClip *clip = caption_find_speaking(e, speaker_id);
    if (clip != NULL) {
        caption_queue_clip(e, clip);
    }
    pthread_mutex_unlock(&e->lock);
}

static bool caption_next_clip(CaptionEngine *e, CaptionClip *out) {
    pthread_mutex_lock(&e->lock);
    while (e->clip_count == 0 && !atomic_load(&e->should_stop)) {
        pthread_cond_wait(&e->has_work, &e->lock);
    }
    bool has_clip = !atomic_load(&e->should_stop);
    if (has_clip) {
        *out = e->clips[0];
        e->clip_count--;
        memmove(&e->clips[0], &e->clips[1], sizeof(CaptionClip) * e->clip_count);
        memset(&e->clips[e->clip_count], 0, sizeof(CaptionClip));
    }
    pthread_mutex_unlock(&e->lock);
    return has_clip;
}

static void caption_publish(CaptionEngine *e, const CaptionResult *result, ErrCode err) {
    pthread_mutex_lock(&e->lock);
    bool is_new_failure = err != ERR_OK && !e->has_failed;
    e->has_failed = err != ERR_OK;
    if (err == ERR_OK && result->text[0] != '\0') {
        if (e->result_count == CAPTION_MAX_RESULTS) {
            memmove(&e->results[0], &e->results[1], sizeof(CaptionResult) * (CAPTION_MAX_RESULTS - 1u));
            e->result_count--;
        }
        e->results[e->result_count++] = *result;
    }
    pthread_mutex_unlock(&e->lock);
    if (is_new_failure) {
        LOG_WARN("live captions: %s failed: %s", CAPTIONS_PROGRAM, err_str(err));
    }
}

static void *caption_thread_main(void *arg) {
    CaptionEngine *e = arg;
    CaptionTranscriber transcriber = {
        .whisper_bin = e->whisper_bin, .model_path = e->model_path, .should_cancel = &e->should_stop};
    CaptionClip clip = {0};
    while (caption_next_clip(e, &clip)) {
        CaptionResult result = {.speaker_id = clip.speaker_id};
        uint32_t frames = (clip.frames < CAPTION_PADDED_FRAMES) ? CAPTION_PADDED_FRAMES : clip.frames;
        ErrCode err = captions_transcribe_pcm_s16(&transcriber, clip.pcm, (size_t)frames * CAPTION_FRAME_SAMPLES,
                                                  result.text, sizeof(result.text));
        clip_free(&clip);
        if (!atomic_load(&e->should_stop)) {
            caption_publish(e, &result, err);
        }
    }
    return NULL;
}

ErrCode caption_engine_create(const char *whisper_bin, const char *model_path, CaptionEngine **out_engine) {
    if (whisper_bin == NULL || model_path == NULL || out_engine == NULL ||
        strlen(whisper_bin) >= CAPTIONS_PATH_BYTES || strlen(model_path) >= CAPTIONS_PATH_BYTES) {
        return ERR_INVALID_ARG;
    }
    *out_engine = NULL;
    CaptionEngine *e = calloc(1, sizeof(*e));
    if (e == NULL) {
        return ERR_OUT_OF_MEMORY;
    }
    snprintf(e->whisper_bin, sizeof(e->whisper_bin), "%s", whisper_bin);
    snprintf(e->model_path, sizeof(e->model_path), "%s", model_path);
    atomic_init(&e->should_stop, false);
    if (pthread_mutex_init(&e->lock, NULL) != 0) {
        free(e);
        return ERR_THREAD;
    }
    if (pthread_cond_init(&e->has_work, NULL) != 0) {
        pthread_mutex_destroy(&e->lock);
        free(e);
        return ERR_THREAD;
    }
    if (pthread_create(&e->thread, NULL, caption_thread_main, e) != 0) {
        pthread_cond_destroy(&e->has_work);
        pthread_mutex_destroy(&e->lock);
        free(e);
        return ERR_THREAD;
    }
    *out_engine = e;
    return ERR_OK;
}

void caption_engine_destroy(CaptionEngine **engine) {
    if (engine == NULL || *engine == NULL) {
        return;
    }
    CaptionEngine *e = *engine;
    pthread_mutex_lock(&e->lock);
    atomic_store(&e->should_stop, true);
    pthread_cond_signal(&e->has_work);
    pthread_mutex_unlock(&e->lock);
    pthread_join(e->thread, NULL);
    for (uint32_t i = 0; i < CAPTION_MAX_SPEAKERS; i++) {
        clip_free(&e->speaking[i]);
    }
    for (uint32_t i = 0; i < CAPTION_MAX_CLIPS; i++) {
        clip_free(&e->clips[i]);
    }
    pthread_cond_destroy(&e->has_work);
    pthread_mutex_destroy(&e->lock);
    free(e);
    *engine = NULL;
}

bool caption_engine_take(CaptionEngine *e, CaptionResult *out) {
    if (e == NULL || out == NULL) {
        return false;
    }
    pthread_mutex_lock(&e->lock);
    bool has_result = e->result_count > 0;
    if (has_result) {
        *out = e->results[0];
        e->result_count--;
        memmove(&e->results[0], &e->results[1], sizeof(CaptionResult) * e->result_count);
    }
    pthread_mutex_unlock(&e->lock);
    return has_result;
}

bool caption_engine_has_failed(CaptionEngine *e) {
    if (e == NULL) {
        return false;
    }
    pthread_mutex_lock(&e->lock);
    bool has_failed = e->has_failed;
    pthread_mutex_unlock(&e->lock);
    return has_failed;
}
