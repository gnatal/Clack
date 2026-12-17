#ifndef CLACK_UI_APP_H
#define CLACK_UI_APP_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>

#include "core/attachment.h"
#include "core/calendar.h"
#include "core/compat.h"
#include "core/emoji_data.h"
#include "core/err.h"
#include "core/profile.h"
#include "core/qr.h"
#include "crypto/auth.h"
#include "crypto/device_link.h"
#include "crypto/e2ee.h"
#include "crypto/media_crypto.h"
#include "crypto/page_cipher.h"
#include "crypto/sender_keys.h"
#include "media/call_engine.h"
#include "media/call_recorder.h"
#include "media/captions.h"
#include "media/player.h"
#include "media/screen_annotate.h"
#include "media/screen_capture.h"
#include "media/worker.h"
#include "net/jitter.h"
#include "net/transport.h"
#include "net/translate.h"
#include "net/unfurl.h"
#include "ui/account_file.h"
#include "ui/app_admin.h"
#include "ui/app_channels.h"
#include "ui/app_polish.h"
#include "ui/avatar_table.h"
#include "ui/bookmarks.h"
#include "ui/directory.h"
#include "ui/emoji_search.h"
#include "ui/emote_table.h"
#include "ui/hit.h"
#include "ui/input_edit.h"
#include "ui/media_table.h"
#include "ui/mentions.h"
#include "ui/message_window.h"
#include "ui/notify_rules.h"
#include "ui/permalink.h"
#include "ui/pins.h"
#include "ui/popout.h"
#include "ui/prefs.h"
#include "ui/quick_switcher.h"
#include "ui/receipts.h"
#include "ui/reminders.h"
#include "ui/typing.h"
#include "ui/selection.h"
#include "ui/snippet.h"
#include "ui/theme.h"

// AppState is owned by the main thread. Other threads never touch it: the
// network and storage threads only exchange messages through queues, which
// app_drain_events() folds into this state once per loop iteration.
//
// app.c / app_input.c are the wiring layer (CLAUDE.md §2): the only UI files
// allowed to talk to the transport and the store. Components only read
// AppState.

#define APP_MAX_PATH_BYTES   1024u
#define APP_MAX_NOTICE_BYTES 256u
// Messages per database page while scrolling, and how close (in rows) to an
// edge of the loaded window the user gets before the next page is requested.
#define APP_PAGE_SIZE        200u
#define APP_PAGE_TRIGGER     40u
// Bounds the work done per frame when a burst of events arrives; the rest is
// handled on the next iteration without waiting for input.
#define APP_MAX_EVENTS_PER_DRAIN 2048u

typedef struct Store Store;

// Largest side of a feed thumbnail texture, in pixels (2x a 400-point box
// on HiDPI, rounded up). Bounds texture memory per image to 4 MiB.
// Pictures and videos show in a chat box at most this many points wide or
// tall (chat_feed.c's ATT_MAX_W). They are decoded at that size times the
// display density, never larger: extra pixels would only cost memory.
#define APP_MEDIA_BOX_MAX_POINTS 400u
#define APP_MAX_UPLOADS             16u
#define APP_MAX_STAGED_ATTACHMENTS  ATTACH_MAX_PER_MESSAGE
#define APP_THREAD_ROOT_MEDIA_INDEX 0xFFFFFFFEu
// Rows in the `:shortcode` autocomplete popup.
#define APP_EMOJI_MAX_SUGGESTIONS 8u

typedef struct {
    // The account and server. An empty user_name means none is chosen yet:
    // the app opens on the welcome screen (sign in / create an account).
    char user_name[PROTO_MAX_NAME_BYTES + 1];
    char server_host[NET_MAX_HOST_BYTES + 1];
    uint16_t server_port;
    bool has_explicit_server;     // --server was given.
    char initial_channel[PROTO_MAX_NAME_BYTES + 1];  // Optional: open this channel first.
    char db_path[APP_MAX_PATH_BYTES];
    bool has_explicit_db;         // --db: this window is bound to one account.
    // The user data directory (ends with a separator) and the file naming
    // the last account that signed in (ui/account_file.h).
    char data_dir[APP_MAX_PATH_BYTES];
    char account_file_path[APP_MAX_PATH_BYTES];
    const char *font_path;        // Borrowed from argv; may be NULL.
    const char *screenshot_path;  // Borrowed from argv; may be NULL.
    uint32_t bench_frames;        // > 0: render this many frames back to back, report, exit.
    uint32_t cache_max_mb;        // Part 18: --cache-max-mb (0 = default 1024 MiB).
    bool bench_startup;           // Render first frame, log cold-start latency, exit (Part 7).
    // Part 22: --bench-memory <s>: log memory s seconds after start, exit.
    uint32_t bench_memory_s;
    // Part 22: --password-stdin (benchmarks and scripted smoke tests): the
    // password read from standard input, used once to sign in as --name
    // when there is no saved session, then wiped. SECRET: never logged.
    bool has_password_stdin_flag;
    char stdin_password[PASSWORD_MAX_BYTES + 1];
    size_t stdin_password_len;
    // Part 5. Without the keychain, session tokens live in memory only and
    // every start asks for the password again.
    bool use_keychain;
    bool should_forget_hub_key;   // --forget-hub-key: trust a new hub identity once.
    // Part 13: native TLS 1.3 under the pinned-identity handshake. The CA
    // file is optional (system roots otherwise); never a secret.
    bool use_tls;
    char tls_ca_file[NET_MAX_TLS_CA_PATH_BYTES];
    // Part 14A: a clack:// permalink to open once the window is up (--open
    // or a bare clack:// argument). Validated again before use; never
    // causes a connection to a hub that is not already configured.
    char open_link[PERMALINK_MAX_URI_BYTES + 1];
} AppConfig;


// A workspace tile's status dot (the Activity Bar).
typedef enum {
    STATUS_DOT_ONLINE,
    STATUS_DOT_CONNECTING,
    STATUS_DOT_OFFLINE,
    STATUS_DOT_ERROR,
} ConnStatusDot;

typedef enum {
    CONN_STATUS_CONNECTING,      // Dialling (or waiting to retry).
    CONN_STATUS_AUTHENTICATING,  // Encrypted; AUTH sent, waiting for WELCOME.
    CONN_STATUS_ONLINE,
    CONN_STATUS_REFUSED,         // The hub rejected our name or token; no retries.
    CONN_STATUS_SIGNED_OUT,      // No session: waiting for a password (not connected).
} ConnStatus;

// Part 13: what the hub says about itself (WORKSPACE_INFO), and the
// Activity Bar model main.c fills in for the window's active workspace.
#define APP_MAX_WORKSPACES 9u

typedef struct {
    bool has_info;
    char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    ProtoRegistration registration;
    uint32_t features;  // ProtoFeature bits.
    // Part 15: admin-defined profile fields (labels, in order).
    uint8_t profile_field_count;
    char profile_fields[PROFILE_MAX_CUSTOM_FIELDS][PROFILE_MAX_FIELD_LABEL_BYTES + 1];
    // Part 21 (v19). Any compliance flag, or a policy whose signature did not
    // verify, shows the permanent shield badge in every channel header.
    uint8_t compliance_flags;
    bool is_policy_verified;
    ProtoEmojiPolicy emoji_policy;
    bool has_sso;
    char sso_authorize_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char sso_token_url[PROTO_MAX_SSO_URL_BYTES + 1];
    char sso_client_id[PROTO_MAX_SSO_CLIENT_ID_BYTES + 1];
} AppWorkspaceInfo;

typedef struct {
    char initials[8];  // One or two characters (UTF-8) for the tile.
    char name[PROTO_MAX_WORKSPACE_NAME_BYTES + 1];
    ConnStatusDot status;
    uint32_t unread;
} ActivityTile;

typedef struct {
    ActivityTile tiles[APP_MAX_WORKSPACES];
    uint32_t count;
    uint32_t active;
    bool can_add;  // Fewer than APP_MAX_WORKSPACES open.
} ActivityRail;

typedef enum {
    MODAL_NONE,
    MODAL_CREATE_CHANNEL,
    MODAL_INVITE,
    MODAL_NEW_DM,     // Type a user name to open direct messages with them.
    MODAL_ADD_EMOTE,  // Name a custom emote, then pick its image file.
    MODAL_SIGN_IN,    // The full-window welcome screen: sign in, create an account, reset.
    MODAL_PROFILE,    // Our display name, status, bio and avatar.
    MODAL_CALL_DEVICES,  // Microphone, speaker, webcam & Relay-Only privacy settings (Part 6).
    MODAL_SEARCH,            // Local full-text search over every stored message (Part 10).
    MODAL_MEMBERS,           // Channel members: leave, or remove someone (creator).
    MODAL_REMIND,            // Part 14B: remind me presets + custom time.
    MODAL_SCHEDULE_CUSTOM,   // Part 14B: custom "Send Later" delivery time.
    MODAL_FORWARD,           // Part 14B: forward message to channel / DM.
    MODAL_CREATE_SNIPPET,    // Part 14B: syntax-highlighted code/text snippet.
    MODAL_TRANSLATE_NOTICE,  // Part 14B: opt-in privacy notice & LibreTranslate config.
    MODAL_STATUS,            // Part 15: emoji status, text and when it clears.
    MODAL_USER_CARD,         // Part 15: someone's profile card.
    MODAL_DEVICE_LINK,       // Part 15: link this device / approve a new one (SAS).
    MODAL_CHANNEL_NOTIFY,    // Part 15: this channel's notification level and mute.
    MODAL_CHANNELS,          // Part 16: AppChannels.view says which (browser, details, docs...).
    MODAL_QUICK_SWITCHER,    // Part 18: VS Code Command Palette-style Quick Switcher (Cmd+K).
    MODAL_SHORTCUTS,         // Part 18: Keyboard Shortcut Cheat Sheet (Cmd+/).
    MODAL_FILES_BROWSER,     // Part 18: Shared Files Browser filterable by kind.
    MODAL_ADMIN,             // Part 21: the Admin Console (AppAdmin.tab says which page).
    MODAL_REPORT,            // Part 21: report a message to the workspace admins.
} ModalKind;

