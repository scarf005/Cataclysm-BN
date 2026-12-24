---
title: Lua 스크립트 예제
---

## 조사 동작을 할 수 있는지 확인하기

점프 같은 키는 동작할 수 있는 칸을 강조해서 보여 줍니다. `game.examine_checks`에 같은 이름으로 등록한 함수가 이를
알려 줍니다. 함수는 `user`와 `pos`를 받아 `bool`을 반환하며, 상태를 바꾸거나 메시지를 출력하면 안 됩니다.

```lua
local can_jump = game.examine_checks["jump_over_tile"]
game.examine_checks["jump_over_tile"] = function(params)
    return params.user:get_stamina() > 5000 and can_jump(params)
end
```

`game.examine_functions`의 함수는 이 확인과 따로 실행되므로 같은 조건을 직접 확인해야 합니다.

## 몬스터 특수 공격

몬스터의 특수 공격을 Lua 함수로 만들 수 있습니다. `game.monster_attack_functions`에 공격 ID로 등록합니다.

| 콜백   | params 필드 | 반환값 |
| ------ | ----------- | ------ |
| (단일) | `monster`   | `bool` |

함수는 `preload.lua`에서 등록합니다. 게임은 모든 `preload.lua`를 실행한 뒤 JSON을 불러오기 전에 이 테이블을 읽습니다.
`main.lua`에서 추가한 항목은 반영되지 않습니다.

몬스터 JSON의 `special_attacks`에 공격 ID와 재사용 대기시간(턴)을 적습니다. ID 앞에 `lua:`를 붙이지 않습니다.
`[ "my_squeak", 10 ]`과 `{ "id": "my_squeak", "cooldown": 10 }`은 같은 뜻입니다. Lua, C++, `monster_attacks.json`
어디에도 없는 ID를 적으면 JSON 오류가 납니다.

```lua
-- preload.lua
game.monster_attack_functions["my_squeak"] = function(params)
    local z = params.monster
    local target = z:attack_target()
    if not target or not z:sees(target) then return false end
    z:mod_moves(-100)
    gapi.add_msg("Squeak!")
    return true
end
```

```json
"special_attacks": [ [ "my_squeak", 10 ] ]
```

