-- Delete the currently selected keyframes. See docs/script_api.md.
local count = mmd.delete_selected_keys()
mmd.message(count .. " keyframe(s) deleted.")
