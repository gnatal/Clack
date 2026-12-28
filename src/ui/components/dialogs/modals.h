#ifndef CLACK_UI_COMPONENTS_MODALS_H
#define CLACK_UI_COMPONENTS_MODALS_H

#include "core/arena.h"
#include "ui/app/app.h"

#define MODAL_BACKDROP_ID "ModalBackdrop"
#define MODAL_PANEL_ID    "ModalPanel"
#define MODAL_SUBMIT_ID   "ModalSubmit"
#define MODAL_CANCEL_ID   "ModalCancel"
#define MODAL_CLOSE_ID    "ModalClose"
#define MODAL_SIGN_OUT_ID "ModalSignOut"
#define MODAL_AVATAR_PICK_ID   "ModalAvatarPick"
#define MODAL_AVATAR_REMOVE_ID "ModalAvatarRemove"
#define MODAL_AVATAR_CROP_ID   "ModalAvatarCrop"
#define MODAL_AVATAR_ZOOM_ID   "ModalAvatarZoom"
#define MODAL_AVATAR_ZOOM_STEP_ID "ModalAvatarZoomStep"
#define MODAL_CALL_MIC_ID      "ModalCallMic"
#define MODAL_CALL_SPEAKER_ID  "ModalCallSpeaker"
#define MODAL_CALL_CAMERA_ID   "ModalCallCamera"
#define MODAL_CALL_RELAY_ID    "ModalCallRelay"
#define MODAL_SEARCH_HIT_ID        "ModalSearchHit"
#define MODAL_MEMBER_REMOVE_ID     "ModalMemberRemove"
#define MODAL_LEAVE_ID             "ModalLeaveChannel"
#define MODAL_REMIND_PRESET_ID     "ModalRemindPreset"
#define MODAL_FORWARD_TARGET_ID    "ModalForwardTarget"
#define MODAL_SNIPPET_LANG_PREV_ID "ModalSnippetLangPrev"
#define MODAL_SNIPPET_LANG_NEXT_ID "ModalSnippetLangNext"

void modals_layout(const AppState *state, Arena *frame);

#endif
