#ifndef TYPES_SCENE_OUTPUT_EFFECTS_H
#define TYPES_SCENE_OUTPUT_EFFECTS_H

#include "render/fx_renderer/effect.h"
#include "types/scene/render.h"

struct scene_cursor_image {
  struct fx_cursor_image image;
  struct wl_listener renderer_destroy;
  uint64_t serial, wait_point;
  struct wlr_fbox src_box;
  enum wl_output_transform transform;
};

struct scene_output_effects {
  struct wlr_addon addon;
  struct wlr_scene_output* output;
  struct wl_listener destroy;
  bool in_capture;
  bool capture_was_pending;
  float audio[FX_AUDIO_VALUES];
  struct fx_effect_shader* screen;
  struct fx_animation_parameters screen_parameters;
  struct fx_animation_history screen_history;
  struct fx_effect_shader* cursor;
  struct fx_animation_parameters cursor_parameters;
  struct fx_animation_history cursor_history;
  struct scene_cursor_image cursor_image;
  // The input cursor remains the source for client changes and clean captures.
  struct wlr_output_cursor* sprite_plane;
  bool sprite_locked, sprite_dirty;
  enum {
    SPRITE_PLANE_READY,             // eligible or already committed
    SPRITE_PLANE_UPLOADED,          // awaiting the first commit of a new image
    SPRITE_PLANE_WAIT_FOR_SOFTWARE, // require one successful software frame
    SPRITE_PLANE_RETRY,             // one remaining attempt until hardware commits
    SPRITE_PLANE_REJECTED,          // wait for a visibility, policy or geometry change
  } sprite_status;
  float plane_scale;
  enum wl_output_transform plane_transform;
  int cursor_radius;
  bool sprite_ready; // valid live source this frame, never a retained trail image
  uint64_t motion_time;
  unsigned motion_count;
  struct {
    double x, y;
    uint64_t time;
  } motion[64];
  double pointer_x, pointer_y; // layout coordinates
  bool pointer_visible;        // shown and inside the output
  // Built-in magnifier, drawn last; inactive while zoom_factor <= 1.
  struct fx_effect_shader* zoom;
  struct fx_animation_history zoom_history;
  double zoom_factor;
  double zoom_u, zoom_v; // normalized over the output
};

struct scene_output_effects* scene_output_effects_get(struct wlr_scene_output* output, bool create);

void scene_reset_capture_histories(struct wlr_scene* scene, struct wlr_output* output);

struct wlr_box output_effects_cursor_box(const struct scene_output_effects* effects, int width, int height);

void output_effects_update_cursor_image(struct scene_output_effects* effects, bool software);

void sprite_plane_reset(struct scene_output_effects* effects, bool lock);
void sprite_plane_committed(struct wlr_scene_output* output, const struct wlr_output_state* state);
void sprite_plane_move(struct scene_output_effects* effects);
void sprite_plane_update(struct scene_output_effects* effects, bool software);
bool render_cursor_program(struct scene_output_effects* effects, const struct render_data* data, bool plane);

bool output_effects_active(const struct scene_output_effects* effects);

// Marks which effects draw in this frame's render list: persistent slots (and output effects) set
// `persistent_visible`, bounded transient slots set `transient_effects`. Returns whether an in-place slot is visible,
// the only thing that makes a pending capture differ from the display.
bool scene_entries_classify_effects(
    struct render_data* data, const struct scene_output_effects* output_effects, bool capture_pending
);
void render_output_effects(struct scene_output_effects* effects, const struct render_data* data);

// Draws either the replacement sprite or the normal software cursor, never both.
void render_output_cursors(struct scene_output_effects* effects, const struct render_data* data);

// Magnifies what the target holds, software cursors included.
void render_output_zoom(struct scene_output_effects* effects, const struct render_data* data);

void output_effects_release_capture(struct wlr_scene_output* scene_output);

#endif
