#include "types/scene/input.h"

#include "types/scene/clip.h"
#include "types/scene/dim.h"
#include "types/scene/effects.h"
#include "types/scene/presentation.h"
#include "types/scene/update.h"
#include "types/wlr_scene.h"
#include "umbrielfx/render/curvature.h"
#include "umbrielfx/types/scene/input.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/addon.h>

static void destroy_input_transparency(struct wlr_addon* addon) {
  wlr_addon_finish(addon);
  free(addon);
}

static const struct wlr_addon_interface input_transparency_impl = {
    .name = "wlr_scene.input_transparency",
    .destroy = destroy_input_transparency,
};

bool wlr_scene_node_set_input_transparent(struct wlr_scene_node* node, bool transparent) {
  struct wlr_addon* addon = wlr_addon_find(&node->addons, NULL, &input_transparency_impl);
  if (transparent && addon == NULL) {
    addon = calloc(1, sizeof(*addon));
    if (addon == NULL) {
      return false;
    }
    wlr_addon_init(addon, &node->addons, NULL, &input_transparency_impl);
    scene_node_note_input(node);
  } else if (!transparent && addon != NULL) {
    destroy_input_transparency(addon);
    scene_node_note_input(node);
  }
  return true;
}

bool scene_node_input_hidden(struct wlr_scene_node* node, const struct wlr_scene_node* excluded) {
  if (scene_node_is_dim_rect(node)) {
    return true;
  }
  for (; node != NULL; node = node->parent != NULL ? &node->parent->node : NULL) {
    if (node == excluded || wlr_addon_find(&node->addons, NULL, &input_transparency_impl) != NULL) {
      return true;
    }
  }
  return false;
}

bool scene_node_map_point(
    struct wlr_scene_node* node, int lx, int ly, const pixman_region32_t* clip, double* x, double* y
) {
  if (clip != NULL && !pixman_region32_contains_point(clip, floor(*x), floor(*y), NULL)) {
    // Clipped away: the point falls through to whatever is below.
    return false;
  }

  const struct scene_presentation map = scene_presentation_transform(node);
  double rx = (*x - map.x) / map.scale_x - lx;
  double ry = (*y - map.y) / map.scale_y - ly;
  int width, height;
  scene_node_get_size(node, &width, &height);
  if (rx < 0 || ry < 0 || rx >= width || ry >= height) {
    return false;
  }
  if (map.active) {
    int cx = lx, cy = ly;
    for (struct wlr_scene_node* ancestor = node; ancestor != NULL;
         ancestor = ancestor->parent != NULL ? &ancestor->parent->node : NULL) {
      pixman_region32_t clip;
      pixman_region32_init(&clip);
      const struct scene_presentation ancestor_map = scene_presentation_transform(ancestor);
      const bool outside = scene_node_logical_clip(ancestor, cx, cy, &clip)
          && !pixman_region32_contains_point(
                               &clip, floor((*x - ancestor_map.x) / ancestor_map.scale_x),
                               floor((*y - ancestor_map.y) / ancestor_map.scale_y), NULL
          );
      pixman_region32_fini(&clip);
      if (outside) {
        return false;
      }
      cx -= ancestor->x;
      cy -= ancestor->y;
    }
  }
  *x = rx;
  *y = ry;
  return true;
}

bool scene_node_shape_accepts_point(struct wlr_scene_node* node, double x, double y) {
  if (node->type != WLR_SCENE_NODE_RECT) {
    // Borders, shadows and blurs only decorate.
    return false;
  }
  const struct wlr_scene_rect* rect = wlr_scene_rect_from_node(node);
  // The retained side of the clip also owns input.
  return rect->accepts_input
      && (wlr_box_empty(&rect->clipped_region.area)
          || wlr_box_contains_point(&rect->clipped_region.area, x, y) == rect->clipped_region.inside);
}

static size_t input_curvature_count;

bool scene_input_curved(void) { return input_curvature_count != 0; }

