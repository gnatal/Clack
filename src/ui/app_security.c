// Part 15: account security from the Security settings tab and the sign-in
// screen: change password, delete account, two-factor authentication
// (TOTP), the recovery-key backup of the E2EE identity, and SAS pairing of
// a new device. Every secret here is wiped as soon as it was shown or sent.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "core/log.h"
#include "crypto/crypto.h"
#include "crypto/totp.h"
#include "ui/app.h"
#include "ui/app_internal.h"

#define APP_LINK_TIMEOUT_MS (5 * 60 * 1000)  // Matches the hub's HUB_DEVICE_LINK_TTL_MS.

static void app_sec_result(AppState *state, bool is_error, const char *text) {
    snprintf(state->sec.result, sizeof(state->sec.result), "%s", text);
    state->sec.is_result_error = is_error;
    state->needs_redraw = true;
}

static bool app_sec_require_online(AppState *state) {
    if (state->conn_status != CONN_STATUS_ONLINE) {
        app_sec_result(state, true, "Connect to the server first.");
        return false;
    }
    if (state->sec.pending != SEC_PENDING_NONE) {
        app_sec_result(state, true, "Still waiting for the server's answer.");
        return false;
    }
    return true;
}

static void app_sec_send(AppState *state, NetCommand *cmd, AppSecPending pending) {
    state->sec.pending = pending;
    state->sec.result[0] = '\0';
    app_send_command(state, cmd);
}

static void app_sec_wipe_totp(AppState *state) {
    crypto_wipe(state->sec.totp_secret, sizeof(state->sec.totp_secret));
    crypto_wipe(state->sec.totp_secret_b32, sizeof(state->sec.totp_secret_b32));
    crypto_wipe(state->sec.recovery_codes, sizeof(state->sec.recovery_codes));
    state->sec.recovery_count = 0;
    free(state->sec.qr);
    state->sec.qr = NULL;
}

void app_sec_shutdown(AppState *state) {
    app_sec_wipe_totp(state);
    app_sec_link_reset(state);
    crypto_wipe(&state->sec, sizeof(state->sec));
}

// ===========================================================================
// Password and account
// ===========================================================================

void app_sec_change_password(AppState *state, StrSlice old_password, StrSlice new_password, StrSlice confirm) {
    if (!password_is_valid(new_password)) {
        app_sec_result(state, true, "New passwords are 8 to 128 characters, without control characters.");
        return;
    }
    if (!str_equals(new_password, confirm)) {
        app_sec_result(state, true, "The two new passwords differ.");
        return;
    }
    if (!app_sec_require_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_change_password(old_password, new_password, &cmd) != ERR_OK) {
        app_sec_result(state, true, "Type your current password.");
        return;
    }
    app_sec_send(state, &cmd, SEC_PENDING_PASSWORD);
}

void app_sec_delete_account(AppState *state, StrSlice password, StrSlice typed_name) {
    // Typing the name is the "are you sure": nothing about it is secret.
    if (!str_equals(typed_name, str_from_cstr(state->config.user_name))) {
        app_sec_result(state, true, "Type your user name exactly to confirm.");
        return;
    }
    if (!app_sec_require_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_delete_account(password, &cmd) != ERR_OK) {
        app_sec_result(state, true, "Type your password.");
        return;
    }
    app_sec_send(state, &cmd, SEC_PENDING_DELETE);
}

static void app_sec_on_password_changed(AppState *state, NetEvent *evt) {
    // This device stays signed in with the new token; the hub closed the others.
    app_auth_store_token(state, evt->data.password_changed.token);
    crypto_wipe(evt->data.password_changed.token, sizeof(evt->data.password_changed.token));
    state->sec.pending = SEC_PENDING_NONE;
    app_sec_result(state, false, "Password changed. Every other device was signed out.");
}

