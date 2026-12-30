# Workspace Overview

The workspace overview displays every workspace and lets you navigate, focus, close, and move windows. To pick any window from one flat grid instead, use the [spread overview](spread-overview.md).

![The workspace overview showing the windows of each workspace](assets/workspaces-overview.webp)

## Settings and behavior

```toml
[overview]
zoom = 0.5
scroll_factor_horizontal = 1.0
scroll_factor_vertical = 1.0
background_blur = true
workspace_wallpaper = true
shortcuts = true
titles = true
close_buttons = true
shortcut_keys = "1234567890"
right_button_pan = false
```

| Key                        | Default        | Description                                                  |
| -------------------------- | -------------- | ------------------------------------------------------------ |
| `zoom`                     | `0.5`          | Workspace preview scale from 0.1 to 0.75.                    |
| `scroll_factor_horizontal` | `1.0`          | Horizontal gesture and wheel sensitivity.                    |
| `scroll_factor_vertical`   | `1.0`          | Vertical gesture and wheel sensitivity.                      |
| `background_blur`          | `true`         | Blur the desktop behind the overview.                        |
| `workspace_wallpaper`      | `true`         | Show each output's background inside its workspace previews. |
| `shortcuts`                | `true`         | Show and accept keyboard shortcut badges.                    |
| `titles`                   | `true`         | Show each window's title along the bottom of its card.       |
| `close_buttons`            | `true`         | Show a close button on each card.                            |
| `shortcut_keys`            | `"1234567890"` | Preferred keys for shortcut badges.                          |
| `right_button_pan`         | `false`        | Also navigate the overview with a right-button drag.         |

Background blur uses `[appearance.blur]`. Workspace previews cast a shadow according to `[appearance.shadow]`, colored by `colors.overview.shadow` (falling back to `colors.shadow` when omitted). Preview backgrounds use `colors.overview.workspace_background` when wallpaper mirroring is disabled or no background surface is available.