// Tabs inside the Preferences / Settings dialog (Part 11, MODAL_PROFILE).
typedef enum {
    SETTINGS_TAB_APPEARANCE = 0,
    SETTINGS_TAB_DISPLAY    = 1,
    SETTINGS_TAB_PROFILE    = 2,
    SETTINGS_TAB_DEVICES    = 3,
    SETTINGS_TAB_ACCOUNT    = 4,
    SETTINGS_TAB_NOTIFICATIONS = 5,  // Part 15.
    SETTINGS_TAB_SECURITY   = 6,     // Part 15: password, 2FA, key backup, devices.
    SETTINGS_TAB_ABOUT      = 7,     // Part 22: language, version, signed updates.
    SETTINGS_TAB_COUNT      = 8,
} SettingsTab;

// Text fields a dialog can hold (the welcome screen's reset form has the most).
#define APP_MODAL_MAX_FIELDS 16u

// Part 15: the Profile tab's fields, then one per admin-defined field.
typedef enum {
    PROFILE_FIELD_NAME     = 0,
    PROFILE_FIELD_STATUS   = 1,
    PROFILE_FIELD_BIO      = 2,
    PROFILE_FIELD_PRONOUNS = 3,
    PROFILE_FIELD_TITLE    = 4,
    PROFILE_FIELD_TIMEZONE = 5,
    PROFILE_FIELD_CUSTOM   = 6,  // + i for workspace.profile_fields[i].
} ProfileFieldSlot;

// Part 15: the Notifications tab's fields.
typedef enum {
    NOTIFY_FIELD_KEYWORDS    = 0,
    NOTIFY_FIELD_QUIET_START = 1,
    NOTIFY_FIELD_QUIET_END   = 2,
    NOTIFY_FIELD_GROUP_NAME  = 3,
    NOTIFY_FIELD_GROUP_MEMBERS = 4,
    NOTIFY_FIELD_COUNT       = 5,
} NotifyFieldSlot;

// Part 15: the Security tab's fields (each button uses the ones it needs).
typedef enum {
    SECURITY_FIELD_PASSWORD     = 0,  // Current password.
    SECURITY_FIELD_NEW_PASSWORD = 1,
    SECURITY_FIELD_CONFIRM      = 2,
    SECURITY_FIELD_CODE         = 3,  // 2FA code, or the user name to delete.
    SECURITY_FIELD_COUNT        = 4,
} SecurityFieldSlot;

// Part 15: when an emoji status clears itself.
typedef enum {
    STATUS_CLEAR_NEVER = 0,
    STATUS_CLEAR_30_MIN,
    STATUS_CLEAR_1_HOUR,
    STATUS_CLEAR_4_HOURS,
    STATUS_CLEAR_TODAY,
    STATUS_CLEAR_WEEK,
    STATUS_CLEAR_COUNT,
} StatusClearChoice;

// What the welcome screen's form does.
typedef enum {
    AUTH_MODE_SIGN_IN,
    AUTH_MODE_REGISTER,  // Create an account.
    AUTH_MODE_RESET,     // New password with a reset code from the server's operator.
    AUTH_MODE_TOTP,      // Part 15: the hub asked for a 2FA code (or a recovery code).
} AuthMode;

// The welcome screen's fields, in order:
//   sign in:  server, name, password
//   register: server, name, password, confirm
//   reset:    server, name, reset code, new password, confirm
typedef enum {
    AUTH_FIELD_SERVER,
    AUTH_FIELD_NAME,
    AUTH_FIELD_PASSWORD,
    AUTH_FIELD_CONFIRM,
    AUTH_FIELD_RESET_CODE,
    AUTH_FIELD_NEW_PASSWORD,
    AUTH_FIELD_INVITE,  // Part 13: optional invite code when creating an account.
    AUTH_FIELD_TOTP_CODE,  // Part 15: 6 digits, or a recovery code.
} AuthField;

// Our avatar in the profile dialog, before "Save" sends it.
typedef enum {
    AVATAR_EDIT_KEEP,       // Unchanged.
    AVATAR_EDIT_CHOOSING,   // The file dialog is open.
    AVATAR_EDIT_PREPARING,  // A worker is cropping the picked photo.
    AVATAR_EDIT_NEW,        // Cropped and ready to upload.
    AVATAR_EDIT_REMOVE,     // "Remove" was pressed.
} AvatarEditStage;

typedef struct {
    AvatarEditStage stage;
    SDL_Texture *preview;   // Circle-masked crop (AVATAR_EDIT_NEW); owned.
    Attachment attachment;  // The PNG to upload (AVATAR_EDIT_NEW).
    uint8_t *bytes;         // Owned (bigbuf), attachment.size bytes.
} AppAvatarEdit;

// The account this client signs in as, mirrored from the local database
// (the database itself belongs to the store thread).
typedef struct {
    // A pre-v5 hub's random token, kept only until it has been traded for
    // the account's first password. SECRET.
    bool has_legacy_token;
    uint8_t legacy_token[PROTO_LEGACY_TOKEN_BYTES];
    // The hub's identity key, pinned on first contact (trust on first use).
    bool has_hub_identity;
    uint8_t hub_identity[AUTH_IDENTITY_PUBLIC_BYTES];
    char hub_fingerprint[AUTH_FINGERPRINT_CHARS];
    // A session token kept in memory when there is no keychain. SECRET.
    bool has_memory_token;
    uint8_t memory_token[PROTO_TOKEN_BYTES];
    NetAuthMethod last_method;  // How the current connection signs in.
} AppAccount;

// Progress of the "Add a custom emote" dialog. It stays open until the hub
// confirms the emote, so every refusal (bad image, taken name, failed
// upload) is shown in the dialog, where the person is looking.
typedef enum {
    ADD_EMOTE_NAMING,     // Typing a name; "Choose image..." starts the rest.
    ADD_EMOTE_CHOOSING,   // The file dialog is open.
    ADD_EMOTE_CHECKING,   // A worker is reading and decoding the file.
    ADD_EMOTE_UPLOADING,  // Sent; waiting for the hub to announce it.
} AddEmoteStage;

// Keeps the feed visually still when rows above the viewport change height
// or a page is inserted above: after the change, the message `message_id`
// is put back `offset` points below the top of the viewport.
typedef struct {
    bool is_set;
    uint64_t message_id;
    float offset;
} FeedAnchor;

// What the last layout of the feed showed, reported back after each frame.
typedef struct {
    size_t first;     // Window rows [first, end) were laid out.
    size_t end;
    const float *measured;  // Heights of those rows (end - first values).
    float width;            // Feed width they were measured at.
    bool was_at_bottom;
    FeedAnchor anchor;      // Captured before any height changed.
} FeedLayoutInfo;

// An attachment being sent: shown in the composer with its progress.
typedef struct {
    bool is_active;
    uint64_t parent_id;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    char name[ATTACH_MAX_NAME_BYTES + 1];
    uint64_t done;
    uint64_t total;
} AppUpload;

// A file staged in a composer tray before sending (may be paired with text or
// batched with other files).
typedef struct {
    bool is_used;
    bool is_ready;
    uint32_t token;
    uint64_t channel_id;
    uint64_t parent_id;
    Attachment attachment;
    uint8_t *bytes;        // Owned (bigbuf); ready once is_ready.
    SDL_Texture *preview;  // Owned; NULL while loading or for non-visual files.
    uint32_t preview_w;
    uint32_t preview_h;
    char display_name[ATTACH_MAX_NAME_BYTES + 1];
} AppStagedAttachment;

typedef struct {
    AppStagedAttachment items[APP_MAX_STAGED_ATTACHMENTS];
    size_t count;
} AppAttachmentTray;

// The one audio or video attachment currently playing (or paused).
typedef struct {
    bool is_active;
    bool is_loading;  // Waiting for the worker to read the file.
    uint8_t sha256[ATTACH_SHA256_BYTES];
    // Freed as soon as playback ends (status keeps ENDED, texture keeps the
    // last picture); pressing Play again reads the file back in.
    MediaPlayer *player;
    SDL_Texture *texture;  // Streaming I420 texture for video pictures.
    MediaPlayerStatus status;
    uint32_t max_side;     // Picture size the player decodes to (pixels).
} AppPlayback;

// A picture or video shown over the whole window (Esc or X closes it).
typedef struct {
    bool is_open;
    Attachment attachment;  // A copy: its feed row may page out meanwhile.
    // Pictures are decoded again at full size (the feed's thumbnail is only
    // as big as a chat box); until then the thumbnail is shown.
    SDL_Texture *texture;   // Owned. NULL while loading or for videos.
    uint32_t tex_width;     // Pixels of `texture`.
    uint32_t tex_height;
    bool is_loading;
    bool did_set_fullscreen;  // We made the window fullscreen: undo on close.
} AppViewer;

// Calls (Part 6, app_call.c).
typedef struct {
    bool has_identity;
    E2eeIdentity identity;  // SECRET: wiped on shutdown.
    char self_fingerprint[E2EE_FINGERPRINT_CHARS];
    bool has_sealed_backup;
    uint8_t sealed_identity[E2EE_SEALED_IDENTITY_BYTES];
} AppE2ee;

// Group channel E2EE (Part 10, app_group.c): Sender Keys.
#define APP_GROUP_MAX_RECEIVERS 4096u  // Peer chains held in memory (~3 KiB each).
// Per (channel, sender). Equal to the hub's mailbox depth
// (HUB_SENDER_KEY_KEEP_EPOCHS) and DB_SENDER_KEEP_EPOCHS: the hub re-sends its
// stored keys at every bootstrap, so a smaller client window would evict and
// re-install the same epochs over and over.
#define APP_GROUP_KEEP_EPOCHS   32u

// Our outgoing chain in one channel and who already holds it. Not persisted:
// every launch starts a new epoch (and so does any member leaving).
typedef struct {
    uint64_t channel_id;   // 0: free slot.
    SkChain chain;         // SECRET. epoch 0: none yet (generate on next send).
    uint64_t *recipients;  // Heap; user ids that were sent this epoch.
    uint32_t recipient_count;
    uint32_t recipient_cap;
} AppOwnSenderKey;

typedef struct {
    SkReceiver rx;           // SECRET.
    uint64_t installed_seq;  // Lower = older; the oldest epoch is evicted first.
} AppGroupReceiver;

typedef struct {
    AppOwnSenderKey own[DIR_MAX_CHANNELS];
    AppGroupReceiver *receivers;  // Heap.
    uint32_t receiver_count;
    uint32_t receiver_cap;
    uint64_t next_install_seq;
} AppGroup;

