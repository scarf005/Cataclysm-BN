---
title: Engine/client protocol 0.3
---

An external client plays the game over newline-delimited JSON-RPC 2.0 on the stdio of `cataclysm-bn-mcp`. The engine describes each screen and what can be done on it, so a client needs no game rules.

## A session

```text
-> {"jsonrpc":"2.0","id":1,"method":"bn.hello","params":{"versions":["0.3"],"client":{"name":"my-client","version":"1"}}}
<- {"jsonrpc":"2.0","id":1,"result":{"version":"0.3","epoch":"epoch:e7f3",...}}
-> {"jsonrpc":"2.0","id":2,"method":"bn.subscribe","params":{}}
<- {"jsonrpc":"2.0","id":2,"result":{"at":{"epoch":"epoch:e7f3","sequence":"40","revision":"31"},"interaction":{...},"entities":[],"parts":1}}
<- {"jsonrpc":"2.0","method":"bn.snapshot.part","params":{"epoch":"epoch:e7f3","at":{...},"index":0,"last":true,"cells":[...]}}
-> {"jsonrpc":"2.0","id":3,"method":"bn.command.submit","params":{"epoch":"epoch:e7f3","expect":{"revision":"31","boundary_id":"boundary:90"},"operation":{"kind":"action","action_id":"RIGHT"}}}
<- {"jsonrpc":"2.0","id":3,"result":{"epoch":"epoch:e7f3","command_id":"c:5","stage":"received"}}
<- {"jsonrpc":"2.0","method":"bn.events","params":{"epoch":"epoch:e7f3","events":[{"sequence":"41","revision":"32","type":"interaction.changed","command":"c:5","changes":{...}}]}}
<- {"jsonrpc":"2.0","method":"bn.command","params":{"epoch":"epoch:e7f3","command_id":"c:5","stage":"completed","at":{"epoch":"epoch:e7f3","sequence":"41","revision":"32"}}}
```

Collect the `parts` snapshot parts, then apply `bn.events` in order. A gap, an epoch mismatch or `bn.resync` means: call `bn.subscribe` again.

## Methods

| Method                   | Params                                                    | Result                                                                         |
| ------------------------ | --------------------------------------------------------- | ------------------------------------------------------------------------------ |
| `bn.hello`               | `versions`, `client`, `locale?`, `capabilities?`          | `version`, `epoch`, `engine`, `limits`, `delivery?`, `locale`, `engine_locale` |
| `bn.viewport`            | `cols`, `rows`                                            | none                                                                           |
| `bn.interrupt`           | none                                                      | none                                                                           |
| `bn.hold`                | `epoch`, `screen_id`, `affordance_id`                     | none                                                                           |
| `bn.release`             | none                                                      | none                                                                           |
| `bn.subscribe`           | none                                                      | snapshot header; parts and events follow                                       |
| `bn.interaction.choices` | `epoch`, `boundary_id`, `component_id`, `offset`, `limit` | `boundary_id`, `component_id`, `total`, `rows` (reads only)                    |
| `bn.world.describe`      | `epoch`, `boundary_id`, `pos`                             | `parts`, `actions`, `blocked?`, `click?` (reads only)                          |
| `bn.item.describe`       | `epoch`, `boundary_id`, `item_id`                         | `actions` (reads only)                                                         |
| `bn.panel.view`          | `epoch`, `panel`, `row?`                                  | a character, morale, scores or diary screen independent of the map             |
| `bn.panel.act`           | `epoch`, `screen_id`, `action`, arguments of the action   | the next diary screen and its optional `ask`                                   |
| `bn.overmap.cells`       | `epoch`, `min`, `max`                                     | `overmap` squares of an overmap level (reads only)                             |
| `bn.command.submit`      | `epoch`, `expect`, `operation`                            | `command_id`, `stage: "received"`                                              |
| `bn.command.result`      | `epoch`, `command_id`                                     | latest stage, for recovering a lost notification                               |
| `bn.credit`              | `frames`                                                  | `credits` held after the grant                                                 |
| `bn.save`                | `close_prompts?`                                          | `saves`: whether a save follows                                                |

The client keeps panel windows open across turns and closes them locally. Read `scores` with the
selected tab id in `row`. Opening `diary` starts an editing session. Keep its latest `screen_id`
until the next act and discard it when the epoch changes. The engine rejects stale acts. Selecting
`diary:page` takes a `row` id and optional `activates`. When `ask.edit` is present, `EDITED` takes
`text` and a boolean `done`. A changed draft with `done: false` asks before saving. Answer
`ask.question` with one of the offered actions. A `bn.panel.open` notification carries `epoch` and
`screen` when a menu action opens a window, including a particular item's kill list.

Each of the `actions` of a described square is `{id, label, keys, group?, default?}`. `group` is `combat`, `talk`, `use`, `move` or `look`. The action with `default` is what one click on the square does; it is listed first and is never an attack or a shot. `blocked` lists `{label, keys, reason}` of what the avatar sees on the square but cannot do from where they stand. All of a description tells only what the avatar knows: of a square it does not make out, `actions` keeps what it remembers of the way there and the creatures it notices. A hallucination is described as the creature it looks like, but is not offered for examining, as the game finds nothing there.

