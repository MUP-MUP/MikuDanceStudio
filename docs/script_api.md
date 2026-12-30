# Script API (Lua)

Custom MMD (MikuDanceStudio fork) embeds Lua 5.4. Run a script from
メニューバー「スクリプト > スクリプト読み込み...」. Recent scripts (5)
are listed under the same menu. Scripts are UTF-8 `.lua` files and run
on the UI thread. The full Lua standard library is available, including
`io` and `os` — scripts are local programs with the same trust level as
any other local file, so only run scripts you trust.

All application functions live in the global table `mmd`.
Model indices are 1-based, in load order. Bone/morph lookup accepts the
Japanese name or the English name. Errors abort the script and are shown
in a message box with file/line information.

## Functions

| Function | Returns | Description |
| --- | --- | --- |
| `mmd.message(text)` | — | Show a message box. |
| `mmd.frame()` | integer | Current frame. |
| `mmd.set_frame(n)` | — | Move the timeline to frame `n` (>= 0) and update poses. |
| `mmd.model_count()` | integer | Number of loaded models. |
| `mmd.model_name(i)` | string | Name of model `i` (1-based). |
| `mmd.selected_bone()` | string, integer \| nil | Selected bone name and 1-based index of the selected model, or `nil`. |
| `mmd.register_bone_key(model, bone_name [, frame])` | boolean | Register the bone's current pose as a keyframe at `frame` (default: current frame). |
| `mmd.register_morph_key(model, morph_name [, frame])` | boolean | Register the morph's current value as a keyframe at `frame` (default: current frame). |
| `mmd.selected_key_count()` | integer | Number of selected keyframes (camera mode: camera/light/shadow/gravity/accessory tracks; otherwise the selected model's bone/morph/display keys). |
| `mmd.delete_selected_keys()` | integer | Delete the selected keyframes, same as the Delete key / delete-frames button. Returns how many were selected (and deleted). Undoable with Ctrl+Z, matching the UI. |
| `mmd.export_alembic()` | — | Open the Alembic export dialog (range + file). |

## Example

See `docs/sample.lua`.

## Notes for script authors (including AI assistants)

- This document plus `docs/sample.lua` is the complete public API.
  Do not rely on undocumented internals.
- Key registration captures the *current* pose/value; move to the
  target frame with `mmd.set_frame` first if needed.
- Long-running scripts block the UI. There is no cancellation.
