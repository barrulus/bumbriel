#include "render/fx_renderer/fx_renderer.h"
#include "types/scene/output_effects.h"

#include <drm_fourcc.h>
#include <math.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_output.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_renderer.h>

// While a sprite is configured, either our presentation cursor owns the plane
// or our lock prevents the unmodified input cursor from taking it.
static void sprite_lock(struct scene_output_effects* effects, bool lock) {
  if (effects->sprite_locked != lock) {
    wlr_output_lock_software_cursors(effects->output->output, lock);
    effects->sprite_locked = lock;
  }
}

void sprite_plane_reset(struct scene_output_effects* effects, bool lock) {
  wlr_output_cursor_destroy(effects->sprite_plane);
  effects->sprite_plane = NULL;
  sprite_lock(effects, lock);
  effects->sprite_status = SPRITE_PLANE_READY;
}

static void reject_plane(struct scene_output_effects* effects) {
  sprite_plane_reset(effects, true);
  // A failed assignment damages the output. Don't trigger an endless cycle
  // of new frames retrying it. Reconsider on visibility, lock or mode changes.
  effects->sprite_status = SPRITE_PLANE_REJECTED;
}

void wlr_scene_output_cursor_plane_failed(struct wlr_scene_output* output) {
  struct scene_output_effects* effects = scene_output_effects_get(output, false);
  if (effects == NULL || effects->sprite_plane == NULL) {
    return;
  }
  if (effects->sprite_status == SPRITE_PLANE_UPLOADED) {
    sprite_plane_reset(effects, true);
    effects->sprite_status = SPRITE_PLANE_WAIT_FOR_SOFTWARE;
  } else if (effects->sprite_status == SPRITE_PLANE_RETRY) {
    // Repeated atomic rejection must not alternate failed uploads and
    // successful software frames forever.
    reject_plane(effects);
  }
}

void sprite_plane_committed(struct wlr_scene_output* output, const struct wlr_output_state* state) {
  struct scene_output_effects* effects = scene_output_effects_get(output, false);
  if (effects == NULL || effects->cursor == NULL || effects->cursor->kind != FX_EFFECT_CURSOR_SPRITE) {
    return;
  }
  if ((state->committed & WLR_OUTPUT_STATE_ENABLED) && state->enabled) {
    // Also cover an enable committed outside the normal scene build. The
    // backend may have dropped its plane while wlroots retained the cursor.
    sprite_plane_reset(effects, true);
  } else if (state->committed & WLR_OUTPUT_STATE_BUFFER) {
    if (effects->sprite_plane != NULL) {
      effects->sprite_status = SPRITE_PLANE_READY;
    } else if (effects->sprite_status == SPRITE_PLANE_WAIT_FOR_SOFTWARE) {
      effects->sprite_status = SPRITE_PLANE_RETRY;
      wlr_output_schedule_frame(output->output);
    }
  }
}

void sprite_plane_move(struct scene_output_effects* effects) {
  struct wlr_scene_output* scene = effects->output;
  if (!effects->pointer_visible || scene->output->hardware_cursor != effects->sprite_plane) {
    sprite_plane_reset(effects, true);
  } else if (!wlr_output_cursor_move(
                 effects->sprite_plane, effects->pointer_x - scene->x, effects->pointer_y - scene->y
             )) {
    reject_plane(effects);
  }
}

static bool fits_plane(struct wlr_output* output, int size) {
  if (size <= 0 || size > 1024) {
    return false;
  }
  if (output->impl->get_cursor_sizes == NULL) {
    return true;
  }
  size_t count = 0;
  const struct wlr_output_cursor_size* sizes = output->impl->get_cursor_sizes(output, &count);
  for (size_t i = 0; i < count; ++i) {
    if (size <= sizes[i].width && size <= sizes[i].height) {
      return true;
    }
  }
  return false;
}