static void app_sec_on_account_deleted(AppState *state) {
    state->sec.pending = SEC_PENDING_NONE;
    app_auth_forget_saved_token(state);
    transport_stop(&state->transport);
    app_auth_open_welcome(state, "Your account was deleted. Your messages stay with the people you sent them to.");
}

// ===========================================================================
// Two-factor authentication
// ===========================================================================

void app_sec_totp_begin(AppState *state, StrSlice password) {
    if (!app_sec_require_online(state)) {
        return;
    }
    if ((state->workspace.features & PROTO_FEATURE_TOTP) == 0) {
        app_sec_result(state, true, "This server does not offer two-factor authentication.");
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_totp(PROTO_TOTP_BEGIN, password, 0, &cmd) != ERR_OK) {
        app_sec_result(state, true, "Type your password.");
        return;
    }
    state->sec.totp_setup = TOTP_SETUP_WAITING;
    app_sec_send(state, &cmd, SEC_PENDING_TOTP);
}

void app_sec_totp_confirm(AppState *state, StrSlice typed_code) {
    uint32_t code = 0;
    if (!totp_parse_code(typed_code, &code)) {
        app_sec_result(state, true, "Type the 6-digit code your authenticator shows.");
        return;
    }
    if (!app_sec_require_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_totp(PROTO_TOTP_CONFIRM, str_from_cstr(""), code, &cmd) == ERR_OK) {
        app_sec_send(state, &cmd, SEC_PENDING_TOTP);
    }
}

void app_sec_totp_disable(AppState *state, StrSlice password, StrSlice typed_code) {
    uint32_t code = 0;
    if (!totp_parse_code(typed_code, &code)) {
        app_sec_result(state, true, "Type your password and a current 6-digit code.");
        return;
    }
    if (!app_sec_require_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_totp(PROTO_TOTP_DISABLE, password, code, &cmd) != ERR_OK) {
        app_sec_result(state, true, "Type your password.");
        return;
    }
    app_sec_send(state, &cmd, SEC_PENDING_TOTP);
}

void app_sec_totp_done(AppState *state) {
    app_sec_wipe_totp(state);
    state->sec.totp_setup = TOTP_SETUP_IDLE;
    state->needs_redraw = true;
}

bool app_sec_totp_qr(const AppState *state, const QrCode **out_qr) {
    if (state->sec.totp_setup != TOTP_SETUP_SCAN || state->sec.qr == NULL) {
        return false;
    }
    *out_qr = state->sec.qr;
    return true;
}

// The authenticator app scans otpauth://totp/<workspace>:<name>?secret=...
static void app_sec_show_secret(AppState *state, const uint8_t secret[PROTO_TOTP_SECRET_BYTES]) {
    memcpy(state->sec.totp_secret, secret, PROTO_TOTP_SECRET_BYTES);
    char uri[320];
    StrSlice issuer = str_from_cstr(state->workspace.name[0] != '\0' ? state->workspace.name : "Clack");
    ErrCode err = totp_provisioning_uri(secret, issuer, str_from_cstr(state->config.user_name), uri, sizeof(uri));
    if (err == ERR_OK) {
        err = totp_base32_encode(secret, PROTO_TOTP_SECRET_BYTES, state->sec.totp_secret_b32,
                                 sizeof(state->sec.totp_secret_b32));
    }
    QrCode *qr = (err == ERR_OK) ? calloc(1, sizeof(QrCode)) : NULL;
    if (qr != NULL && qr_encode_bytes(bytes_make((const uint8_t *)uri, strlen(uri)), qr) != ERR_OK) {
        free(qr);
        qr = NULL;
    }
    crypto_wipe(uri, sizeof(uri));
    free(state->sec.qr);
    state->sec.qr = qr;
    state->sec.totp_setup = TOTP_SETUP_SCAN;
    if (qr == NULL) {
        app_sec_result(state, true, "Could not draw the QR code: type the key below into your app instead.");
    }
}