Every key except `zoom`, the two scroll factors, and `right_button_pan` also applies to the [spread overview](spread-overview.md#settings), which has its own `[overview.spread]` table.

### Window switcher

Hold `Alt` and press `Tab` to step forward, or `Shift+Tab` to step backward. Release `Alt` to focus the selected window. Press `Escape` to cancel. For a switcher that stays open, use `umbriel msg window-switcher-cycle` and press `Enter` to select.

The switcher uses icons provided by windows. If a window supplies only a name or application ID, Umbriel can look up its themed icon through an optional `umbriel-app-icon` executable on `PATH`. Without it, those windows show a generic icon.

The `window-switcher-cycle` and `window-switcher-hold` [actions](actions.md#overview) accept a scope and `reverse` in either order. `all` includes every window, `output` limits the list to the invoking output, `workspace` includes the active workspace on each output, and `current` includes only the invoking output's active workspace. Omit the scope to use the settings below. Add `reverse` to step backward instead of forward.

```toml
[overview.switcher]
style = "carousel" # carousel, grid, compact or icons
mru = false # Order windows by most recent focus.
show_caption = true # Show the selected window's title.
show_count = true # Show the position in the list.
show_app_icon = true
colorize_icons = false # Tint application icons.
show_all_outputs = true
current_workspace_only = false # Limit each included output to its active workspace.
```

### Open and navigate

Press `Mod+O` by default, or use an [overview action](actions.md#overview). Opening the overview temporarily hides scratchpads and pinned windows.

- Click a window to focus it and close the overview.
- Click a card's close button, or middle-click the card, to close the window.
- Drag a window to move it to another workspace.
- Use the wheel to navigate vertically and Shift+wheel horizontally.
- Hold the middle button to pan the filmstrip across the workspace axis and step workspace rows along it.
- With `right_button_pan = true`, hold the right button and drag to navigate the same way.
- Use a four-finger swipe up to open the overview and down to close it, or bind other directions in [touchpad gestures](input.md#touchpad-gestures).

Two-finger scrolling and three-finger swipes navigate continuously. Movement along the output's [workspace axis](workspaces-configuration.md#workspace-axis) moves between workspaces. Movement across it pans a scrolling workspace preview. Dwindle and Master layouts have no strip to pan.

While dragging a card, use either mouse wheel, Shift+wheel or two-finger scrolling to move the previews under the pointer. Along the workspace axis, each wheel step moves one workspace. Across it, each step reveals the next column position in the scrolling workspace under the card. Hold the pointer near a screen edge for [automatic scrolling](pointer-and-focus.md#drag-edge-scroll). At a corner both directions can scroll together.

Scrolling keeps focus and the active workspace unchanged. Release to drop the card at the new location and activate its destination, or press Escape to cancel.

Touchpad `natural_scroll` controls gesture direction. The horizontal and vertical overview factors adjust gesture distance and wheel sensitivity without changing application scrolling.

#### Which window actions act on

One card carries the full focused-border color while the overview is open. It is the target for focus, close, and other window actions. Each other workspace keeps a fainter marker showing which card will receive focus when selected.

The current output follows the cursor. Output-changing actions move the cursor to their destination as usual.

#### Keyboard shortcuts

Normal `[keybinds]` remain active in the overview. Directional focus actions select neighboring cards, and workspace or output actions keep their normal fallback behavior.

Shortcut badges provide direct, unmodified key sequences for visible window cards. When there are more cards than keys, Umbriel creates multi-key labels. Backspace removes the last key from a pending sequence. Escape clears the sequence first and closes the overview when no sequence is pending.

Set `shortcuts = false` to disable badges. A normal keybind takes precedence over a badge. `shortcut_keys` must contain at least two unique printable ASCII characters.

If your shell supports typing to search, an unbound letter or number starts a search. Window badges take precedence, so a digit that labels a window still selects it.

### 3D carousel

Use the carousel to browse live workspace faces around a 3D ring:

```toml
[overview.carousel]
enabled = true
scale = 0.65
max_elevation = 85
backdrop = true
```

Open it with the normal workspace overview action (`Mod+O` by default). The spread overview remains available separately. Set `enabled = false` to return to the flat workspace overview.

- Scroll or press an unmodified arrow key to rotate between workspaces. Navigation wraps at either end, independently of `cyclic_workspaces`. Two-finger scrolling and three-finger swipes rotate continuously along either axis.
- Left-drag to rotate horizontally and tilt vertically. Vertical dragging moves 0.4° per logical pixel, so a 200-pixel drag reaches an 80° tilt regardless of screen height. The camera stays at the angle you release it, and moving the pointer without dragging leaves it still. `max_elevation` sets the maximum tilt in degrees (0–85, default 85); zero disables tilt.
- Right-drag to pan the camera. Drags can start on a window or the backdrop; releasing a drag does not activate a window.
- Hold Ctrl and scroll vertically to zoom between 0.25× and 3× the resting size. Zoom, tilt, and pan reset on each entry. `scale` sets the resting face size (0.1–0.9).
- Click a window to enter its workspace and focus it. Click face background to restore that workspace's remembered focus. Clicking outside the faces leaves the carousel open. Enter accepts the current workspace; Escape closes it.
- Middle-click a window, or use its close button, to close it. Shortcut badges and configured window actions remain available.

Each output has its own carousel and camera. A face expands to contain its workspace's windows, including columns beyond the screen's current scroll position. The ring leaves a gap between faces even when their widths match; smaller workspaces retain extra space around them. The camera fits the widest or tallest workspace; Ctrl-scroll adjusts that fitted view. Both sides of each face remain visible when exposed by rotation or tilt, with nearer faces covering those behind them.

`backdrop = true` draws a static starfield behind the faces; disabling it uses the normal overview background. Wallpaper, window content, and decorations remain live. The selected workspace returns to its native size and scroll position as the overview closes. Rotation and zoom share the return timing. With a spring overview curve, the carousel return uses a smooth ease-in/ease-out over `animation.overview.duration_ms` instead; other configured overview curves are preserved.

The carousel is a workspace selector. Use the flat overview to drag windows between workspaces or pan an overflowing layout strip.

### Move windows

Drag a window onto another workspace preview to move it. In a dynamic workspace list, dropping into a gap creates a workspace at that position. Static workspace inventories accept drops only onto existing previews.

The destination layout shows an insertion preview before the drop. Empty dynamic workspaces may disappear immediately after their last window is moved or closed.

### Appearance

Overview cards reuse each window's borders, corner radius, opacity, blur, and color presentation. Shortcut badges use `colors.overview.badge`. Close buttons match the title-bar close button: its size, corner radius, glyph and `button_glyph` visibility, background setting, hover and press tint, and colors (`colors.title_bar.close`, `close_glyph`, and `close_glyph_hover`). Title pills use `colors.background` and `colors.text_primary` with the title-bar font.

Configure overview colors under [`[colors.overview]`](appearance.md#overview-colors).