게임은 재사용 대기시간이 끝난 공격의 함수를 호출합니다. 목표가 있는지, 공격이 닿는지는 함수나 공격의 [조건](#조건)이 확인해야 합니다.

- 공격했으면 `true`를 반환합니다. 재사용 대기시간이 다시 시작되고, 몬스터는 그 행동에서 다른 특수 공격을 하지 않습니다.
- 공격하지 않았으면 `false`를 반환합니다. 공격은 준비된 상태로 남고, 몬스터는 같은 행동에서 다른 특수 공격을 시도할 수 있습니다.

공격해도 행동력이 저절로 줄지 않으므로 `z:mod_moves`에 음수를 넘깁니다. 함수에서 오류가 나면 게임이 오류를 표시하고 재사용
대기시간을 다시 시작합니다.

### 조건

`false`를 반환한 공격은 준비된 상태로 남으므로 몬스터가 행동할 때마다 다시 시도합니다. 공격에 필요한 조건을 적어 두면
게임이 Lua를 호출하지 않고 확인합니다. 함수를 `attack`에, 조건을 `when`에 넣은 테이블을 등록합니다.

```lua
game.monster_attack_functions["my_squeak"] = {
    when = { can_act = true, target_within = 4 },
    attack = function(params)
        params.monster:mod_moves(-100)
        gapi.add_msg("Squeak!")
        return true
    end,
}
```

모든 조건이 맞아야 합니다. 하나라도 맞지 않으면 함수가 `false`를 반환한 것과 같습니다.

| 조건              | 값                  | 맞는 경우                                                       |
| ----------------- | ------------------- | --------------------------------------------------------------- |
| `friendly`        | `true` 또는 `false` | 몬스터가 아바타에게 우호적임(`false`면 우호적이지 않음)         |
| `can_act`         | `true`              | 행동력이 남아 있고 기절하거나 넘어지거나 거미줄에 걸리지 않음   |
| `armed`           | `true`              | 사용하는 무기를 잃지 않음                                       |
| `with_effect`     | 효과 ID             | 이 효과가 있음                                                  |
| `without_effect`  | 효과 ID             | 이 효과가 없음                                                  |
| `avatar_within`   | 정수                | 아바타가 이 칸 수 이내에 있음                                   |
| `sees_avatar`     | `true`              | 몬스터가 아바타를 봄                                            |
| `avatar_sees`     | `true`              | 아바타가 몬스터를 봄                                            |
| `has_target`      | `true`              | 보이는 적대적 목표가 있음                                       |
| `target_within`   | 정수                | 목표가 이 칸 수 이내에 있음                                     |
| `target_adjacent` | `true`              | 목표가 같은 층의 옆 칸에 있음                                   |
| `target_in_reach` | `true`              | 목표가 옆 칸에 있거나, 뚫린 공간을 통해 바로 위나 아래층에 있음 |
| `clear_shot`      | 정수                | 목표가 이 칸 수 이내에 있고 사이에 단단한 장애물이 없음         |
| `one_in`          | 정수                | 이 수 중 하나의 확률로 맞음                                     |

목표에 관한 조건은 목표가 있어야 맞으므로 `has_target`을 함께 적을 필요가 없습니다. 게임은 불러올 때 테이블을 한 번만
읽습니다. 모르는 조건이나 잘못된 값이 있으면 오류가 나고 공격이 등록되지 않습니다.

`when`에는 이런 테이블의 목록도 쓸 수 있습니다. 이때는 그중 한 테이블의 조건만 모두 맞으면 됩니다.

```lua
when = { { with_effect = "shrieking" }, { one_in = 20 } }
```

### 공격 바꾸기

게임에 들어 있는 Lua 공격은 `data/json/lua/monster_attacks.lua`와 `data/json/lua/monster_attacks/`에 있습니다. 모드가 같은 ID로 함수를 등록하면 그 ID를 쓰는 모든
몬스터의 공격이 바뀝니다. 기존 함수도 호출할 수 있습니다.

```lua
local dance = game.monster_attack_functions["DANCE"]
game.monster_attack_functions["DANCE"] = function(params)
    gapi.add_msg("음악이 시작됩니다.")
    return dance(params)
end
```

기존 값이 테이블이면 그 `attack`을 호출하고 `when`을 그대로 넘깁니다.

이 테이블에는 Lua로 만든 공격만 들어 있습니다. `SMASH`처럼 아직 C++에 있는 공격도 같은 ID로 등록해 바꿀 수 있지만, 기존 값은
`nil`입니다.

## 아이템 사용

`game.iuse_functions[id]`에는 함수 하나 또는 다음 표를 넣습니다. JSON의 `use_action`이 이 `id`를 씁니다.

| 콜백       | params 필드                      |
| ---------- | -------------------------------- |
| `use`      | `user`, `item`, `pos`, `options` |
| `can_use`  | `user`, `item`, `pos`, `options` |
| `on_tick`  | `user`, `item`, `pos`, `options` |
| `info`     | `item`, `options`                |
| `get_name` | `options`                        |

`use`는 이 사용이 소모하는 충전량을 `int`로 반환합니다. `can_use`는 `bool`을 반환하며, `false` 뒤에 플레이어에게
보일 이유도 반환할 수 있습니다.

`on_tick`은 도화선이 타는 동안처럼 이 사용을 가진 아이템이 켜져 있는 매 턴 실행되며 아무것도 반환하지
않습니다. 같은 아이템 종류에 `game.istate_functions`의 `on_tick`이 있으면 그것이 대신 실행됩니다.

`info`는 아이템 설명에 들어갈 한 줄 또는 줄의 목록을 반환합니다. 각 줄은 `text`와, 필요하면 `category`, `value`,
`format`, `decimal`, `newline`, `lower_is_better`를 가진 테이블입니다.

`get_name`은 메뉴에 보일 이름을 반환합니다. 아무것도 반환하지 않으면 원래 이름을 씁니다. 아이템이 켜져 있는 동안에만
실행되는 사용에는 표에 `activatable = false`를 넣으세요. 그러면 플레이어가 고를 수 없습니다.

### JSON 옵션

아이템은 JSON에서 사용에 옵션을 줄 수 있습니다. 옵션을 받으려면 `read`를 등록합니다. `read`는 JSON을 불러올 때 한 번
옵션 테이블을 받고 새 테이블을 반환합니다. 다른 콜백은 그 테이블을 `params.options`로 받습니다. 기본값을 채우고,
단위가 있는 문자열을 `TimeDuration.parse`와 `Mass.parse`로 바꾸는 곳입니다.

이 사용이 아는 옵션을 모두 JSON과 같은 이름으로 반환하세요. 반환한 테이블에 없는 옵션은 게임이 파일과 줄 번호를 붙여
알 수 없는 옵션으로 알립니다. `read`가 없는 사용은 옵션을 받지 않습니다. `read`에서 오류가 나면 불러오기가 멈춥니다.

`read`는 JSON을 모두 불러오기 전에 실행되므로 어떤 id가 있는지 알 수 없습니다. 그런 검사는 `check`에 등록하세요.
`check`는 불러오기가 끝난 뒤 아이템 종류마다 한 번 실행되며, `ItypeRaw`인 `type`과 `options`를 받고, 잘못된 점을 글로
반환하거나 아무것도 반환하지 않습니다.

```lua
game.iuse_functions["my_lamp"] = {
    read = function(options)
        return { duration = TimeDuration.parse(options.duration or "5 minutes") }
    end,
    use = function(params)
        gdebug.log_info(params.options.duration:to_seconds())
        return 0
    end,
}
```

```json
"use_action": { "type": "my_lamp", "duration": "1 h 30 m" }
```

`copy-from`으로 만든 아이템은 원본의 옵션을 가집니다. 옵션은 아이템 종류에 속하므로 바꾸지 마세요. 다른 아이템 종류의
옵션은 `ItypeRaw:get_use_options(action)`으로, 사용의 설명 줄은 `Item:get_use_info(action)`으로 읽습니다.

[전체 예제(영어)](../../../en/mod/lua/cookbook.md)

## 게임 실행 중 Lua 다시 불러오기

Lua 파일을 고친 뒤 `Reload Lua Code`에 지정한 키를 누르거나, Lua 콘솔에서 `gdebug.reload_lua_code()`를 실행합니다.
게임이 모든 모드의 `preload.lua`와 `main.lua`를 다시 실행하고, 두 파일이 `require`로 부르는 파일도 디스크에서 다시 읽습니다.
이미 있는 아이템, 몬스터, 함정, 가구와 진행 중인 행동도 새 함수를 씁니다.

파일에 오류가 있으면 게임이 오류를 알리고 이전 코드를 모두 그대로 씁니다.

그대로 남는 것:

- `game.mod_storage`의 값. `preload.lua`가 정하는 값은 월드에 아직 값이 없을 때만 쓰입니다.
- `game.mod_runtime`의 값 가운데 스크립트가 다시 정하지 않는 값.
- 훅은 한 번씩만 실행됩니다. 게임 도중에 콜백이 추가한 훅도 남습니다.

다시 시작해야 하는 것. 게임이 해당 콜백의 이름을 메시지로 알립니다.

- `game.iuse_functions`처럼 JSON이 참조하는 테이블에 새로 추가한 이름이나 `can_use` 같은 새 필드.
- 지웠거나 함수에서 테이블로 바꾼 콜백. 다시 시작할 때까지 이전 코드가 실행됩니다.

메시지 없이 다시 시작해야 하는 것: JSON 파일과 `read`가 만든 옵션, `finalize.lua`, 콜백 테이블에서 함수가 아닌 값. 다시 불러올 때
`on_game_load` 훅은 실행되지 않습니다.