static void app_sec_on_totp(AppState *state, NetEvent *evt) {
    state->sec.pending = SEC_PENDING_NONE;
    switch (evt->data.totp.state) {
    case PROTO_TOTP_STATE_PENDING:
        app_sec_show_secret(state, evt->data.totp.secret);
        break;
    case PROTO_TOTP_STATE_ENABLED: {
        app_sec_wipe_totp(state);
        uint8_t count = evt->data.totp.recovery_count;
        for (uint8_t i = 0; i < count && i < PROTO_TOTP_RECOVERY_CODES; i++) {
            memcpy(state->sec.recovery_codes[i], evt->data.totp.recovery_codes[i], RESET_CODE_CHARS);
            state->sec.recovery_codes[i][RESET_CODE_CHARS] = '\0';
        }
        state->sec.recovery_count = (count < PROTO_TOTP_RECOVERY_CODES) ? count : PROTO_TOTP_RECOVERY_CODES;
        state->sec.totp_setup = TOTP_SETUP_CODES;
        state->sec.account_flags |= (uint8_t)PROTO_ACCOUNT_TOTP_ENABLED;
        app_sec_result(state, false, "Two-factor authentication is on. Save these recovery codes now.");
        break;
    }
    case PROTO_TOTP_STATE_DISABLED:
        app_sec_totp_done(state);
        state->sec.account_flags &= (uint8_t)~PROTO_ACCOUNT_TOTP_ENABLED;
        app_sec_result(state, false, "Two-factor authentication is off.");
        break;
    }
    crypto_wipe(&evt->data.totp, sizeof(evt->data.totp));
}

void app_sec_totp_submit_challenge(AppState *state, StrSlice typed) {
    uint32_t code = 0;
    NetCommand cmd = {0};
    ErrCode err = ERR_INVALID_ARG;
    if (totp_parse_code(typed, &code)) {
        err = net_command_make_totp_verify(code, str_from_cstr(""), &cmd);
    } else {
        err = net_command_make_totp_verify(0, typed, &cmd);  // Normalized as a recovery code.
    }
    if (err != ERR_OK) {
        snprintf(state->modal_error, sizeof(state->modal_error), "%s",
                 "Type 6 digits, or a 20-character recovery code.");
        return;
    }
    state->modal_error[0] = '\0';
    app_send_command(state, &cmd);
}

// ===========================================================================
// Recovery-key backup of the E2EE identity
// ===========================================================================

void app_sec_backup_create(AppState *state) {
    if (!state->e2ee.has_identity || state->sec.needs_link) {
        app_sec_result(state, true, "Link this device first: it does not hold the account's keys yet.");
        return;
    }
    if (!app_sec_require_online(state)) {
        return;
    }
    dlink_recovery_key_generate(state->sec.new_recovery_key);
    uint8_t blob[DLINK_BACKUP_BYTES];
    ErrCode err = dlink_backup_seal(&state->e2ee.identity, str_from_cstr(state->sec.new_recovery_key),
                                    E2EE_KDF_INTERACTIVE, blob);
    NetCommand cmd = {0};
    if (err == ERR_OK) {
        err = net_command_make_key_backup(PROTO_KEY_BACKUP_PUT, bytes_make(blob, sizeof(blob)), &cmd);
    }
    crypto_wipe(blob, sizeof(blob));
    if (err != ERR_OK) {
        crypto_wipe(state->sec.new_recovery_key, sizeof(state->sec.new_recovery_key));
        app_sec_result(state, true, "Could not seal the backup.");
        return;
    }
    app_sec_send(state, &cmd, SEC_PENDING_BACKUP_PUT);
}

void app_sec_backup_restore(AppState *state, StrSlice typed_key) {
    if (!dlink_recovery_key_normalize(typed_key, state->sec.restore_key)) {
        app_sec_result(state, true, "A recovery key is 32 letters and digits (dashes optional).");
        return;
    }
    if (!app_sec_require_online(state)) {
        crypto_wipe(state->sec.restore_key, sizeof(state->sec.restore_key));
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_key_backup(PROTO_KEY_BACKUP_GET, (ByteSlice){0}, &cmd) == ERR_OK) {
        app_sec_send(state, &cmd, SEC_PENDING_BACKUP_GET);
    }
}

