-- Examine action of cash machines.

local common = require("lua/examine_common")
local ask_amount = common.ask_amount

local activity_atm = ActivityTypeId.new("ACT_ATM")
local item_card = ItypeId.new("cash_card")
local item_bundle = ItypeId.new("money_bundle")

local card_price = 1000

---Where the cursor of the menu was last.
local last_row = 0

---@param id ItypeId
---@return Item[]
function Character:find_carried(id)
  return self:items_with(function(item) return item:get_type() == id end)
end

---@return integer cents
local bundle_value = function() return math.floor(gapi.create_item(item_bundle, -1):price(false)) end

---Takes the time that the machine needs and prints a statement.
---@param opts { turns: integer }
---@return boolean done
function Character:finish_banking(opts)
  local text = self.cash < 0 and locale.gettext("Your debt is now %s.") or locale.gettext("Your account now holds %s.")
  gapi.add_msg(MsgType.info, string.format(text, gapi.format_money(self.cash)))
  self:mod_moves(-opts.turns)
  return true
end

---Asks for an amount up to `max`. Nil if the player wants none.
---@param text string
---@param max integer
---@return integer?
local prompt = function(text, max)
  local amount = math.max(0, math.min(ask_amount(string.format(text, max), max), max))
  return amount > 0 and amount or nil
end

---The card to put money on: one from the inventory, or else the wielded one.
---@return Item?
function Character:find_cash_card()
  for _, item in ipairs(self:outer_items()) do
    if item:get_type() == item_card and self:get_item_position(item) >= 0 then return item end
  end
  for _, card in ipairs(self:find_carried(item_card)) do
    if self:is_wielding(card) then return card end
  end
end

---@param into Item? The card that takes the money, if this goes on from the last turn.
---@return boolean done
function Character:combine_cards(into)
  into = into or self:find_cash_card()
  if not into or into:get_type() ~= item_card then return false end
  for _, card in ipairs(self:outer_items()) do
    if card ~= into and card.charges > 0 and card:get_type() == item_card then
      if self:get_moves() < 0 then
        self:assign_lua_activity({ type = activity_atm, duration = TimeDuration.from_turns(0), targets = { into } })
        break
      end
      into.charges = into.charges + card.charges
      card.charges = 0
      self:mod_moves(-10)
    end
  end
  return true
end

---What the menu entries do. Each returns whether the player is done with the machine.
---@type table<string, fun(user: Character): boolean>
local actions = {
  buy_card = function(user)
    local question =
      locale.gettext("This will automatically deduct $10.00 from your bank account.  Continue?")
    if not gapi.query_yn(question) then return false end
    local card = gapi.create_item(item_card, -1)
    card.charges = 0
    user:add_item(card)
    user.cash = user.cash - card_price
    return user:finish_banking({ turns = 10 })
  end,

  withdraw_cash = function(user)
    local value = bundle_value()
    local max = user.cash // value
    local text = locale.vgettext(
      "Withdraw how much?  Max: %d bundles.  (0 to cancel) ",
      "Withdraw how much?  Max: %d bundles.  (0 to cancel) ",
      max
    )
    local amount = prompt(text, max)
    if not amount then return false end
    for _ = 1, amount do
      user:add_item(gapi.create_item(item_bundle, -1))
    end
    user.cash = user.cash - amount * value
    return user:finish_banking({ turns = 10 })
  end,

  deposit_cash = function(user)
    local max = user:charges_of(item_bundle)
    local text = locale.vgettext(
      "Deposit how many bundles?  Max: %d bundles.  (0 to cancel) ",
      "Deposit how many bundles?  Max: %d bundles.  (0 to cancel) ",
      max
    )
    local amount = prompt(text, max)
    if not amount then return false end
    user:use_charges(item_bundle, amount)
    user.cash = user.cash + amount * bundle_value()
    return user:finish_banking({ turns = 15 })
  end,

  withdraw_money = function(user)
    local card = user:find_cash_card()
    if not card then
      gapi.popup(locale.gettext("You do not have a cash card to withdraw money!"))
      return false
    end
    local text = locale.vgettext(
      "Withdraw how much?  Max: %d cent.  (0 to cancel) ",
      "Withdraw how much?  Max: %d cents.  (0 to cancel) ",
      user.cash
    )
    local amount = prompt(text, user.cash)
    if not amount then return false end
    card.charges = card.charges + amount
    user.cash = user.cash - amount
    return user:finish_banking({ turns = 15 })
  end,

  deposit_money = function(user)
    local max = user:charges_of(item_card)
    local text = locale.vgettext(
      "Deposit how much?  Max: %d cent.  (0 to cancel) ",
      "Deposit how much?  Max: %d cents.  (0 to cancel) ",
      max
    )
    local amount = prompt(text, max)
    if not amount then return false end
    gapi.add_msg(MsgType.info, string.format(locale.gettext("amount: %d"), amount))
    user:use_charges(item_card, amount)
    user.cash = user.cash + amount
    return user:finish_banking({ turns = 15 })
  end,

  combine_cards = function(user) return user:combine_cards() end,
}