// Local search (Part 10, app_search.c): Ctrl/Cmd+F.
#define APP_SEARCH_MAX_HITS      50u
#define APP_SEARCH_SNIPPET_BYTES 160u

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    char author[PROTO_MAX_NAME_BYTES + 1];
    char snippet[APP_SEARCH_SNIPPET_BYTES];  // UTF-8, cut on a character boundary.
    bool has_file;
    AttachKind file_kind;
    char file_name[ATTACH_MAX_NAME_BYTES + 1];
} AppSearchHit;

typedef enum {
    APP_SEARCH_TAB_MESSAGES = 0,
    APP_SEARCH_TAB_FILES    = 1,
    APP_SEARCH_TAB_CHANNELS = 2,
    APP_SEARCH_TAB_PEOPLE   = 3,
} AppSearchTab;

typedef enum {
    APP_SEARCH_SORT_RELEVANCE = 0,
    APP_SEARCH_SORT_RECENT    = 1,
} AppSearchSort;

typedef struct {
    uint32_t request_id;   // Newest request; older answers are dropped.
    bool is_pending;
    bool has_failed;
    AppSearchTab tab;      // Part 18: Messages / Files / Channels / People.
    AppSearchSort sort;    // Part 18: Relevance vs. Most Recent.
    uint32_t hit_count;
    AppSearchHit hits[APP_SEARCH_MAX_HITS];
    uint32_t selected;     // Keyboard highlight.
    char last_query[256 + 1];  // DB_SEARCH_MAX_QUERY: what the hits answer.
    size_t last_query_len;
    // Part 18: "Index All History" background backfill state.
    bool backfill_active;
    uint32_t backfill_channels_done;
    uint32_t backfill_total_channels;
    // Part 18: server-reported storage quota from BLOB_PUT_READY.
    uint64_t quota_used_bytes;
    uint64_t quota_limit_bytes;
} AppSearch;

// Voice & video call state (Part 6, app_call.c).
typedef struct {
    CallEngine *engine;
    CallState state;
    uint64_t call_id;
    uint64_t channel_id;
    uint64_t peer_user_id;
    bool is_caller;
    bool want_video;
    bool relay_only_pref;  // Privacy mode: hide IP; relay encrypted UDP via hub.
    uint8_t incoming_pubkey[PROTO_KEY_BYTES];
    uint32_t incoming_peer_ip_be;
    uint16_t incoming_peer_udp_port;
    uint16_t incoming_relay_udp_port;
    uint8_t incoming_relay_token[PROTO_RELAY_TOKEN_BYTES];
    bool incoming_relay_only;
    bool peer_is_muted;
    bool peer_has_video;
    bool peer_is_speaking;
    bool sent_muted;
    bool sent_video;
    bool sent_speaking;
    uint64_t connected_at_ms;
    CallSnapshot snap;
    SDL_Texture *local_tex;
    uint32_t local_tex_w;
    uint32_t local_tex_h;
    uint32_t local_tex_gen;
    SDL_Texture *remote_tex;
    uint32_t remote_tex_w;
    uint32_t remote_tex_h;
    uint32_t remote_tex_gen;
    uint8_t *frame_copy_buf;
    CallDeviceList devices;
} AppCall;

// Part 19: Group Huddles, Screen Sharing, Annotations, Recording, Captions & Calendar.
#define APP_MAX_HUDDLE_ROOMS 32u

typedef struct {
    bool is_active;
    uint64_t huddle_id;
    uint64_t channel_id;
    uint64_t thread_id;
    uint8_t count;
    ProtoHuddleMember members[PROTO_HUDDLE_MAX_PARTICIPANTS];
} AppHuddleRoom;

typedef struct {
    AppHuddleRoom rooms[APP_MAX_HUDDLE_ROOMS];
    bool is_joined;
    uint64_t huddle_id;
    uint64_t channel_id;
    uint64_t thread_id;
    uint16_t relay_udp_port;
    uint8_t relay_token[PROTO_RELAY_TOKEN_BYTES];
    uint8_t self_flags;
    uint64_t active_speaker_id;
    uint64_t sharing_user_id;
    bool any_recording;
    bool is_annotating;
    int64_t joined_at_ms;
    GroupMediaCrypto *crypto;
    MultiJitterPool *jitter;
    AnnotateCanvas annotations;
    CaptionBuffer captions;
    CallRecorder *recorder;
    ScreenCapture *screen_cap;
    ScreenSource screen_sources[SCREEN_MAX_SOURCES];
    uint32_t screen_source_count;
    CalendarSchedule calendar;
    bool calendar_loaded;
} AppHuddle;

// Part 12: Threads, Drafts, Offline Outbox, Opt-In Link Unfurling.
#define APP_THREADS_MAX_ITEMS 128u
#define APP_MAX_DRAFTS        128u
#define APP_MAX_OUTBOX        128u
#define APP_UNFURL_CACHE_CAP  64u

typedef struct {
    bool is_open;
    bool has_focus;  // When true (and modal == MODAL_NONE), keyboard edits thread.input.
    uint64_t channel_id;
    uint64_t root_id;
    uint64_t root_author_id;
    int64_t root_sent_at_ms;
    int64_t root_edited_at_ms;
    bool root_is_deleted;
    uint32_t root_reply_count;
    char root_author[PROTO_MAX_NAME_BYTES + 1];
    char root_body[PROTO_MAX_TEXT_BYTES + 1];
    size_t root_body_len;
    bool root_has_attachment;
    Attachment root_attachment;
    MessageWindow window;
    uint32_t page_request_id;
    bool is_loading;
    InputEdit input;
    bool broadcast_to_channel;
    bool show_format_toolbar;
    AppAttachmentTray attachments;
} AppThread;

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    int64_t last_reply_at_ms;
    uint32_t reply_count;
    char author[PROTO_MAX_NAME_BYTES + 1];
    char preview[160];
} AppThreadSummary;

typedef struct {
    bool is_active;  // True when viewing the sidebar "Threads" inbox.
    uint32_t request_id;
    bool is_loading;
    uint32_t count;
    AppThreadSummary items[APP_THREADS_MAX_ITEMS];
} AppThreadsView;

typedef struct {
    uint64_t channel_id;
    uint64_t thread_root_id;
    char body[INPUT_EDIT_MAX_BYTES + 1];
    size_t body_len;
} AppDraft;

typedef struct {
    uint64_t client_nonce;
    uint64_t channel_id;
    uint64_t parent_id;
    uint64_t target_message_id;
    uint8_t msg_kind;
    bool broadcast_to_channel;
    int64_t created_at_ms;
    char body[PROTO_MAX_TEXT_BYTES + 1];
    size_t body_len;
} AppOutboxItem;

typedef enum {
    UNFURL_ENTRY_EMPTY = 0,
    UNFURL_ENTRY_PENDING = 1,
    UNFURL_ENTRY_READY = 2,
    UNFURL_ENTRY_FAILED = 3,
} AppUnfurlStatus;

typedef struct {
    AppUnfurlStatus status;
    char url[UNFURL_MAX_URL_BYTES];
    UnfurlMetadata meta;
} AppUnfurlEntry;

// Part 14A (app_productivity.c): pins, unreads, typing and read receipts.
// Read cursors we send are coalesced to one per APP_CURSOR_SEND_INTERVAL_MS
// (the hub drops floods silently).
#define APP_CURSOR_SEND_INTERVAL_MS 1000
#define APP_PIN_PREVIEW_BYTES       160u

typedef struct {
    uint64_t message_id;
    uint64_t author_id;
    int64_t sent_at_ms;
    char author[PROTO_MAX_NAME_BYTES + 1];
    char preview[APP_PIN_PREVIEW_BYTES];  // Sanitized, single line.
} AppPinRow;

typedef struct {
    uint64_t scheduled_id;
    uint64_t channel_id;
    int64_t deliver_at_ms;
    bool is_delivered;
    char preview[4096 + 1];
    size_t preview_len;
} AppScheduledEntry;

typedef struct {
    bool is_used;
    uint8_t sha256[ATTACH_SHA256_BYTES];
    bool is_loading;
    bool is_loaded;
    bool has_failed;
    bool is_expanded;
    char *text;
    size_t text_len;
} AppSnippetCacheEntry;

typedef struct {
    bool is_used;
    uint64_t message_id;
    bool is_pending;
    bool is_error;
    char lang[TRANSLATE_MAX_LANG_BYTES];
    char *text;
    size_t text_len;
} AppTranslationEntry;

#define APP_MAX_SCHEDULED       64u
#define APP_SNIPPET_CACHE_CAP   16u
#define APP_TRANSLATE_CACHE_CAP 32u

typedef struct AppProdB {
    BookmarkTable bookmarks;
    BookmarkStatus later_tab;
    bool is_later_view_open;

    ReminderTable reminders;
    uint64_t personal_sync_version;
    uint64_t next_local_reminder_id;
    uint64_t active_due_reminder_id;

    AppScheduledEntry scheduled[APP_MAX_SCHEDULED];
    size_t scheduled_count;
    bool is_scheduled_view_open;
    bool is_send_later_menu_open;
    uint64_t pending_sched_channel_id;
    int64_t pending_sched_deliver_ms;
    char pending_sched_body[4096 + 1];
    size_t pending_sched_body_len;

    uint64_t msg_menu_message_id;

    uint64_t remind_channel_id;
    uint64_t remind_message_id;
    char remind_preview[160];

    uint64_t forward_channel_id;
    uint64_t forward_message_id;
    char forward_author[PROTO_MAX_NAME_BYTES + 1];
    char forward_source_chan[PROTO_MAX_NAME_BYTES + 1];
    char forward_body[PROTO_MAX_TEXT_BYTES + 1];
    size_t forward_body_len;
    bool forward_has_att;
    Attachment forward_att;
    uint64_t forward_pending_target_channel_id;

    SyntaxLang snippet_lang;
    char pending_snippet_caption[256];
    uint64_t pending_snippet_channel_id;
    uint32_t pending_snippet_stage_token;
    AppSnippetCacheEntry snippet_cache[APP_SNIPPET_CACHE_CAP];

    TranslateWorker *translate_worker;
    uint64_t translate_pending_msg_id;
    char translate_pending_text[4096];
    AppTranslationEntry translations[APP_TRANSLATE_CACHE_CAP];
} AppProdB;