// Keep the sprite in its normal orientation. wlroots applies output rotation,
// colour conversion and any plane padding when importing the finished image.
static struct wlr_buffer* draw_sprite(struct scene_output_effects* effects, int side, int size) {
  struct wlr_output* output = effects->output->output;
  struct fx_renderer* renderer = fx_get_renderer(output->renderer);
  const struct wlr_drm_format* format = wlr_drm_format_set_get(&renderer->render_formats, DRM_FORMAT_ARGB8888);
  if (format == NULL) {
    return NULL;
  }
  struct wlr_buffer* buffer = wlr_allocator_create_buffer(output->allocator, size, size, format);
  if (buffer == NULL) {
    return NULL;
  }
  struct render_data data = {
      .output = effects->output,
      .scale = output->scale,
      .logical = {.width = side, .height = side},
      .trans_width = size,
      .trans_height = size,
      .render_pass = wlr_renderer_begin_buffer_pass(output->renderer, buffer, NULL),
  };
  if (data.render_pass == NULL) {
    wlr_buffer_drop(buffer);
    return NULL;
  }
  pixman_region32_init_rect(&data.damage, 0, 0, size, size);
  wlr_render_pass_add_rect(
      data.render_pass,
      &(struct wlr_render_rect_options){
          .box = {.width = size, .height = size},
          .blend_mode = WLR_RENDER_BLEND_MODE_NONE,
      }
  );
  const bool drawn = render_cursor_program(effects, &data, true);
  pixman_region32_fini(&data.damage);
  if (!wlr_render_pass_submit(data.render_pass) || !drawn) {
    wlr_buffer_drop(buffer);
    return NULL;
  }
  return buffer;
}

void sprite_plane_update(struct scene_output_effects* effects, bool software) {
  if (effects->cursor == NULL || effects->cursor->kind != FX_EFFECT_CURSOR_SPRITE) {
    return;
  }
  struct wlr_output* output = effects->output->output;
  if (software
      || !effects->sprite_ready
      || effects->zoom_factor > 1.0
      || output->software_cursor_locks > (int)effects->sprite_locked
      || wlr_output_is_headless(output)
      || output->impl->set_cursor == NULL
      || output->impl->move_cursor == NULL
      || !fx_effect_shader_cacheable(effects->cursor)) {
    sprite_plane_reset(effects, true);
    return;
  }
  if (effects->plane_scale != output->scale
      || effects->plane_transform != output->transform
      || (effects->sprite_plane != NULL
          && (output->hardware_cursor != effects->sprite_plane || !effects->sprite_plane->enabled))) {
    sprite_plane_reset(effects, true);
    effects->plane_scale = output->scale;
    effects->plane_transform = output->transform;
  }
  if (effects->sprite_status == SPRITE_PLANE_REJECTED
      || effects->sprite_status == SPRITE_PLANE_WAIT_FOR_SOFTWARE
      || (effects->sprite_plane != NULL && !effects->sprite_dirty)) {
    return;
  }
  // wlroots truncates buffer coordinates to logical integers before scaling
  // them back to the plane. Round up on input to preserve the logical hotspot.
  const int side = 2 * effects->cursor_radius + 1;
  const int size = ceilf(side * output->scale);
  const int hotspot = ceilf(effects->cursor_radius * output->scale);
  if (output->scale < 1 || !fits_plane(output, size)) {
    sprite_plane_reset(effects, true);
    return;
  }
  struct wlr_buffer* buffer = draw_sprite(effects, side, size);
  if (buffer == NULL) {
    reject_plane(effects);
    return;
  }
  if (effects->sprite_plane == NULL) {
    effects->sprite_plane = wlr_output_cursor_create(output);
  }
  sprite_lock(effects, false);
  // set_buffer also succeeds for a software cursor. Check the actual owner
  // before suppressing the sprite in the scene pass.
  const bool accepted = effects->sprite_plane != NULL
      && wlr_output_cursor_set_buffer(effects->sprite_plane, buffer, hotspot, hotspot)
      && output->hardware_cursor == effects->sprite_plane
      && output->cursor_front_buffer != NULL;
  wlr_buffer_drop(buffer);
  if (!accepted) {
    reject_plane(effects);
    return;
  }
  if (effects->sprite_status != SPRITE_PLANE_RETRY) {
    effects->sprite_status = SPRITE_PLANE_UPLOADED;
  }
  effects->sprite_dirty = false;
  sprite_plane_move(effects);
}
