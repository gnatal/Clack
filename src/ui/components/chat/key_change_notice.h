#ifndef CLACK_UI_COMPONENTS_KEY_CHANGE_NOTICE_H
#define CLACK_UI_COMPONENTS_KEY_CHANGE_NOTICE_H

#include "ui/app/app.h"

#define KEY_NOTICE_DISMISS_ID   "KeyNoticeDismiss"
#define KEY_NOTICE_TRUST_KEY_ID "KeyNoticeTrustKey"

typedef enum {
    KEY_NOTICE_IN_COMPOSER,
    KEY_NOTICE_IN_THREAD,
    KEY_NOTICE_IN_LIST,
} KeyNoticePlace;

void key_change_notice_layout(const AppState *state, const DirChannel *channel, KeyNoticePlace place,
                              Arena *frame);

#endif