typedef struct {
    PinTable pins;
    TypingTable typing;
    ReceiptTable receipts;
    // The Pinned Messages side panel for the active channel.
    bool is_pins_open;
    bool is_pins_loading;
    bool needs_pins_refresh;
    uint32_t pins_request_id;
    uint32_t pin_row_count;
    AppPinRow pin_rows[PINS_MAX_PER_CHANNEL];
    // "All Unreads": the sidebar lists only channels with unread messages.
    bool is_unreads_filter;
    // The red "New messages" divider: the read watermark captured when the
    // channel was opened (before it was marked read).
    bool has_divider;
    uint64_t divider_read_id;
    // After "Mark unread from here" the channel stays unread while it is
    // open; switching away and back reads it again.
    bool is_holding_unread;
    uint32_t cursor_request_id;
    // Coalesced READ_CURSOR send (0 = nothing pending).
    uint64_t cursor_pending_channel_id;
    int64_t cursor_last_sent_ms;   // Monotonic.
    int64_t cursor_deadline_ms;    // Monotonic; 0 = none.
    int64_t connected_wall_ms;     // Wall clock at WELCOME (stale bootstrap cursors).
    AppProdB *b;                   // Part 14B state (heap-owned; NULL after shutdown).
} AppProductivity;

// ===========================================================================
// Part 15: presence, @groups, notifications, Activity, account security
// ===========================================================================

#define APP_MAX_USER_GROUPS      256u
#define APP_ACTIVITY_MAX         200u
#define APP_ACTIVITY_PREVIEW_MAX 200u

typedef struct {
    uint64_t id;
    uint64_t creator_id;
    char name[PROTO_MAX_NAME_BYTES + 1];
    uint64_t *member_ids;  // Owned (malloc), ascending; NULL when empty.
    size_t member_count;
} AppUserGroup;

// Values match DbActivityKind (db.h), which the UI may not include.
typedef enum {
    APP_ACTIVITY_MENTION  = 0,
    APP_ACTIVITY_KEYWORD  = 1,
    APP_ACTIVITY_DM       = 2,
    APP_ACTIVITY_REPLY    = 3,
    APP_ACTIVITY_REACTION = 4,
} AppActivityKind;

typedef struct {
    uint64_t message_id;
    uint64_t channel_id;
    uint64_t author_id;
    AppActivityKind kind;
    int64_t at_ms;  // Wall clock.
    bool is_read;
    char preview[APP_ACTIVITY_PREVIEW_MAX + 1];
} AppActivityItem;

typedef struct OsNotify OsNotify;  // ui/os_notify.h

typedef struct {
    ProtoPresence chosen;    // ONLINE, AWAY or DND as the person set it.
    ProtoPresence sent;      // Last sent this connection (OFFLINE = nothing yet).
    int64_t last_input_ms;   // Monotonic: last key or mouse activity.
    bool is_idle;            // Away automatically after prefs.notify_idle_minutes.
    AppUserGroup *groups;    // Heap array of APP_MAX_USER_GROUPS.
    size_t group_count;
    AppActivityItem *activity;  // Heap array of APP_ACTIVITY_MAX, newest first.
    size_t activity_count;
    bool is_activity_open;      // The Activity view replaces the feed.
    KeywordList keywords;       // Parsed from prefs.notify_keywords.
    OsNotify *os;               // Banners, badge, tray, sound. NULL headless.
    uint32_t last_badge;
    int64_t last_alert_ms;      // Monotonic: banners are rate limited.
    uint64_t card_user_id;      // MODAL_USER_CARD.
    uint64_t notify_channel_id; // MODAL_CHANNEL_NOTIFY.
    StatusClearChoice status_clear;  // MODAL_STATUS.
    uint32_t mention_index;     // Highlighted @/# suggestion.
    size_t mention_dismissed_at;  // Sigil offset Esc closed (SIZE_MAX = none).
} AppNotify;

typedef enum {
    TOTP_SETUP_IDLE,
    TOTP_SETUP_WAITING,  // BEGIN or CONFIRM or DISABLE sent.
    TOTP_SETUP_SCAN,     // QR shown; waiting for the first code.
    TOTP_SETUP_CODES,    // Enabled: recovery codes shown once.
} AppTotpSetup;

typedef enum {
    LINK_STAGE_IDLE,
    LINK_STAGE_REQUESTED,  // New device: REQUEST sent, waiting for an OFFER.
    LINK_STAGE_PROMPT,     // Existing device: a new device asks; Approve or Decline.
    LINK_STAGE_OFFERED,    // Existing device: OFFER sent, waiting for REVEAL.
    LINK_STAGE_COMPARE,    // Both: compare the 6 digits (the existing device confirms).
    LINK_STAGE_SENT,       // Existing device: PAYLOAD sent.
} AppLinkStage;

typedef enum {
    SEC_PENDING_NONE,
    SEC_PENDING_PASSWORD,
    SEC_PENDING_DELETE,
    SEC_PENDING_TOTP,
    SEC_PENDING_BACKUP_PUT,
    SEC_PENDING_BACKUP_GET,
} AppSecPending;

typedef struct {
    uint8_t account_flags;   // ProtoAccountFlags from WELCOME (kept current).
    // The account's identity on the hub is another device's: ours is not
    // published until this device is linked, restored, or reset.
    bool needs_link;
    bool is_identity_deferred;  // WELCOME said HAS_IDENTITY; waiting for our IDENTITY_KEY.
    AppSecPending pending;
    char result[APP_MAX_NOTICE_BYTES];  // The Security tab's last outcome.
    bool is_result_error;
    AppTotpSetup totp_setup;
    uint8_t totp_secret[PROTO_TOTP_SECRET_BYTES];  // SECRET (SCAN only).
    char totp_secret_b32[40];                       // SECRET (SCAN only).
    QrCode *qr;                                     // Heap (SCAN only).
    uint8_t recovery_count;
    char recovery_codes[PROTO_TOTP_RECOVERY_CODES][RESET_CODE_CHARS + 1];  // SECRET, shown once.
    bool is_totp_retry;      // The sign-in code was wrong.
    char new_recovery_key[DLINK_RECOVERY_KEY_CHARS];  // SECRET: shown once after a backup.
    char restore_key[DLINK_RECOVERY_CANON_CHARS + 1];  // SECRET: typed, until the GET answers.
    AppLinkStage link_stage;
    DeviceLink link;         // SECRET.
    char link_sas[DLINK_SAS_CHARS];
    int64_t link_deadline_ms;  // Monotonic.
} AppSecurity;

typedef struct AppState {
    AppConfig config;

    ConnStatus conn_status;
    char safety_code[CRYPTO_SAFETY_CODE_CHARS];
    uint64_t self_user_id;  // 0 until known (session file or WELCOME).

    Directory dir;
    uint64_t active_channel_id;  // 0 = none yet.
    MessageWindow window;        // Loaded slice of the active channel.
    uint64_t next_client_nonce;  // Monotonic non-zero nonce for optimistic sends (Part 7).
    uint32_t page_request_id;
    bool is_page_pending;
    bool should_scroll_to_bottom;
    FeedAnchor feed_anchor;

    InputEdit input;  // Message composer.
    ModalKind modal;
    InputEdit modal_inputs[APP_MODAL_MAX_FIELDS];
    uint32_t modal_focus;  // Which of modal_inputs the keyboard edits.
    char modal_error[APP_MAX_NOTICE_BYTES];
    AddEmoteStage add_emote_stage;
    char add_emote_name[EMOJI_MAX_NAME_BYTES + 1];   // The name being added.
    uint8_t add_emote_sha256[ATTACH_SHA256_BYTES];   // Its image, once uploading.
    char pending_channel[PROTO_MAX_NAME_BYTES + 1];  // Open it once the hub confirms.
    uint64_t pending_dm_user_id;  // Open the DM with this user once the hub announces it.
    bool pending_group_dm;        // Part 16: open the next group DM the hub announces.
    char notice[APP_MAX_NOTICE_BYTES];

    bool needs_redraw;
    bool has_backlog;  // Events left undrained; run the loop again without waiting.
    bool should_quit;

    // Media (Part 3, app_media.c).
    SDL_Renderer *renderer;  // Borrowed from main: textures for thumbnails and video.
    MediaCache *media_cache;
    MediaWorker *media_worker;
    MediaTable media;
    AppUpload uploads[APP_MAX_UPLOADS];
    uint32_t preparing_uploads;  // Files being read and hashed by the worker.
    AppPlayback playback;
    AppViewer viewer;
    uint32_t media_event_type;  // SDL user event carrying file dialog results.
    float window_w;  // Layout size in points, set by main before each layout.
    float window_h;

    // Emoji (Part 4, app_emoji.c).
    EmoteTable emotes;
    bool is_picker_open;
    bool picker_in_thread;          // True when picker was opened from the thread panel.
    uint32_t picker_category;       // EmojiCategory, or EMOJI_CAT_COUNT for custom.
    uint64_t picker_message_id;     // != 0: the picker adds a reaction to it.
    uint32_t autocomplete_index;    // Highlighted suggestion.
    size_t autocomplete_dismissed_at;  // ':' offset Esc closed (SIZE_MAX = none).
    uint32_t reaction_request_id;
    bool needs_reaction_refresh;    // Re-read reactions of the loaded window.
    uint32_t thread_reaction_request_id;
    bool needs_thread_reaction_refresh;  // Re-read reactions of the open thread window.

    // Accounts and profiles (Part 5, app_auth.c and app_profile.c).
    AppAccount account;
    // An account's local history, media cache and network are open. False
    // only on the welcome screen before anyone has signed in.
    bool has_account;
    AuthMode auth_mode;         // The welcome screen's form.
    AppAvatarEdit avatar_edit;
    AvatarTable avatars;

    // Calls (Part 6, app_call.c) & Group Huddles (Part 19, app_huddle.c).
    AppCall call;
    AppHuddle huddle;

    // E2EE identity & 1:1 DM encryption (Part 9, app_e2ee.c).
    AppE2ee e2ee;
    // Group E2EE (Part 10, app_group.c) and local search (app_search.c).
    AppGroup group;
    AppSearch search;
    // Ask the hub to re-send a page around this message once it is loaded.
    uint64_t jump_to_message_id;

    FeedSelection selection;  // Text selected in the feed (app_input.c).
    bool is_input_dragging;      // Mouse held after pressing in the focused field.

    // Part 11: VS Code theme engine & Preferences.
    UiPrefs prefs;
    SettingsTab settings_tab;
    UiTheme custom_themes[UI_THEME_MAX_CUSTOM];
    size_t custom_theme_count;
    char prefs_path[APP_MAX_PATH_BYTES];
    char themes_dir[APP_MAX_PATH_BYTES];
    char theme_import_error[APP_MAX_NOTICE_BYTES];

    // Part 12: Threads, Edit/Delete, Formatting Toolbar, Drafts, Outbox, Unfurling.
    bool show_format_toolbar;
    uint64_t editing_message_id;
    uint64_t editing_channel_id;
    AppAttachmentTray attachments;
    uint32_t next_stage_token;
    AppThread thread;
    AppThreadsView threads_view;
    // Part 22: both grow on demand (core/grow.h) up to their APP_MAX_* cap;
    // NULL until the first draft / queued message.
    AppDraft *drafts;
    size_t draft_count;
    size_t draft_cap;
    AppOutboxItem *outbox;
    size_t outbox_count;
    size_t outbox_cap;
    UnfurlWorker *unfurl_worker;
    AppUnfurlEntry *unfurl_cache;  // Heap array of APP_UNFURL_CACHE_CAP.
    size_t unfurl_cache_next;

    // Part 13: multi-workspace. Each AppState is one workspace session;
    // main.c owns the list, the rail model and switching.
    AppWorkspaceInfo workspace;
    // Part 14A: pins, unreads, typing, receipts.
    AppProductivity prod;
    // Part 15: notifications, presence, groups, Activity; account security.
    AppNotify notify;
    AppSecurity sec;
    // Part 16: channels, group DMs, guests, sidebar layout, documents.
    AppChannels *chan;
    // Part 21: Admin Console, report dialog (heap, app_admin.c).
    AppAdmin *admin;
    // Part 22: updater, languages, keyboard focus (heap, app_polish.c).
    AppPolish *polish;
    // Part 18: Quick Switcher, Back/Forward nav history, Pop-Out windows, Files Browser, Clips & GIF.
    QsResults quick_switcher;
    NavHistory nav_history;
    PopoutRegistry popouts;
    int8_t files_kind_filter;       // -1 = all; 0..3 = AttachKind.
    uint32_t files_request_id;
    bool gif_picker_enabled;        // Opt-in GIF picker tab (off by default for privacy).
    bool gif_tab_active;
    bool is_recording_clip;
    bool is_recording_video_clip;
    uint64_t clip_started_ms;
    ActivityRail rail;              // Filled by main before every layout.
    uint32_t requested_workspace;   // 1-based tile index clicked; 0 = none.
    bool wants_add_workspace;       // The rail's "+".
    bool wants_close_workspace;     // Esc on an added workspace's welcome screen.
    bool is_added_workspace;        // Opened with "+" (closing it is allowed).
    FeedAnchor saved_feed_anchor;   // Where the feed was when switched away.
    // Set by main.c: true when another open workspace already uses this
    // account (same user and server), so two sessions never share files.
    bool (*is_account_open_elsewhere)(const struct AppState *self, const AppConfig *next, void *ctx);
    void *workspace_ctx;

    Transport *transport;
    Store *store;
    // Part 10: seals every page of the local database (app_storage.c).
    // SECRET. Must outlive the store thread, which uses it until store_stop.
    PageCipherKey db_key;
    // Kept for restarting the network after a sign-in (app_auth.c).
    void (*wake_fn)(void *userdata);
    void *wake_userdata;
} AppState;