`click` is `"choose"` when a click on the square opens the menu of its actions instead of travelling there: the avatar sees a hostile creature on it. It is absent when an action has `default`, for a friendly, neutral or unseen creature, and on the avatar's own square. An avatar that cannot tell what a monster intends (the trait `INATTENTIVE`) is asked for every monster that is not friendly.

The `actions` of a described item are the native item menu's for a row of `avatar.inventory` or `avatar.ground`, in the order a menu lists them: the main use first, dropping last. Each is `{id, label, keys, group, reason?}`. An `id` that is an `operation.kind` runs by that operation; `item_action` runs the others. `group` is `take`, `use`, `equip`, `load`, `work`, `info` or `drop`. `reason` says why the action does not work now, and then it cannot be run. What the item is never good for is not listed.

`versions` has to name `"0.3"`. A client that also offers `"0.3.1"` gets that version, in which a cell of an event may have `also`: the `[x, y, z]` of further squares in the dimension of `at` that the cell describes as well. Snapshot parts still name every square as a cell of its own.

`capabilities` is `{viewport?, tiles?, tint_ids?, delivery?}`. The engine also reads these four members directly from the `bn.hello` params. A hello without `viewport` forgets the size of an earlier client.

Notifications from the engine:

- `bn.snapshot.part`: `epoch`, `at`, `index`, `last`, `cells`.
- `bn.events`: `epoch`, `events`. An event has `sequence`, `revision`, `type`, `changes`, `cause?`, `command?`, `data?` and `display?`.
- `bn.command`: the `bn.command.result` value at each new stage.
- `bn.resync`: `epoch`, `reason`, `lost_after`. The reason is `world_replaced`, `overflow`, `state_removed` or `backpressure`.
- `bn.loading`: `epoch`, `title`, `entries`, `index`, `image?`. The last one is `epoch`, `done`. Without `entries`, the game waits for a part of the world, such as a new overmap, and repeats it every 2 seconds.
- `bn.progress`: `epoch`, every 2 seconds while an activity runs.

Errors use code `1000` with `error.data = {kind, message, action?, at?}`; `action` says what to do next (`hello`, `subscribe`, `retry`).

## Screens

Every boundary carries `stack`, the open screens, outermost first. Only the last screen has affordances. While the map (role `map`) is last, no other screen takes input. To act, send `bn.command.submit` with `operation: {kind: "invoke", affordance_id, args?}` and the affordance's `expect` scope:

- `screen`: `{screen_id}`, valid while that screen is on top, else `stale_screen`. While a command runs, up to `limits.screen_queue` such submits wait for it.
- `boundary`: `{boundary_id, revision}`. While a command runs the submit fails with `command_busy`.

A screen without a description of its own is role `screen`, kind the lower-cased name of its input context, with the terminal cells as a `canvas`. `avatar.sidebar` is the native sidebar in the same cell form.

A direction prompt, such as "Examine where?", is a dialog of kind `direction` with `dock` `cursor`. It holds the question (`text:message`) and a `grid` (`direction:pad`) with one cell for each accepted direction: the eight compass actions, `pause` for this square, and `LEVEL_UP` and `LEVEL_DOWN` where allowed. The id of a cell and of its affordance is the action id. `QUIT` cancels.

## Commands

Every other `operation.kind` expects `{boundary_id, revision}`. A stale `expect` is rejected, so a client never acts on a screen it has not seen.

| `kind`                | Members                                  | Use                                                                                  |
| --------------------- | ---------------------------------------- | ------------------------------------------------------------------------------------ |
| `invoke`              | `affordance_id`, `args?`                 | Run an affordance of the top screen. `args` is `{row?, count?, text?, pos?, pane?}`. |
| `action`              | `action_id`                              | Run a registered action.                                                             |
| `travel`, `context`   | `pos`                                    | Click a map square with the left or the right button.                                |
| `tile_action`         | `action_id`, `pos`                       | Run an action that `bn.world.describe` lists for the square.                         |
| `set_mode`            | `mode`, `value`                          | Set a mode of `avatar.modes`.                                                        |
| `pickup`, `drop`      | `item_id`, `count`                       | Pick up from `avatar.ground`, or drop a row of `avatar.inventory`.                   |
| `wield`, `wear`       | `item_id`                                | Wield or wear a row of `avatar.inventory` or `avatar.ground`.                        |
| `unwield`, `take_off` | `item_id`                                | Put away the wielded row, or take off a worn one.                                    |
| `item_action`         | `item_id`, `action_id`                   | Run an action that `bn.item.describe` lists for the row and that is no `kind`.       |
| `choose`, `set_count` | `choice_id`, and `count` for `set_count` | Run a row of the top screen's list. `choice_id` is the `id` that the row shows.      |
| `fill`                | `field_id`, `value`, `submit`            | Run the native command of a text field.                                              |
| `set_target`          | `pos`, `candidate_id?`                   | Move the cursor of a target screen.                                                  |
| `cancel`              | none                                     | Cancel the top screen.                                                               |