void app_sec_backup_delete(AppState *state) {
    if (!app_sec_require_online(state)) {
        return;
    }
    NetCommand cmd = {0};
    if (net_command_make_key_backup(PROTO_KEY_BACKUP_DELETE, (ByteSlice){0}, &cmd) == ERR_OK) {
        app_sec_send(state, &cmd, SEC_PENDING_NONE);
    }
}

void app_sec_backup_done(AppState *state) {
    crypto_wipe(state->sec.new_recovery_key, sizeof(state->sec.new_recovery_key));
    state->needs_redraw = true;
}

static void app_sec_restore_from(AppState *state, const NetEvent *evt) {
    E2eeIdentity id = {0};
    ErrCode err = ERR_NOT_FOUND;
    if (evt->data.key_backup.has_backup && evt->data.key_backup.blob != NULL) {
        err = dlink_backup_open(bytes_make(evt->data.key_backup.blob, evt->data.key_backup.blob_len),
                                str_from_cstr(state->sec.restore_key), &id);
    }
    crypto_wipe(state->sec.restore_key, sizeof(state->sec.restore_key));
    if (err == ERR_NOT_FOUND) {
        app_sec_result(state, true, "This account has no key backup on the server.");
    } else if (err != ERR_OK) {
        app_sec_result(state, true, "That recovery key does not open the backup.");
    } else {
        app_e2ee_adopt_identity(state, &id);
        app_sec_result(state, false, "Keys restored: this device reads your encrypted messages now.");
        if (state->modal == MODAL_DEVICE_LINK) {
            state->modal = MODAL_NONE;
        }
    }
    e2ee_identity_wipe(&id);
}

static void app_sec_on_key_backup(AppState *state, const NetEvent *evt) {
    AppSecPending pending = state->sec.pending;
    state->sec.pending = SEC_PENDING_NONE;
    if (evt->data.key_backup.has_backup) {
        state->sec.account_flags |= (uint8_t)PROTO_ACCOUNT_HAS_KEY_BACKUP;
    } else {
        state->sec.account_flags &= (uint8_t)~PROTO_ACCOUNT_HAS_KEY_BACKUP;
    }
    if (pending == SEC_PENDING_BACKUP_GET) {
        app_sec_restore_from(state, evt);
    } else if (pending == SEC_PENDING_BACKUP_PUT) {
        app_sec_result(state, false, "Backup saved. Write the recovery key down: it is shown only once.");
    } else if (!evt->data.key_backup.has_backup) {
        app_sec_result(state, false, "Key backup deleted from the server.");
    }
}

// ===========================================================================
// Device linking (documentation/protocol_v14.md section 6)
// ===========================================================================

void app_sec_link_reset(AppState *state) {
    dlink_wipe(&state->sec.link);
    crypto_wipe(state->sec.link_sas, sizeof(state->sec.link_sas));
    state->sec.link_stage = LINK_STAGE_IDLE;
    state->sec.link_deadline_ms = 0;
}

static void app_sec_link_send(AppState *state, ProtoDeviceLinkStep step, ByteSlice data) {
    NetCommand cmd = {0};
    if (net_command_make_device_link(state->sec.link.link_id, step, data, &cmd) == ERR_OK) {
        app_send_command(state, &cmd);
    }
}

static void app_sec_link_fail(AppState *state, const char *why) {
    if (state->sec.link_stage != LINK_STAGE_IDLE) {
        app_sec_link_send(state, PROTO_LINK_CANCEL, (ByteSlice){0});
    }
    app_sec_link_reset(state);
    app_sec_result(state, true, why);
}