typedef void (*AppWakeFn)(void *userdata);

// Part 13: "host:port" or "[v6]:port" for display and records.
void app_server_label(const AppConfig *config, char *out, size_t cap);
// The keychain namespace of an account: "user@host:port" ("user@[v6]:port").
// Every secret of one workspace is stored under it, so workspaces never share
// tokens or keys.
StrSlice app_account_namespace(const AppConfig *config, char *buf, size_t cap);
// Total unread messages over every channel (the rail's badge).
uint32_t app_unread_total(const AppState *state);
// Members may create invite links here (WORKSPACE_INFO features, online).
bool app_workspace_can_invite(const AppState *state);
// Asks the hub for a 7-day, 10-use invite; the link is copied when it arrives.
void app_workspace_create_invite(AppState *state);
void app_workspace_on_net_event(AppState *state, NetEvent *evt);

// With an account in config: opens its local database (directory + unread
// counts), then starts the storage, media and network threads. Without one:
// only the welcome screen. wake_fn is called from those threads when
// results are waiting.
// `renderer` is borrowed for creating media textures; it must outlive the app.
ErrCode app_init(AppState *state, const AppConfig *config, SDL_Renderer *renderer, AppWakeFn wake_fn,
                 void *wake_userdata);
// Stops threads (flushing pending writes) and frees everything.
void app_shutdown(AppState *state);
// Signs in as another account (or the first one): closes the current one
// entirely, then opens `config`'s and connects with `creds` (wiped here).
// If its history cannot be opened, the welcome screen says so.
void app_switch_account(AppState *state, const AppConfig *config, NetCredentials *creds);
// After a first sign-in that failed or was cancelled: if the open account
// never signed in on this computer, closes it and deletes the local files
// opening it created (a mistyped name leaves nothing behind). The state is
// then the welcome screen's, without an account. False when nothing was done.
bool app_discard_unused_account(AppState *state);

// Folds network events and database pages into the state.
void app_drain_events(AppState *state);
// After each rendered frame: stores row heights and requests pages near edges.
void app_feed_after_layout(AppState *state, const FeedLayoutInfo *info);

// Input (app_input.c).
void app_handle_sdl_event(AppState *state, const SDL_Event *event);
void app_handle_click(AppState *state, const UiHit *hit);
// Feed text selection: a press on message text (clicks = 1, 2 or 3 for
// position, word, message), drags, and the release.
void app_select_begin(AppState *state, uint64_t message_id, uint32_t offset, uint32_t clicks);
void app_select_drag(AppState *state, uint64_t message_id, uint32_t offset);
void app_select_release(AppState *state);  // Ends a feed or input-field drag.
// Mouse in the focused text field: a press at byte `offset` (1 click places
// the cursor, 2 select a word, 3 everything; Shift extends), then drags.
void app_input_press(AppState *state, size_t offset, uint32_t clicks, bool is_shift);
void app_input_drag(AppState *state, size_t offset);

// The text field the keyboard edits: the focused dialog field, else the
// composer. app_focus_field is its InputFieldIndex (input_bar.h).
InputEdit *app_focused_input(AppState *state);
const InputEdit *app_focused_input_const(const AppState *state);
uint32_t app_focus_field(const AppState *state);
// Dialog fields whose text is drawn masked (passwords).
bool app_modal_field_is_secret(const AppState *state, uint32_t field);
uint32_t app_modal_field_count(const AppState *state);

// Shared by app.c and app_input.c.
CLACK_PRINTF(2, 3)
void app_notice(AppState *state, const char *fmt, ...);
void app_switch_channel(AppState *state, uint64_t channel_id);
// Opens a channel scrolled to one message (a search result, Part 10).
void app_jump_to_message(AppState *state, uint64_t channel_id, uint64_t message_id);
// Shows the direct messages with a user, asking the hub to create them the
// first time (our own id opens notes to self).
void app_open_dm(AppState *state, uint64_t user_id);
const DirChannel *app_active_channel(const AppState *state);
// "Online", "Connecting to host:port...", ...
const char *app_status_label(const AppState *state);
void app_send_command(AppState *state, NetCommand *cmd);

// Media (app_media.c): attachments, the worker pool and playback.
ErrCode app_media_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);
void app_media_shutdown(AppState *state);
// Worker results, playback clock and texture trimming; once per loop.
void app_media_drain(AppState *state);
// Transfer events. Takes ownership of BLOB_FETCHED bytes.
void app_media_on_net_event(AppState *state, NetEvent *evt);
void app_media_on_connection_change(AppState *state, bool is_online);
// Requests thumbnails for the rows just drawn; protects their textures.
void app_media_after_layout(AppState *state, const FeedLayoutInfo *info);
void app_media_pick_file_in(AppState *state, bool in_thread);
void app_media_attach_path(AppState *state, const char *path);
void app_media_remove_staged(AppState *state, bool in_thread, uint32_t index);
void app_media_clear_staged(AppState *state, bool in_thread);
bool app_media_send_staged(AppState *state, const DirChannel *channel, uint64_t parent_id,
                           bool broadcast, StrSlice text, bool in_thread);
void app_media_on_user_event(AppState *state, const SDL_Event *event);
// Part 13: file dialog results belong to the workspace that opened the
// dialog; main.c routes them (or drops them when it was closed).
bool app_media_event_is_for(const AppState *state, const SDL_Event *event);
void app_media_drop_user_event(const SDL_Event *event);
uint32_t app_media_user_event_type(void);
void app_media_toggle_play(AppState *state, uint32_t row);
void app_media_scrub(AppState *state, uint32_t row, float fraction);
void app_media_save(AppState *state, uint32_t row);
// The full-window viewer for a feed row's picture or video.
void app_media_open_viewer(AppState *state, uint32_t row);
void app_media_thread_toggle_play(AppState *state, uint32_t index);
void app_media_thread_scrub(AppState *state, uint32_t index, float fraction);
void app_media_thread_save(AppState *state, uint32_t index);
void app_media_thread_open_viewer(AppState *state, uint32_t index);
void app_media_close_viewer(AppState *state);
// Stops audio/video playback and closes the viewer when leaving a chat.
void app_media_on_channel_switch(AppState *state);
void app_media_viewer_toggle_play(AppState *state);
void app_media_viewer_scrub(AppState *state, float fraction);
void app_media_viewer_seek_by(AppState *state, int32_t delta_ms);
// Makes the window itself fullscreen (or back) while the viewer is open.
void app_media_viewer_toggle_fullscreen(AppState *state);
void app_media_viewer_save(AppState *state);
// True while something on screen animates (playback, progress).
bool app_media_is_animating(const AppState *state);
void app_media_pick_emote_file(AppState *state, StrSlice name);
void app_media_pick_avatar_file(AppState *state);
void app_media_pick_theme_file(AppState *state);
// Registers an upload in the composer's progress list (NULL when full).
AppUpload *app_media_track_upload(AppState *state, const Attachment *att);
bool app_media_submit_job(AppState *state, MediaJob *job);

