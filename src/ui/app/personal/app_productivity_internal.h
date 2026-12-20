#ifndef CLACK_UI_APP_PRODUCTIVITY_INTERNAL_H
#define CLACK_UI_APP_PRODUCTIVITY_INTERNAL_H

#include "ui/app/app_internal.h"

#define APP_FORWARD_STAGE_TOKEN 0xFFFFFFFFu

int64_t app_prod_b_wall_ms(void);
void app_prod_b_copy_cstr(char *dst, size_t cap, StrSlice src);
void app_prod_b_copy_single_line(char *dst, size_t cap, StrSlice src);
const ChatMessage *app_prod_b_row(const AppState *state, uint32_t row);
void app_prod_b_invalidate_msg_height(AppState *state, uint64_t message_id);
ErrCode app_prod_b_send_text_direct(AppState *state, const DirChannel *channel, StrSlice text);
void app_prod_b_send_prepared_e2ee(AppState *state, const DirChannel *ch, StrSlice caption,
                                   const Attachment *att, uint8_t **bytes_ptr);

void app_prod_b_persist_bookmark(AppState *state, const BookmarkItem *item);
void app_prod_b_persist_reminder(AppState *state, const ReminderItem *item);
void app_prod_b_push_personal_sync(AppState *state);
void app_prod_b_on_bookmark_sync(AppState *state, const NetEvent *evt);

void app_prod_b_on_scheduled_item(AppState *state, const NetEvent *evt);

void app_prod_b_forward_on_prepared(AppState *state, const DirChannel *channel, MediaResult *result);
bool app_prod_b_forward_on_read(AppState *state, const MediaResult *result);
bool app_prod_b_snippet_on_read(AppState *state, const MediaResult *result);

void app_prod_b_snippets_release(AppProdB *b);
void app_prod_b_translations_release(AppProdB *b);

#endif
