-- Sample script for Custom MMD (Lua 5.4). See docs/script_api.md.
local lines = {}
lines[#lines + 1] = "current frame: " .. mmd.frame()
lines[#lines + 1] = "models: " .. mmd.model_count()
for i = 1, mmd.model_count() do
  lines[#lines + 1] = ("  %d: %s"):format(i, mmd.model_name(i))
end
local bone, index = mmd.selected_bone()
if bone then
  lines[#lines + 1] = ("selected bone: %s (#%d)"):format(bone, index)
  -- Register the selected bone's current pose at the current frame:
  -- mmd.register_bone_key(1, bone)
end
mmd.message(table.concat(lines, "\n"))