// Emoji (app_emoji.c): emotes, reactions, picker and autocomplete.
ErrCode app_emoji_init(AppState *state);
void app_emoji_shutdown(AppState *state);
void app_emoji_on_net_event(AppState *state, NetEvent *evt);
// Worker results for emote jobs.
void app_emoji_on_media_result(AppState *state, MediaResult *result);
// A fetched blob that belongs to an emote; returns true if it took it.
bool app_emoji_on_blob(AppState *state, NetEvent *evt);
void app_emoji_on_connection_change(AppState *state, bool is_online);
// After each frame: loads emotes that were drawn, refreshes reactions.
void app_emoji_after_layout(AppState *state, const FeedLayoutInfo *info);
// Milliseconds until an animated emote on screen changes (UINT32_MAX: none).
uint32_t app_emoji_next_frame_ms(const AppState *state);
// Autocomplete suggestions for the `:partial` before the composer's cursor
// (0 when none should show). *out_start (may be NULL): offset of the ':'.
size_t app_emoji_suggestions(const AppState *state, EmojiMatch *out, size_t cap, size_t *out_start);
void app_emoji_set_picker_category(AppState *state, uint32_t category);
void app_emoji_toggle_reaction(AppState *state, uint32_t row, uint32_t slot);
void app_emoji_toggle_thread_reaction(AppState *state, uint32_t row, uint32_t slot);
void app_emoji_pick_item(AppState *state, uint32_t item);
void app_emoji_open_picker(AppState *state, uint64_t react_message_id);
void app_emoji_open_picker_in(AppState *state, uint64_t react_message_id, bool in_thread);
void app_emoji_close_picker(AppState *state);
// Keyboard for the autocomplete popup; true when the key was used.
bool app_emoji_handle_key(AppState *state, SDL_Keycode key);
void app_emoji_accept_suggestion(AppState *state, uint32_t index);
void app_emoji_submit_emote_name(AppState *state, StrSlice name);
// The emote file dialog closed (has_path false: cancelled).
void app_emoji_on_emote_file(AppState *state, bool has_path);
// Refusals that belong to an emote being added; true when it was one.
bool app_emoji_on_server_error(AppState *state, ErrCode code);
bool app_emoji_on_upload_failed(AppState *state, const uint8_t *sha256, ErrCode reason);

// Accounts (app_auth.c): sign-in, the keychain and the hub's identity.
// Connects with `creds` (wiped here) when given, else with the stored
// session token; without either, opens the welcome screen.
ErrCode app_auth_start(AppState *state, NetCredentials *creds);
// The welcome screen (no network), with `message` under the form.
void app_auth_open_welcome(AppState *state, const char *message);
uint32_t app_auth_field_count(const AppState *state);
AuthField app_auth_field_kind(const AppState *state, uint32_t index);
bool app_auth_is_busy(const AppState *state);
void app_auth_shutdown(AppState *state);
void app_auth_on_secured(AppState *state, const NetEvent *evt);
void app_auth_on_welcome(AppState *state, const NetEvent *evt);
// AUTH_FAILED / SESSION_EXPIRED / NAME_TAKEN; true when it was one.
bool app_auth_on_server_error(AppState *state, ErrCode code);
void app_auth_on_disconnected(AppState *state, const NetEvent *evt);
// The welcome screen's main button: sign in / create / reset, possibly as
// another account (app_switch_account), or cancel while connecting.
void app_auth_submit(AppState *state);
void app_auth_set_mode(AppState *state, AuthMode mode);
void app_auth_sign_out(AppState *state);

// Profiles (app_profile.c): profile events, avatars and the profile dialog.
ErrCode app_profile_init(AppState *state);
void app_profile_shutdown(AppState *state);
void app_profile_on_net_event(AppState *state, const NetEvent *evt);
// A fetched blob that belongs to an avatar; returns true if it took it.
bool app_profile_on_blob(AppState *state, NetEvent *evt);
void app_profile_on_media_result(AppState *state, MediaResult *result);
void app_profile_on_connection_change(AppState *state, bool is_online);
bool app_profile_on_server_error(AppState *state, ErrCode code);
// After each frame: loads the avatars that were drawn.
void app_profile_after_layout(AppState *state, const FeedLayoutInfo *info);
void app_profile_open(AppState *state);      // Fills the dialog with our profile.
void app_profile_submit(AppState *state);    // "Save".
void app_profile_pick_avatar(AppState *state);
void app_profile_on_avatar_file(AppState *state, bool has_path, const char *path);
void app_profile_remove_avatar(AppState *state);
// Drops an unsaved avatar when the dialog closes.
void app_profile_discard_edit(AppState *state);

// Calls (app_call.c, Part 6): voice/video state, signaling, devices, hot-plug.
ErrCode app_call_init(AppState *state, AppWakeFn wake_fn, void *wake_userdata);
void app_call_shutdown(AppState *state);
void app_call_drain(AppState *state);
void app_call_on_net_event(AppState *state, const NetEvent *evt);
bool app_call_on_server_error(AppState *state, ErrCode code);
void app_call_on_connection_change(AppState *state, bool is_online);
void app_call_on_sdl_event(AppState *state, const SDL_Event *event);
bool app_call_is_animating(const AppState *state);
void app_call_start(AppState *state, bool want_video);
void app_call_accept(AppState *state, bool want_video);
void app_call_hangup(AppState *state, ProtoCallEndReason reason);
void app_call_toggle_mute(AppState *state);
void app_call_toggle_camera(AppState *state);
void app_call_toggle_screen_share(AppState *state);
void app_call_toggle_blur(AppState *state);
void app_call_toggle_relay_only(AppState *state);
void app_call_refresh_devices(AppState *state);
void app_call_select_mic(AppState *state, uint32_t index);
void app_call_select_speaker(AppState *state, uint32_t index);
void app_call_select_camera(AppState *state, uint32_t index);

// Group Huddles, Screen Sharing & Call Polish (app_huddle.c, Part 19).
void app_huddle_init(AppState *state);
void app_huddle_shutdown(AppState *state);
void app_huddle_on_net_event(AppState *state, const NetEvent *evt);
void app_huddle_on_connection_change(AppState *state, bool is_online);
const AppHuddleRoom *app_huddle_find_channel(const AppState *state, uint64_t channel_id);
void app_huddle_toggle_current(AppState *state);
void app_huddle_leave(AppState *state);
void app_huddle_toggle_mute(AppState *state);
void app_huddle_toggle_video(AppState *state);
void app_huddle_toggle_screen_share(AppState *state);
void app_huddle_toggle_recording(AppState *state);
void app_huddle_toggle_blur(AppState *state);
void app_huddle_toggle_captions(AppState *state);
void app_huddle_open_thread(AppState *state);
void app_huddle_clear_annotations(AppState *state);
void app_huddle_load_calendar(AppState *state, const char *ics_path);

// E2EE (app_e2ee.c, Part 9): device identity, key directory, 1:1 DM AEAD & Safety Numbers.
void app_e2ee_shutdown(AppState *state);
void app_e2ee_publish_identity(AppState *state);
void app_e2ee_on_identity_key(AppState *state, const NetEvent *evt);
void app_e2ee_on_message(AppState *state, const NetEvent *evt);
void app_e2ee_trust_active_dm_peer(AppState *state);
ErrCode app_e2ee_send_dm_text(AppState *state, const DirChannel *channel, uint64_t client_nonce,
                              StrSlice text);
ErrCode app_e2ee_send_dm_action(AppState *state, const DirChannel *channel, uint64_t client_nonce,
                                ProtoMsgKind kind, uint64_t parent_id, uint64_t target_message_id,
                                bool broadcast, StrSlice text);
ErrCode app_e2ee_seal_dm_text(AppState *state, const DirChannel *channel, StrSlice text,
                               uint8_t *out_env, size_t out_cap, size_t *out_len);
ErrCode app_e2ee_seal_attachment(AppState *state, const DirChannel *channel, uint64_t parent_id,
                                 bool broadcast, StrSlice text, const Attachment *att,
                                 uint8_t *out_env, size_t out_cap, size_t *out_len);
bool app_e2ee_dm_safety_number(const AppState *state, uint64_t peer_user_id,
                               char out[E2EE_SAFETY_NUMBER_CHARS]);

// Group E2EE (app_group.c, Part 10): Sender Keys distribution, ratchet, rotation.
void app_group_shutdown(AppState *state);
void app_group_on_sender_key(AppState *state, const NetEvent *evt);
void app_group_on_member_left(AppState *state, const NetEvent *evt);
void app_group_on_connection_change(AppState *state, bool is_online);
ErrCode app_group_send_text(AppState *state, const DirChannel *channel, uint64_t client_nonce, StrSlice text);
ErrCode app_group_send_action(AppState *state, const DirChannel *channel, uint64_t client_nonce,
                              ProtoMsgKind kind, uint64_t parent_id, uint64_t target_message_id,
                              bool broadcast, StrSlice text);
ErrCode app_group_seal_text(AppState *state, const DirChannel *channel, StrSlice text,
                            uint8_t *out_env, size_t out_cap, size_t *out_len);
ErrCode app_group_seal_attachment(AppState *state, const DirChannel *channel, uint64_t parent_id,
                                  bool broadcast, StrSlice text, const Attachment *att,
                                  uint8_t *out_env, size_t out_cap, size_t *out_len);
ErrCode app_group_open_ex(AppState *state, const DirChannel *channel, uint64_t author_id,
                          ProtoMsgKind msg_kind, uint64_t target_message_id, ByteSlice envelope,
                          uint8_t *plain, size_t plain_cap, size_t *out_len, const char **out_fallback);
// Leave the active channel / remove a member from it (creator only; the hub decides).
void app_group_leave_active(AppState *state);
void app_group_kick(AppState *state, uint64_t user_id);

// Search (app_search.c, Part 10).
void app_search_open(AppState *state);
// The query field changed: asks the store thread (never the network).
void app_search_on_query_changed(AppState *state);
void app_search_activate(AppState *state, uint32_t hit);
bool app_search_handle_key(AppState *state, SDL_Keycode key);