Stages: `received`, `validated`, `executing`, `completed`; or `rejected`; or `interrupted`. A failed stage has `error` and `error_text`. Every stage has `stage_text`.

## Item facts

A list row that stands for items has `item`, and so has every entry of `avatar.inventory` and `avatar.ground`. A client lays out its own views from these numbers and ids instead of reading them out of `label`. Every member of `item` describes the whole row: amounts are summed over its items, and `contents` lists what all of them hold. A row of `avatar.inventory` or `avatar.ground` stands for the items the native pickup list shows as one. `contents` joins equal things into one entry with their count and lists at most 32 entries.

The rows of `avatar.inventory` and `avatar.ground` share a frame of bounded size. When they do not fit it, the last rows, those of the ground first, come without `item`, and if that is not enough the last rows are left out.

| Member        | Value                                                                                                                                                            |
| ------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `volume_ml`   | Volume in millilitres.                                                                                                                                           |
| `weight_g`    | Weight in grams.                                                                                                                                                 |
| `count`       | Charges of a charges item, else items.                                                                                                                           |
| `category`    | `{id, name}`: the item category, with the translated heading of the native lists.                                                                                |
| `slot`        | `wielded`, `worn`, `carried` or `ground`.                                                                                                                        |
| `damage`      | `{current, max}`, only for an item that takes damage. `current` is negative on a reinforced item.                                                                |
| `charge`      | `{current, max}`: ammunition or power loaded, only for a tool, gun or magazine that holds some.                                                                  |
| `covers`      | Ids of the body parts the item covers when worn; absent when none.                                                                                               |
| `storage_ml`  | The carry volume the item adds while worn; absent when none. It is no container: the carried items share one volume and belong to no bag.                        |
| `capacity_ml` | The most a container holds; absent for other items.                                                                                                              |
| `contents`    | What a container or holster holds: `[{name, look, volume_ml, weight_g, count, volume_text, weight_text}]`; absent when empty. These have no row id of their own. |
| `*_text`      | `volume_text`, `weight_text`, `storage_text` and `capacity_text` word those numbers in the player's units.                                                       |
| `fill_text`   | What a container holds out of what it can, worded.                                                                                                               |

Every entry of `avatar.inventory` and `avatar.ground` also has `actions`: the `operation.kind`s of the table above that take its `id` now. They run the same native code as the keys, so time, refusals and safe mode are the same, and a native question opens as a screen. A refusal the list cannot foresee, such as armour that does not fit, is logged as the keys log it. Ids are positions in the list and change with it.

`avatar.load` is the carried load against its limits: `{volume_ml, volume_capacity_ml, weight_g, weight_capacity_g, volume_text, weight_text}`, the texts being the carried amount out of the most in the player's units.

`wield` and `unwield` put the weapon in hand into the inventory when it fits and nothing would spill. Otherwise the native question asks where to.

`avatar.unsaved` says whether leaving now would lose what happened since the last save. It covers what has ended: while a command runs or a screen is open, a client asks before it closes.

A client treats all of these members as optional: an engine without them sends rows and entries with their text only.

## Delivery credits

Opt in with `bn.hello` `delivery = {credits, max_hz?}`. A pushed `bn.events` or `bn.command` frame costs one credit. With none left the engine holds frames until `bn.credit`. Past the hold bounds it sends `bn.resync` with reason `backpressure`.

## Saving a game the player looks away from

A phone may end a client in the background without a word. `bn.save` saves the game, which goes on, as soon as the map reads input, also between the turns of an activity. With `close_prompts: true` the engine first cancels the prompts that are open, since a prompt may hold items it has split off. `saves` is false without a game and when nothing changed since the last save. A talk ends only with an answer, so during one the save waits for that. A client that is gone before its save gets it before the engine ends.

## Framing

A frame is one JSON value on one line, at most `limits.frame_bytes` long. A line that is not JSON is answered with `-32700`, JSON of the wrong shape with `-32600`, an unknown `bn.` method with `-32601` and bad params with `-32602`. An oversized or cut-off frame ends the engine with exit code 1.

## One clock

- `epoch` changes when the process starts or the world is replaced.
- `sequence` counts published events (decimal string, contiguous). `revision` counts events that change state. `at = {epoch, sequence, revision}` means "includes every event up to sequence".

## Values

- `pos = {dim, x, y, z}` is an absolute map square; `dim` is the game dimension, `""` for the primary one.
- `look = {kind, id, glyph, color, name}` carries appearance from game data, so text clients need no tileset.
- Event `changes` apply in this order: `coverage`, `view`, `cells`, `forgotten`, `entities`, `gone`, then `avatar`, `environment`, `route` and `interaction` replace.