struct scene_input_curvature {
  struct wlr_addon addon;
  struct fx_curvature value;
};
static void input_curvature_destroy(struct wlr_addon* addon) {
  input_curvature_count--;
  struct scene_input_curvature* c = wl_container_of(addon, c, addon);
  wlr_addon_finish(addon);
  free(c);
}
static const struct wlr_addon_interface input_curvature_impl = {
    .name = "input_curvature",
    .destroy = input_curvature_destroy,
};
static struct scene_input_curvature* input_curvature_get(struct wlr_scene_node* node) {
  struct wlr_addon* addon = wlr_addon_find(&node->addons, &input_curvature_impl, &input_curvature_impl);
  if (addon == NULL) {
    return NULL;
  }
  struct scene_input_curvature* c = wl_container_of(addon, c, addon);
  return c;
}
void wlr_scene_node_set_input_curvature(struct wlr_scene_node* node, const struct fx_curvature* curvature) {
  struct scene_input_curvature* c = input_curvature_get(node);
  if (curvature == NULL || (curvature->horizontal == 0 && curvature->vertical == 0)) {
    if (c != NULL) {
      input_curvature_destroy(&c->addon);
      scene_node_note_input(node);
    }
    return;
  }
  if (c == NULL) {
    c = calloc(1, sizeof(*c));
    if (c == NULL) {
      return;
    }
    wlr_addon_init(&c->addon, &node->addons, &input_curvature_impl, &input_curvature_impl);
    input_curvature_count++;
  } else if (
      c->value.horizontal == curvature->horizontal
      && c->value.vertical == curvature->vertical
      && wlr_box_equal(&c->value.box, &curvature->box)
  ) {
    return;
  }
  c->value = *curvature;
  scene_node_note_input(node);
}
static void scene_input_to_source(struct wlr_scene_node* node, double* x, double* y) {
  struct scene_input_curvature* c = input_curvature_get(node);
  if (c != NULL) {
    fx_curvature_to_source(&c->value, x, y);
  }
}
static bool scene_input_inside_clip(struct wlr_scene_node* node, double x, double y) {
  pixman_region32_t clip;
  pixman_region32_init(&clip);
  bool inside =
      !scene_node_logical_clip(node, 0, 0, &clip) || pixman_region32_contains_point(&clip, floor(x), floor(y), NULL);
  pixman_region32_fini(&clip);
  return inside;
}
static bool scene_input_to_local(struct wlr_scene_node* node, double lx, double ly, double* x, double* y, bool clip) {
  if (!node->enabled) {
    return false;
  }
  if (node->parent != NULL && !scene_input_to_local(&node->parent->node, lx, ly, &lx, &ly, clip)) {
    return false;
  }
  const struct scene_presentation map = scene_presentation_local_transform(node);
  *x = (lx - node->x - map.x) / map.scale_x;
  *y = (ly - node->y - map.y) / map.scale_y;
  scene_input_to_source(node, x, y);
  return !clip || scene_input_inside_clip(node, *x, *y);
}
bool wlr_scene_node_to_local(struct wlr_scene_node* node, double lx, double ly, double* x, double* y) {
  return scene_input_to_local(node, lx, ly, x, y, false);
}

void wlr_scene_node_from_local(struct wlr_scene_node* node, double x, double y, double* lx, double* ly) {
  struct scene_input_curvature* c = input_curvature_get(node);
  if (c != NULL) {
    fx_curvature_to_display(&c->value, &x, &y);
  }
  const struct scene_presentation map = scene_presentation_local_transform(node);
  x = x * map.scale_x + map.x + node->x;
  y = y * map.scale_y + map.y + node->y;
  if (node->parent != NULL) {
    wlr_scene_node_from_local(&node->parent->node, x, y, lx, ly);
  } else {
    *lx = x;
    *ly = y;
  }
}

struct node_at_data {
  const struct wlr_scene_node* excluded;
  double rx, ry;
  struct wlr_scene_node* node;
};

static bool scene_node_at_local(struct wlr_scene_node* node, double rx, double ry, struct node_at_data* at_data) {
  if (scene_node_is_dim_rect(node)) {
    return false;
  }
  int width, height;
  scene_node_get_size(node, &width, &height);
  if (rx < 0 || ry < 0 || rx >= width || ry >= height) {
    return false;
  }

  if (node->type == WLR_SCENE_NODE_BUFFER) {
    struct wlr_scene_buffer* scene_buffer = wlr_scene_buffer_from_node(node);

    if (scene_buffer->point_accepts_input && !scene_buffer->point_accepts_input(scene_buffer, &rx, &ry)) {
      return false;
    }
  } else if (!scene_node_shape_accepts_point(node, rx, ry)) {
    return false;
  }

  at_data->rx = rx;
  at_data->ry = ry;
  at_data->node = node;
  return true;
}