// Preferences & VS Code themes (app_prefs.c, Part 11).
void app_prefs_init(AppState *state);
void app_prefs_select_preset(AppState *state, size_t preset_index);
void app_prefs_select_custom(AppState *state, size_t custom_index);
void app_prefs_import_theme_file(AppState *state, const char *path);
void app_prefs_set_zoom(AppState *state, uint32_t zoom_pct);
void app_prefs_step_zoom(AppState *state, int32_t delta_pct);
void app_prefs_set_density(AppState *state, UiDensity density);
void app_prefs_toggle_reduced_motion(AppState *state);
void app_prefs_toggle_link_unfurling(AppState *state);
void app_prefs_toggle_translate(AppState *state);
void app_prefs_set_translate_config(AppState *state, StrSlice url, StrSlice lang, bool consented);

// Part 12: Threads, Edit/Delete, Drafts, Offline Outbox, Links & Unfurling.
void app_thread_open(AppState *state, uint64_t channel_id, uint64_t root_id);
void app_thread_close(AppState *state);
void app_threads_view_open(AppState *state);
void app_edit_begin(AppState *state, uint64_t message_id);
void app_edit_begin_last_own(AppState *state);
void app_edit_cancel(AppState *state);
void app_delete_message(AppState *state, uint64_t message_id);
void app_draft_save_active(AppState *state);
bool app_channel_has_draft_or_outbox(const AppState *state, uint64_t channel_id);
void app_outbox_flush(AppState *state);
const AppUnfurlEntry *app_unfurl_lookup(const AppState *state, StrSlice url);
void app_unfurl_request(AppState *state, StrSlice url);
void app_open_link(AppState *state, StrSlice url);
void app_copy_code_block(AppState *state, StrSlice code);
void app_send_thread_input(AppState *state);

// Part 14A (app_productivity.c): pins, unreads, typing, receipts, permalinks.
void app_prod_on_net_event(AppState *state, const NetEvent *evt);
void app_prod_on_welcome(AppState *state);
void app_prod_on_disconnected(AppState *state);
// A message from `author_id` arrived in a channel: they stopped typing.
void app_prod_on_message(AppState *state, uint64_t channel_id, uint64_t author_id);
// The composer changed in the active channel (throttled TYPING send).
void app_prod_on_composer_edit(AppState *state);
void app_prod_on_own_send(AppState *state);
// Channel switch: capture the divider watermark (before marking read).
void app_prod_on_channel_switch(AppState *state, const DirChannel *channel);
// Our read cursor for a channel moved forward (mark read): sync it.
void app_prod_queue_cursor(AppState *state, uint64_t channel_id);
// Monotonic deadline for the next app_prod_tick, or -1 when none (idle).
int64_t app_prod_next_deadline_ms(const AppState *state);
// Expires typing indicators and flushes a coalesced read cursor.
void app_prod_tick(AppState *state, int64_t now_ms);
void app_prod_toggle_pin(AppState *state, uint32_t row);
void app_prod_mark_unread(AppState *state, uint32_t row);
void app_prod_copy_link(AppState *state, uint32_t row);
void app_prod_toggle_pins_panel(AppState *state);
void app_prod_pin_jump(AppState *state, uint32_t pin_row);
void app_prod_pin_unpin(AppState *state, uint32_t pin_row);
void app_prod_toggle_unreads_filter(AppState *state);
void app_prod_jump_to_unread(AppState *state);
// Alt+Shift+Up/Down: the next / previous channel with unread messages.
void app_prod_cycle_unread(AppState *state, bool is_forward);
void app_prefs_toggle_read_receipts(AppState *state);
void app_prefs_save(const AppState *state);  // Part 22.
// Opens a clack:// permalink if it names this workspace's pinned hub and a
// channel we already know. True when it was handled (opened or refused with
// a notice); false when the hub is not this workspace's.
bool app_open_permalink(AppState *state, const Permalink *link);
// True when this workspace's pinned hub is the one the permalink names.
bool app_permalink_is_ours(const AppState *state, const Permalink *link);

// Part 14B (app_productivity_b.c): Later, Reminders, Scheduled, Forward/Quote,
// Snippets, and Opt-in Message Translation.
void app_prod_save_later(AppState *state, uint32_t row);
void app_prod_bookmark_set_status(AppState *state, uint32_t index, BookmarkStatus status);
void app_prod_bookmark_remove(AppState *state, uint32_t index);
void app_prod_bookmark_jump(AppState *state, uint32_t index);
void app_prod_open_later_view(AppState *state);
void app_prod_set_later_tab(AppState *state, BookmarkStatus status);

bool app_prod_try_remind_command(AppState *state, StrSlice text);
void app_prod_open_remind_modal(AppState *state, uint32_t row);
void app_prod_remind_preset(AppState *state, uint32_t preset_index);
void app_prod_remind_submit_custom(AppState *state);
void app_prod_reminder_snooze(AppState *state, uint32_t snooze_mins);
void app_prod_reminder_complete(AppState *state, uint32_t index_or_active);
void app_prod_reminder_remove(AppState *state, uint32_t index);
void app_prod_reminder_jump(AppState *state);

void app_prod_toggle_send_later_menu(AppState *state);
void app_prod_schedule_preset(AppState *state, uint32_t preset_index);
void app_prod_open_schedule_custom(AppState *state);
void app_prod_schedule_submit_custom(AppState *state);
void app_prod_open_scheduled_view(AppState *state);
void app_prod_scheduled_cancel(AppState *state, uint32_t index);
void app_prod_scheduled_edit(AppState *state, uint32_t index);
void app_prod_scheduled_send_now(AppState *state, uint32_t index);

void app_prod_quote_message(AppState *state, uint32_t row);
void app_prod_open_forward_modal(AppState *state, uint32_t row);
void app_prod_forward_to_channel(AppState *state, uint32_t channel_index);

void app_prod_open_snippet_modal(AppState *state);
void app_prod_snippet_cycle_lang(AppState *state, int32_t delta);
void app_prod_snippet_submit(AppState *state);
const AppSnippetCacheEntry *app_prod_snippet_lookup(const AppState *state, const uint8_t *sha256);
void app_prod_snippet_request_load(AppState *state, const uint8_t *sha256, uint64_t size);
void app_prod_snippet_toggle_expand(AppState *state, uint32_t row);
void app_prod_snippet_copy(AppState *state, uint32_t row);

void app_prod_translate_message(AppState *state, uint32_t row);
void app_prod_open_translate_config(AppState *state);
void app_prod_translate_notice_confirm(AppState *state);
void app_prod_translate_dismiss(AppState *state, uint32_t row);
const AppTranslationEntry *app_prod_translation_lookup(const AppState *state, uint64_t message_id);

void app_prod_toggle_msg_menu(AppState *state, uint32_t row);

// ===========================================================================
// Part 15: presence and @groups (app_account.c)
// ===========================================================================

// A new message as the notification rules see it (after decryption).
typedef struct {
    DirChannel *channel;
    uint64_t message_id;
    uint64_t author_id;
    StrSlice body;  // Plain text; empty when it could not be decrypted.
    int64_t sent_at_ms;
    bool has_attachment;
    uint64_t parent_id;  // Thread reply: its root.
} AppIncoming;

ErrCode app_account_init(AppState *state);
void app_account_shutdown(AppState *state);
void app_account_on_welcome(AppState *state, const NetEvent *evt);
void app_account_on_disconnected(AppState *state);
void app_account_on_net_event(AppState *state, NetEvent *evt);
// Monotonic deadline of the next idle check or device-link expiry; -1 = none.
int64_t app_account_next_deadline_ms(const AppState *state);
void app_account_tick(AppState *state, int64_t now_ms);
// What others see: AWAY while idle unless DND was chosen.
ProtoPresence app_presence_effective(const AppState *state);
void app_presence_set(AppState *state, ProtoPresence presence);
void app_presence_note_input(AppState *state);
const AppUserGroup *app_group_by_name(const AppState *state, StrSlice name);
bool app_group_has_member(const AppUserGroup *group, uint64_t user_id);
// Creates (group_id 0) or replaces a group from "ana, bo"; false with a
// reason in `error` when a member is unknown or the name is invalid.
bool app_group_save(AppState *state, uint64_t group_id, StrSlice name, StrSlice members_csv, char *error,
                    size_t error_cap);
void app_group_delete(AppState *state, uint64_t group_id);

// ===========================================================================
// Part 15: account security (app_security.c)
// ===========================================================================

void app_sec_shutdown(AppState *state);
void app_sec_tick(AppState *state, int64_t now_ms);
void app_sec_on_net_event(AppState *state, NetEvent *evt);
// Refusals of a Security-tab request (password, 2FA, backup, linking).
bool app_sec_on_server_error(AppState *state, ErrCode code);
// Our own IDENTITY_KEY from the hub: decides whether this device must link.
void app_sec_on_self_identity(AppState *state, const E2eePublicBundle *bundle);
void app_sec_link_reset(AppState *state);
void app_sec_change_password(AppState *state, StrSlice old_password, StrSlice new_password, StrSlice confirm);
void app_sec_delete_account(AppState *state, StrSlice password, StrSlice typed_name);
void app_sec_totp_begin(AppState *state, StrSlice password);
void app_sec_totp_confirm(AppState *state, StrSlice typed_code);
void app_sec_totp_disable(AppState *state, StrSlice password, StrSlice typed_code);
void app_sec_totp_done(AppState *state);  // Wipes the shown secret / recovery codes.
// The sign-in 2FA prompt: 6 digits, or a recovery code.
void app_sec_totp_submit_challenge(AppState *state, StrSlice typed);
void app_sec_backup_create(AppState *state);
void app_sec_backup_restore(AppState *state, StrSlice typed_key);
void app_sec_backup_delete(AppState *state);
void app_sec_backup_done(AppState *state);  // Wipes the shown recovery key.
void app_sec_link_request(AppState *state);   // New device.
void app_sec_link_approve(AppState *state);   // Existing device: start pairing.
void app_sec_link_confirm(AppState *state);   // Existing device: the codes match.
void app_sec_link_cancel(AppState *state);
// Gives up on linking: publishes this device's own new identity (messages
// encrypted to the old one stay unreadable here).
void app_sec_identity_reset(AppState *state);
// The pending 2FA secret as a QR code (TOTP_SETUP_SCAN only).
bool app_sec_totp_qr(const AppState *state, const QrCode **out_qr);

