-- Methods that all scripts share. `require` this file for them.

---Shows a message only if the character is the avatar.
---@param opts { text: string, kind: MsgType? } The kind is neutral if left out.
function Character:tell(opts)
  if self:is_avatar() then gapi.add_msg(opts.kind or MsgType.neutral, opts.text) end
end

---The name of one item, with what is special about it.
---@return string
function Item:full_name() return self:tname(1, true, 0) end

---Hurts one body part and returns the damage that got through the armor.
---@param opts { source: Creature?, part: BodyPartTypeIntId, type: DamageType, amount: number }
---@return integer
function Creature:hurt_part(opts)
  local damage = DamageInstance.new(opts.type, opts.amount, 0, 1, 1)
  return self:deal_damage(opts.source, opts.part, damage):total_damage()
end