void app_sec_link_request(AppState *state) {
    if (state->conn_status != CONN_STATUS_ONLINE || state->sec.link_stage != LINK_STAGE_IDLE) {
        return;
    }
    uint64_t link_id = 0;
    while (link_id == 0) {
        crypto_random_bytes((uint8_t *)&link_id, sizeof(link_id));
    }
    uint8_t commitment[DLINK_KEY_BYTES];
    if (dlink_request_begin(link_id, &state->sec.link, commitment) != ERR_OK) {
        app_sec_result(state, true, "Could not start linking.");
        return;
    }
    state->sec.link_stage = LINK_STAGE_REQUESTED;
    state->sec.link_deadline_ms = (int64_t)SDL_GetTicks() + APP_LINK_TIMEOUT_MS;
    app_sec_link_send(state, PROTO_LINK_REQUEST, bytes_make(commitment, sizeof(commitment)));
    app_sec_result(state, false, "Open Clack on a device that is already signed in to approve this one.");
}

void app_sec_link_approve(AppState *state) {
    if (state->sec.link_stage != LINK_STAGE_PROMPT) {
        return;
    }
    if (state->sec.needs_link || !state->e2ee.has_identity) {
        app_sec_link_fail(state, "This device does not hold the account's keys either.");
        return;
    }
    uint8_t commitment[DLINK_KEY_BYTES];
    memcpy(commitment, state->sec.link.commitment, sizeof(commitment));
    uint64_t link_id = state->sec.link.link_id;
    uint8_t pk[DLINK_KEY_BYTES];
    if (dlink_offer_begin(link_id, commitment, &state->sec.link, pk) != ERR_OK) {
        app_sec_link_fail(state, "Could not start linking.");
        return;
    }
    state->sec.link_stage = LINK_STAGE_OFFERED;
    app_sec_link_send(state, PROTO_LINK_OFFER, bytes_make(pk, sizeof(pk)));
}

// Existing device, after comparing the six digits on both screens.
void app_sec_link_confirm(AppState *state) {
    if (state->sec.link_stage != LINK_STAGE_COMPARE || state->sec.link.is_requester) {
        return;
    }
    uint8_t payload[DLINK_PAYLOAD_BYTES];
    if (dlink_seal_identity(&state->sec.link, &state->e2ee.identity, payload) != ERR_OK) {
        app_sec_link_fail(state, "Could not seal the keys.");
        return;
    }
    app_sec_link_send(state, PROTO_LINK_PAYLOAD, bytes_make(payload, sizeof(payload)));
    crypto_wipe(payload, sizeof(payload));
    app_sec_link_reset(state);
    state->sec.link_stage = LINK_STAGE_SENT;
    state->sec.link_deadline_ms = (int64_t)SDL_GetTicks() + 5000;  // Shows "Done" briefly.
}

void app_sec_link_cancel(AppState *state) {
    if (state->sec.link_stage == LINK_STAGE_SENT) {
        app_sec_link_reset(state);
    } else {
        app_sec_link_fail(state, "Linking cancelled.");
    }
    if (state->modal == MODAL_DEVICE_LINK && !state->sec.needs_link) {
        state->modal = MODAL_NONE;
    }
}

void app_sec_identity_reset(AppState *state) {
    state->sec.needs_link = false;
    state->sec.is_identity_deferred = false;
    app_e2ee_publish_identity(state);
    app_notice(state, "This device now uses its own encryption keys. Older encrypted messages stay unreadable here.");
    if (state->modal == MODAL_DEVICE_LINK) {
        state->modal = MODAL_NONE;
    }
}

static void app_sec_link_show_sas(AppState *state) {
    dlink_sas_format(&state->sec.link, state->sec.link_sas);
    state->sec.link_stage = LINK_STAGE_COMPARE;
    state->modal = MODAL_DEVICE_LINK;
}