// app_auth.c / app_e2ee.c helpers used by the security flows.
void app_auth_store_token(AppState *state, const uint8_t token[PROTO_TOKEN_BYTES]);
void app_auth_persist_session(AppState *state);
void app_auth_forget_saved_token(AppState *state);
// The hub asked this sign-in for a second factor.
void app_auth_enter_totp(AppState *state, bool is_retry);
void app_e2ee_adopt_identity(AppState *state, const E2eeIdentity *id);

// ===========================================================================
// Part 15: notifications and the Activity feed (app_notify.c)
// ===========================================================================

void app_notify_reload_keywords(AppState *state);
// Fields of the Settings tab in view (app_input.c).
uint32_t app_settings_field_count(const AppState *state);
// Notifications tab "Save": keywords and quiet hours (app_notify.c).
void app_settings_notify_submit(AppState *state);
// MODAL_STATUS (app_profile.c): emoji status, text and when it clears.
void app_status_open(AppState *state);
void app_status_submit(AppState *state);
void app_status_clear(AppState *state);
// MODAL_USER_CARD for someone (app_profile.c).
void app_user_card_open(AppState *state, uint64_t user_id);

// Notification preferences (app_prefs.c), saved at once.
typedef enum {
    APP_NOTIFY_TOGGLE_DESKTOP,
    APP_NOTIFY_TOGGLE_SOUNDS,
    APP_NOTIFY_TOGGLE_BADGE,
    APP_NOTIFY_TOGGLE_PREVIEWS,
    APP_NOTIFY_TOGGLE_QUIET,
} AppNotifyToggle;
void app_prefs_toggle_notify(AppState *state, AppNotifyToggle which);
// "HH:MM" each; false (nothing changed) when either does not parse.
bool app_prefs_set_quiet_hours(AppState *state, StrSlice start, StrSlice end);
// Comma-separated; false when a keyword is too long or there are too many.
bool app_prefs_set_keywords(AppState *state, StrSlice csv);
void app_prefs_cycle_idle_minutes(AppState *state);  // 5, 10, 15, 30, 60, never.
void app_prefs_set_dnd_until(AppState *state, uint32_t until_s);
void app_notify_on_message(AppState *state, const AppIncoming *msg);
// Part 20: record a live reaction on our own message in the Activity view.
void app_notify_on_reaction(AppState *state, uint64_t channel_id, uint64_t message_id, uint64_t actor_id,
                            StrSlice emoji);
// Opening a channel reads its mentions (badge and Activity entries).
void app_notify_on_channel_open(AppState *state, DirChannel *channel);
bool app_notify_is_dnd(const AppState *state);
// Snooze banners and sounds for `minutes` (0 resumes).
void app_notify_snooze(AppState *state, uint32_t minutes);
void app_notify_set_channel(AppState *state, uint64_t channel_id, NotifyLevel level, bool is_muted);
// Unread mentions plus unread direct messages (the Dock badge).
uint32_t app_notify_badge_count(const AppState *state);
uint32_t app_notify_unread_activity(const AppState *state);
void app_notify_open_activity(AppState *state, bool is_open);
void app_notify_open_activity_item(AppState *state, size_t index);
void app_notify_mark_all_read(AppState *state);

// Part 15 buttons (components/account_views.c): one hit kind carries the
// action and its parameter (account_action_index).
typedef enum {
    ACCT_ACT_STATUS_OPEN = 1,
    ACCT_ACT_STATUS_CLEAR_CHOICE,  // param = StatusClearChoice.
    ACCT_ACT_STATUS_CLEAR,
    ACCT_ACT_PRESENCE,             // param = ProtoPresence.
    ACCT_ACT_SNOOZE,               // param = minutes; 0 resumes.
    ACCT_ACT_CARD_MESSAGE,
    ACCT_ACT_CHANNEL_NOTIFY_OPEN,
    ACCT_ACT_CHANNEL_LEVEL,        // param = NotifyLevel.
    ACCT_ACT_CHANNEL_MUTE,
    ACCT_ACT_ACTIVITY_TOGGLE,
    ACCT_ACT_ACTIVITY_ITEM,        // param = activity index.
    ACCT_ACT_ACTIVITY_MARK_ALL,
    ACCT_ACT_NOTIFY_TOGGLE,        // param = AppNotifyToggle.
    ACCT_ACT_IDLE_CYCLE,
    ACCT_ACT_GROUP_SAVE,
    ACCT_ACT_GROUP_EDIT,           // param = group index.
    ACCT_ACT_GROUP_DELETE,         // param = group index.
    ACCT_ACT_PASSWORD_CHANGE,
    ACCT_ACT_TOTP_BEGIN,
    ACCT_ACT_TOTP_CONFIRM,
    ACCT_ACT_TOTP_DISABLE,
    ACCT_ACT_TOTP_DONE,
    ACCT_ACT_BACKUP_CREATE,
    ACCT_ACT_BACKUP_DONE,
    ACCT_ACT_BACKUP_DELETE,
    ACCT_ACT_LINK_OPEN,
    ACCT_ACT_LINK_REQUEST,
    ACCT_ACT_LINK_APPROVE,
    ACCT_ACT_LINK_CONFIRM,
    ACCT_ACT_LINK_CANCEL,
    ACCT_ACT_IDENTITY_RESET,
    ACCT_ACT_DELETE_ACCOUNT,
    ACCT_ACT_MENTION_PICK,         // param = suggestion index.
} AccountAction;

static inline uint32_t account_action_index(AccountAction action, uint32_t param) {
    return ((uint32_t)action << 16) | (param & 0xFFFFu);
}

// Runs a Part 15 button (app_input.c dispatches here).
void app_account_on_action(AppState *state, AccountAction action, uint32_t param);

// --- Part 16 (app_channels.c, app_docs.c) ---
ErrCode app_channels_init(AppState *state);
void app_channels_shutdown(AppState *state);
void app_channels_on_net_event(AppState *state, NetEvent *evt);
void app_channels_on_disconnected(AppState *state);
// A CHANNEL arrived (after the directory was updated): docs bookkeeping.
void app_channels_on_channel(AppState *state, uint64_t channel_id);
void app_channels_on_member_change(AppState *state, uint64_t channel_id);
void app_channels_on_channel_switch(AppState *state);
void app_channels_on_action(AppState *state, ChannelAction action, uint32_t param);
uint32_t app_channels_field_count(const AppState *state);
void app_channels_submit(AppState *state);
// Leaving MODAL_CHANNELS (saves a canvas being edited).
void app_channels_on_modal_close(AppState *state);
int64_t app_channels_next_deadline_ms(const AppState *state);
void app_channels_tick(AppState *state, int64_t now_ms);
// Our account is a guest (WELCOME flag): member-only actions are hidden.
bool app_is_guest(const AppState *state);
// The open channel is read-only.
bool app_active_is_archived(const AppState *state);
// Document helpers used by app_channels.c (app_docs.c).
void app_docs_open_channel(AppState *state, uint64_t channel_id);
void app_docs_reset(AppChannels *chan);
void app_docs_on_op(AppState *state, const NetEvent *evt);
void app_docs_on_sync_done(AppState *state, const NetEvent *evt);
void app_docs_fill_gaps(AppState *state);
ErrCode app_docs_create(AppState *state, ProtoDocKind kind, StrSlice title, uint32_t *out_index);
// Seals and sends one op for document doc_id (key rotation as needed).
ErrCode app_docs_send(AppState *state, uint64_t doc_id, ProtoDocKind kind, ByteSlice plain);
// Canvas editor: pushes the editor's text as ops / refreshes it from the doc.
void app_docs_canvas_commit(AppState *state);
void app_docs_canvas_load_editor(AppState *state);

// --- Part 21 (app_admin.c) ---
ErrCode app_admin_init(AppState *state);
void app_admin_shutdown(AppState *state);
// Part 22 (app_polish.c).
ErrCode app_polish_init(AppState *state);
void app_polish_shutdown(AppState *state);
void app_polish_tick(AppState *state);
void app_polish_on_action(AppState *state, PolishAction action, uint32_t param);
void app_admin_on_net_event(AppState *state, NetEvent *evt);
void app_admin_on_disconnected(AppState *state);
// Our role on this workspace (MEMBER until the hub says otherwise).
ProtoRole app_self_role(const AppState *state);
bool app_is_admin(const AppState *state);
// Shown in every channel header: the workspace can recover content, or its
// policy announcement did not verify. Never dismissible.
bool app_compliance_badge_shown(const AppState *state);
// May we post a top-level message (or a thread reply) here? Mirrors the
// hub's check so the composer can say why before the hub refuses.
bool app_may_post(const AppState *state, const DirChannel *channel, bool is_thread_reply);
void app_admin_open(AppState *state);
void app_admin_on_action(AppState *state, AdminAction action, uint32_t param);
uint32_t app_admin_field_count(const AppState *state);
void app_admin_submit(AppState *state);
// "Report" on a feed row: opens MODAL_REPORT for that message.
void app_report_open(AppState *state, uint32_t row);

// @name / #channel autocomplete in the composer (app_notify.c).
#define APP_MENTION_MAX_SUGGESTIONS 8u
typedef struct {
    uint32_t count;
    char sigil;                       // '@' or '#'.
    size_t start;                     // Byte offset of the sigil in the composer.
    char labels[APP_MENTION_MAX_SUGGESTIONS][PROTO_MAX_NAME_BYTES + 2];  // Inserted text, without sigil.
    char details[APP_MENTION_MAX_SUGGESTIONS][PROFILE_MAX_DISPLAY_NAME_BYTES + 16];
} AppMentionSuggestions;
// False when the cursor is not in an @ or # token (or it was dismissed).
bool app_mention_suggestions(const AppState *state, AppMentionSuggestions *out);
// Replaces the token with the chosen suggestion and a trailing space.
void app_mention_accept(AppState *state, uint32_t index);
// Up/Down/Tab/Enter/Esc while suggestions show; false otherwise.
bool app_mention_handle_key(AppState *state, SDL_Keycode key);
// Fills the Notifications tab's fields from the saved preferences.
void app_settings_notify_fill(AppState *state);

#endif