// A casing owns its geometric band even when its material is translucent.
// Return the tree, never a client buffer: a click can focus the window without
// sending a synthetic pointer event into the glass.
static bool scene_frame_contains(struct wlr_scene_node* node, double x, double y) {
  struct scene_animation* animation = scene_animation_get(node);
  if (animation == NULL || animation->shaders[FX_SLOT_FRAME] == NULL) {
    return false;
  }
  const struct fx_animation_parameters* parameters = &animation->parameters[FX_SLOT_FRAME];
  const struct fx_uniform *outer = NULL, *inner = NULL, *material = NULL;
  for (unsigned i = 0; i < parameters->uniform_count; ++i) {
    const struct fx_uniform* uniform = &parameters->uniforms[i];
    if (strcmp(uniform->name, "umbriel_frame_outer") == 0) {
      outer = uniform;
    }
    if (strcmp(uniform->name, "umbriel_frame_inner") == 0) {
      inner = uniform;
    }
    if (strcmp(uniform->name, "umbriel_frame_data") == 0) {
      material = uniform;
    }
  }
  struct wlr_box bounds;
  if (outer == NULL || inner == NULL || material == NULL || !wlr_scene_node_effect_bounds(node, &bounds)) {
    return false;
  }
  const int expand = animation_expand(animation);
  const double width = bounds.width + 2 * expand, height = bounds.height + 2 * expand;
  double sx = x, sy = y;
  scene_input_to_source(node, &sx, &sy);
  const struct fx_uniform* boxes[] = {outer, inner};
  const double xs[] = {x, sx}, ys[] = {y, sy};
  bool inside[2];
  const float scale = parameters->scale > 0 ? parameters->scale : 1;
  for (unsigned i = 0; i < 2; ++i) {
    const float* box = boxes[i]->floats;
    const double hw = box[2] * width / 2, hh = box[3] * height / 2;
    const double radius = fmin(material->floats[i] * scale, fmin(hw, hh));
    const double qx = fabs(xs[i] - (bounds.x - expand + box[0] * width + hw)) - hw + radius;
    const double qy = fabs(ys[i] - (bounds.y - expand + box[1] * height + hh)) - hh + radius;
    inside[i] = hypot(fmax(qx, 0), fmax(qy, 0)) + fmin(fmax(qx, qy), 0) <= radius;
  }
  return inside[0] && !inside[1];
}

// Descend in stacking order, mapping the point before testing child bounds.
// A rejected curved corner continues to the sibling behind it.
static bool scene_input_at(struct wlr_scene_node* node, double x, double y, struct node_at_data* data) {
  if (!node->enabled
      || node == data->excluded
      || wlr_addon_find(&node->addons, NULL, &input_transparency_impl) != NULL) {
    return false;
  }
  const struct scene_presentation map = scene_presentation_local_transform(node);
  x = (x - node->x - map.x) / map.scale_x;
  y = (y - node->y - map.y) / map.scale_y;
  if (scene_frame_contains(node, x, y) && scene_input_inside_clip(node, x, y)) {
    data->node = node;
    data->rx = x;
    data->ry = y;
    return true;
  }
  scene_input_to_source(node, &x, &y);
  if (!scene_input_inside_clip(node, x, y)) {
    return false;
  }
  if (node->type == WLR_SCENE_NODE_TREE) {
    struct wlr_scene_node* child;
    wl_list_for_each_reverse(child, &wlr_scene_tree_from_node(node)->children, link) {
      if (scene_input_at(child, x, y, data)) {
        return true;
      }
    }
    return false;
  }
  return scene_node_at_local(node, x, y, data);
}

struct wlr_scene_node* scene_input_at_transformed(
    struct wlr_scene_node* node, double lx, double ly, double* nx, double* ny, const struct wlr_scene_node* excluded
) {
  if (scene_node_input_hidden(node, excluded)) {
    return NULL;
  }
  struct node_at_data data = {.excluded = excluded};
  if (node->parent != NULL) {
    if (!scene_input_to_local(&node->parent->node, lx, ly, &lx, &ly, true)) {
      return NULL;
    }
  }
  if (scene_input_at(node, lx, ly, &data)) {
    if (nx) {
      *nx = data.rx;
    }
    if (ny) {
      *ny = data.ry;
    }
    return data.node;
  }

  return NULL;
}