static void app_sec_link_on_request(AppState *state, const NetEvent *evt) {
    if (state->sec.link_stage != LINK_STAGE_IDLE || evt->data.device_link.data_len != DLINK_KEY_BYTES) {
        return;  // Busy with another pairing: the hub times this one out.
    }
    dlink_wipe(&state->sec.link);
    state->sec.link.link_id = evt->data.device_link.link_id;
    memcpy(state->sec.link.commitment, evt->data.device_link.data, DLINK_KEY_BYTES);
    state->sec.link_stage = LINK_STAGE_PROMPT;
    state->sec.link_deadline_ms = (int64_t)SDL_GetTicks() + APP_LINK_TIMEOUT_MS;
    if (state->modal == MODAL_NONE) {
        state->modal = MODAL_DEVICE_LINK;
    }
    app_notice(state, "A new device wants to sign in as you. Approve it only if it is yours.");
}

static void app_sec_link_on_payload(AppState *state, const NetEvent *evt) {
    E2eeIdentity id = {0};
    ErrCode err = dlink_open_identity(&state->sec.link,
                                      bytes_make(evt->data.device_link.data, evt->data.device_link.data_len), &id);
    app_sec_link_reset(state);
    if (err != ERR_OK) {
        app_sec_result(state, true, "The keys did not arrive intact. Try linking again.");
        return;
    }
    app_e2ee_adopt_identity(state, &id);
    e2ee_identity_wipe(&id);
    if (state->modal == MODAL_DEVICE_LINK) {
        state->modal = MODAL_NONE;
    }
    app_notice(state, "This device is linked: it reads your encrypted messages now.");
}

static void app_sec_link_step(AppState *state, const NetEvent *evt) {
    ByteSlice data = bytes_make(evt->data.device_link.data, evt->data.device_link.data_len);
    switch (evt->data.device_link.step) {
    case PROTO_LINK_REQUEST:
        app_sec_link_on_request(state, evt);
        break;
    case PROTO_LINK_OFFER: {
        uint8_t pk[DLINK_KEY_BYTES];
        if (state->sec.link_stage != LINK_STAGE_REQUESTED || data.len != DLINK_KEY_BYTES ||
            dlink_on_offer(&state->sec.link, data.ptr, pk) != ERR_OK) {
            app_sec_link_fail(state, "Linking failed.");
            return;
        }
        app_sec_link_send(state, PROTO_LINK_REVEAL, bytes_make(pk, sizeof(pk)));
        app_sec_link_show_sas(state);
        break;
    }
    case PROTO_LINK_REVEAL:
        if (state->sec.link_stage != LINK_STAGE_OFFERED || data.len != DLINK_KEY_BYTES ||
            dlink_on_reveal(&state->sec.link, data.ptr) != ERR_OK) {
            // A key that does not match its commitment: someone in the middle.
            app_sec_link_fail(state, "Linking stopped: the new device's key did not match. Nothing was sent.");
            return;
        }
        app_sec_link_show_sas(state);
        break;
    case PROTO_LINK_PAYLOAD:
        if (state->sec.link_stage == LINK_STAGE_COMPARE && state->sec.link.is_requester) {
            app_sec_link_on_payload(state, evt);
        }
        break;
    case PROTO_LINK_CANCEL:
        app_sec_link_reset(state);
        app_sec_result(state, true, "Linking was cancelled on the other device.");
        break;
    }
}

static void app_sec_on_device_link(AppState *state, const NetEvent *evt) {
    bool is_ours = state->sec.link_stage != LINK_STAGE_IDLE &&
                   evt->data.device_link.link_id == state->sec.link.link_id;
    if (evt->data.device_link.step != PROTO_LINK_REQUEST && !is_ours) {
        return;  // Another pairing, or one we already gave up.
    }
    app_sec_link_step(state, evt);
}

