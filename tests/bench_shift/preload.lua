-- Move the player to the last column of the center submap and clear the tiles on both sides of
-- the submap border, so every step east or west crosses the border and shifts the map.
game.add_hook("on_game_load", function()
  local you = gapi.get_avatar()
  local here = gapi.get_map()
  local p = you:get_pos_ms()
  local edge = math.floor(here:get_map_size_in_submaps() / 2) * 12 + 11
  local dirt = TerId.new("t_dirt"):int_id()
  local no_furn = FurnId.new("f_null"):int_id()
  for _, x in ipairs({ edge, edge + 1 }) do
    local q = TripointBubMs.new(x, p.y, p.z)
    here:set_ter_at(q, dirt)
    here:set_furn_at(q, no_furn)
  end
  you:set_pos_ms(TripointBubMs.new(edge, p.y, p.z))
  gdebug.log_info("bench_shift: moved from x " .. p.x .. " to x " .. edge)
end)
