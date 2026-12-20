# `src/ui/components/widgets/` Notes

Small controls reused by other components.

## `avatar.c`
- `static StrSlice avatar_initial(const DirUser *user, Arena *frame) {` — The @name is validated ASCII, so its first byte is a whole character.
- `box.image.imageData = texture;` — Already circle-masked (alpha).

## `avatar.h`
- `void avatar_view(const AppState *state, const DirUser *user, float size, bool is_large, Arena...` — A user's avatar as a circle of `size` points: their picture once loaded, else the first letter of their @name on a color derived from their id (stable, so people stay recognizable while pictures load). `user` may be NULL (unknown author). is_large picks the 256 px rendition.
- `void *avatar_texture(const AppState *state, const DirUser *user, bool is_large);` — The picture to show for `user`, or NULL while it is not loaded.
- `void avatar_hero_view(const AppState *state, const DirUser *user, float size, Arena *frame);` — The profile panel's portrait: a rounded square of the 256 px rendition, or the same initial-on-colour fallback as avatar_view in the title font (fonts are fixed sizes, so the letter does not scale with the square).

## `icon.h`
- `void icon_view(UiIconKind kind, float side, Clay_Color color, Arena *frame);` — A side x side vector icon (render.h draws it). Allocates its payload from `frame`; draws nothing when the frame arena is full.
- `void icon_button(Clay_ElementId id, UiIconKind kind, float diameter, bool is_primary, Arena *...` — A round button holding an icon. `id` is used for hit testing; is_primary picks the accent color, otherwise a quiet translucent disc.
- `typedef struct {` — A bare icon control for panels and headers (no filled button): the icon, optional short text after it (a count, or a word like "Invite"), a hover highlight, and a tooltip naming the action while the pointer is over it. Strings must live until the frame is drawn (literals or frame arena).
- `StrSlice text;` — Shown next to the icon; may be empty.
- `StrSlice tooltip;` — Shown on hover; may be empty.
- `bool is_active;` — Toggled on / panel open.
- `bool is_tip_above;` — For controls at the bottom of the window.

## `media_controls.c`
- `static void media_controls_track(Clay_ElementId id, float fraction, bool is_active) {` — The track, the played part, and a knob at the current position. The knob floats so the bar's size never depends on it; it lets clicks through to the bar, which owns the hit id.
- `position = duration;` — The bar stays full once it has played through.

## `media_controls.h`
- `typedef struct {` — Player controls shared by the feed's attachment bar and the full-window viewer: a round play/pause button, a progress bar that seeks where it is clicked, and the time. Read-only on AppState.
- `Clay_ElementId play;` — The play/pause button.
- `Clay_ElementId scrub;` — The whole progress bar (hit fraction = seek target).
- `bool media_controls_is_running(const AppState *state, const Attachment *att);` — True while `att` is the attachment playing and it is not paused or over.
- `void media_controls_layout(const AppState *state, const Attachment *att, const MediaControlsI...` — `status` replaces the time while the file is not ready ("Downloading 40%").
- `void media_controls_play_disc(float diameter, bool is_hovered, Arena *frame);` — A dark disc with a play triangle, centred on a video picture.