// Our account's published key. Equal to ours: nothing to do. Different:
// another device published first, so this one must link (or restore).
void app_sec_on_self_identity(AppState *state, const E2eePublicBundle *bundle) {
    if (!state->sec.is_identity_deferred && !state->sec.needs_link) {
        return;
    }
    state->sec.is_identity_deferred = false;
    bool is_same = state->e2ee.has_identity &&
                   memcmp(bundle->ed25519_pk, state->e2ee.identity.pub.ed25519_pk, E2EE_ED25519_PK_BYTES) == 0 &&
                   memcmp(bundle->x25519_pk, state->e2ee.identity.pub.x25519_pk, E2EE_X25519_PK_BYTES) == 0;
    state->sec.needs_link = !is_same;
    if (state->sec.needs_link && state->modal == MODAL_NONE) {
        app_modal_open(state, MODAL_DEVICE_LINK);
    }
}

// ===========================================================================
// Events, errors, timers
// ===========================================================================

void app_sec_on_net_event(AppState *state, NetEvent *evt) {
    switch (evt->type) {
    case NET_EVT_PASSWORD_CHANGED:
        app_sec_on_password_changed(state, evt);
        break;
    case NET_EVT_ACCOUNT_DELETED:
        app_sec_on_account_deleted(state);
        break;
    case NET_EVT_TOTP:
        app_sec_on_totp(state, evt);
        break;
    case NET_EVT_TOTP_CHALLENGE:
        app_auth_enter_totp(state, evt->data.totp_challenge.is_retry);
        break;
    case NET_EVT_KEY_BACKUP:
        app_sec_on_key_backup(state, evt);
        break;
    case NET_EVT_DEVICE_LINK:
        app_sec_on_device_link(state, evt);
        break;
    default:
        break;
    }
}

static const char *app_sec_refusal_text(AppSecPending pending, ErrCode code) {
    switch (code) {
    case ERR_AUTH_FAILED:
        return (pending == SEC_PENDING_TOTP) ? "Wrong password or code." : "Wrong password.";
    case ERR_RATE_LIMITED: return "Too many attempts. Wait a few minutes, then try again.";
    case ERR_BUSY:         return "The server is busy with another request from you. Try again.";
    case ERR_FORBIDDEN:
        return (pending == SEC_PENDING_TOTP) ? "Two-factor authentication is not available, or already on."
                                             : "The server refused the request.";
    default:               return NULL;
    }
}

bool app_sec_on_server_error(AppState *state, ErrCode code) {
    if (state->sec.link_stage == LINK_STAGE_REQUESTED && (code == ERR_PEER_OFFLINE || code == ERR_BUSY)) {
        app_sec_link_reset(state);
        app_sec_result(state, true, (code == ERR_PEER_OFFLINE)
                                        ? "None of your other devices is online. Open Clack there, then try again."
                                        : "Another link is in progress. Try again in a moment.");
        return true;
    }
    if (state->sec.pending == SEC_PENDING_NONE) {
        return false;
    }
    const char *text = app_sec_refusal_text(state->sec.pending, code);
    if (text == NULL) {
        return false;
    }
    if (state->sec.pending == SEC_PENDING_TOTP && state->sec.totp_setup == TOTP_SETUP_WAITING) {
        state->sec.totp_setup = TOTP_SETUP_IDLE;
    }
    if (state->sec.pending == SEC_PENDING_BACKUP_PUT) {
        crypto_wipe(state->sec.new_recovery_key, sizeof(state->sec.new_recovery_key));
    }
    crypto_wipe(state->sec.restore_key, sizeof(state->sec.restore_key));
    state->sec.pending = SEC_PENDING_NONE;
    app_sec_result(state, true, text);
    return true;
}

void app_sec_tick(AppState *state, int64_t now_ms) {
    if (state->sec.link_stage == LINK_STAGE_IDLE || now_ms < state->sec.link_deadline_ms) {
        return;
    }
    if (state->sec.link_stage == LINK_STAGE_SENT) {
        app_sec_link_reset(state);
        if (state->modal == MODAL_DEVICE_LINK) {
            state->modal = MODAL_NONE;
        }
    } else {
        app_sec_link_fail(state, "Linking timed out.");
    }
    state->needs_redraw = true;
}