---@return string? action
function Character:choose_banking()
  local cash = self.cash
  local cards = #self:find_carried(item_card)
  local has_money = cards > 0 and self:charges_of(item_card) > 0
  local shown = {}
  local menu = UiList.new()
  menu:text(
    locale
      .gettext("Welcome to the C.C.B.o.t.T. ATM.  What would you like to do?\nYour current balance is: %s")
      :format(gapi.format_money(cash))
  )
  ---Offers an action, or tells what it needs.
  ---@param opts { action: string, text: string, missing: string? }
  local offer = function(opts)
    table.insert(shown, opts.action)
    menu:add_entry({ id = #shown, text = opts.missing or opts.text, enabled = opts.missing == nil })
  end

  offer({
    action = "buy_card",
    text = locale.gettext("Purchase cash card"),
    missing = cash < card_price and locale.gettext("You need $10.00 in your account to purchase a card.") or nil,
  })

  local missing
  if cash < 0 then
    missing = locale.gettext("You need to pay down your debt before withdrawing cash!")
  elseif cash <= bundle_value() then
    missing = locale.gettext("You don't have enough to withdraw a money bundle!")
  end
  offer({ action = "withdraw_cash", text = locale.gettext("Withdraw cash"), missing = missing })

  local has_cash = #self:find_carried(item_bundle) > 0
  offer({
    action = "deposit_cash",
    text = locale.gettext("Deposit cash"),
    missing = not has_cash and locale.gettext("You need cash to deposit!") or nil,
  })

  missing = nil
  if cash < 0 then
    missing = locale.gettext("You need to pay down your debt before withdrawing money onto a card!")
  elseif cash == 0 then
    missing = locale.gettext("You need money in your account before you can withdraw money!")
  elseif cards == 0 then
    missing = locale.gettext("You need a cash card before you can withdraw money!")
  end
  offer({ action = "withdraw_money", text = locale.gettext("Withdraw onto cash card"), missing = missing })

  offer({
    action = "deposit_money",
    text = locale.gettext("Deposit from cash card"),
    missing = not has_money and locale.gettext("You need a charged cash card before you can deposit money!") or nil,
  })
  if cards >= 2 and has_money then offer({ action = "combine_cards", text = locale.gettext("Combine cash cards") }) end

  menu.selected = last_row
  local choice = menu:query()
  last_row = menu.selected
  return shown[choice]
end

local examine = {}

---The activity ACT_ATM runs this too, to go on with combining cards.
---@param params ExamineParams
examine.atm = function(params)
  local user = params.user
  if user:has_activity(activity_atm) then
    local activity = user:get_activity()
    local into = activity.targets[1]
    activity:set_to_null()
    if into and user:combine_cards(into) then return end
  end
  repeat
    local action = user:choose_banking()
  until not action or actions[action](user)
end

return examine
