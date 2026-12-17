#ifndef CLACK_MEDIA_FF_LAZY_H
#define CLACK_MEDIA_FF_LAZY_H

// Part 22: FFmpeg loaded on first use (desktop client only).
//
// The client does not link libavcodec & co. at build time. ff_lazy.c
// defines every FFmpeg function Clack calls; the first call loads the
// libraries with plat_dl_open (from the app bundle, the folder next to the
// executable, the OS search path, then the build-time FFmpeg directory) and
// resolves all symbols at once. Before that nothing of FFmpeg is mapped, so
// a cold start that shows no media never pays for it.
//
// When the libraries cannot be loaded every wrapper fails the way FFmpeg
// itself reports failure (NULL or AVERROR(ENOSYS)), and the media code
// already turns those into ErrCodes: attachments then show as plain files.

#include <stdbool.h>

// True once FFmpeg is loaded (false before the first media call or when
// loading failed). For tests and the --bench-startup report.
bool ff_lazy_is_loaded(void);
// Loads FFmpeg now if it is not loaded yet. True when it is available.
bool ff_lazy_load(void);

#endif
