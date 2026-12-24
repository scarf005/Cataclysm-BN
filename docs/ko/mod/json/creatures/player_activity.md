# 활동

활동은 중간에 끊을 수 있고, 종류에 따라 이어서 할 수도 있는 긴 행동입니다. 아바타나 NPC는 한 턴보다 오래 걸리는 일을 하면서도 몬스터가
나타나거나 다치는 등의 사건에 반응할 수 있습니다.

## 새 활동 추가하기

1. `player_activities.jsonc`: 해당 활동 전체에 적용할 속성을 정의합니다.

2. `activity_actor.h`: 새 활동의 상태를 저장하고 턴을 처리할 `activity_actor` 하위 클래스를 만듭니다(예:
   move_items_activity_actor).

3. `activity_actor.cpp`: 새 액터에 필요한 `start`, `do_turn`, `finish` 함수와 직렬화 함수를 정의합니다. 역직렬화 함수는
   `activity_actor.cpp` 아래쪽의 `deserialize_functions` 맵에 추가합니다. 취소하거나 중단할 때 되돌려야 하는 복잡한 상태를
   바꾸는 활동이면 `canceled` 함수도 정의합니다.

4. 이어서 할 수 있는 활동이면 `activity_actor::can_resume_with_internal`을 `override`합니다.

5. 활동 액터를 만들어 `player_activity` 생성자에 넘깁니다. 새로 만든 활동은 `Character::assign_activity`로 캐릭터에게
   배정하여 시작합니다.

## Lua로 만드는 활동

Lua 스크립트는 `game.activity_functions[id]`에 등록한 콜백과 함께 어떤 활동이든 배정할 수 있습니다.

```lua
game.activity_functions["MY_ACTIVITY_FINISH"] = function(params)
  -- params.user, params.activity, params.name, params.pos, params.data
end

who:assign_lua_activity({
  type = ActivityTypeId.new("ACT_WASH_SELF"),
  duration = TimeDuration.from_minutes(5),
  on_finish = "MY_ACTIVITY_FINISH",
  on_turn = "MY_ACTIVITY_TURN", -- optional
  pos = target_pos,
  data = { mode = "example" },
})
```

직렬화할 수 있는 Lua 상태는 `data`에 넣습니다. `pos`는 배정할 때 버블 좌표로 넘기며, 콜백에는 절대 타일 좌표로 전달됩니다.

활동이 다루는 아이템은 `targets`에 넣습니다. 지도나 소지품처럼 월드 안에 놓인 아이템이어야 합니다. 콜백에서는
`params.activity.targets`로 읽으며, 이미 없어진 아이템은 빠집니다.

활동에 쓰는 도구는 `tools`에, `pos` 말고 더 필요한 타일은 `coords`에, 글은 `str_values`에 넣습니다. 턴 단위로 나누어떨어지지
않는 작업은 `duration` 대신 `moves`를 씁니다.

기본 도축 활동도 `targets`에서 시체를 가져옵니다.

```lua
who:assign_lua_activity({
  type = ActivityTypeId.new("ACT_BUTCHER"),
  duration = TimeDuration.from_turns(0), -- the activity sets its own duration
  targets = { corpse },
})
```

도축 활동은 평소처럼 도구를 검사하고, 필요하면 플레이어에게 확인을 받고, 결과물을 만듭니다. `on_finish`는 넣지 마세요. 기본 종료
단계를 대신하므로 시체가 도축되지 않습니다.

활동 종류의 JSON에도 함수를 지정할 수 있습니다. 활동을 어떻게 시작했든 실행되며, 저장한 활동을 불러와도 함수를 다시 찾습니다.
`assign_lua_activity`에 넘긴 콜백이 우선합니다.

```json
{
  "id": "ACT_SHAVE",
  "type": "activity_type",
  "verb": "shaving",
  "on_finish": "SHAVE_FINISH"
}
```

`on_turn`도 같은 방식으로 씁니다. 기본 게임의 함수는 `data/json/lua/activities.lua`와
`data/json/lua/activities/`에 있습니다.

활동은 `on_finish`가 끝나면 종료됩니다. 다음 아이템을 다루는 경우처럼 활동을 이어 가려면
`params.activity.moves_left`에 남은 작업량을 넣고 `true`를 반환하세요.

## JSON 속성

- verb: 활동을 멈출지 묻는 창과 활동을 설명하는 문장에 쓰는 표현입니다. 예: `"verb": "mining"` 또는
  `"verb": { "ctxt": "instrument", "str": "playing" }`.

- suspendable (true): true이면 처음부터 다시 하지 않고 이어서 할 수 있습니다. `can_resume_with()`가 true를 반환할 때만
  가능합니다.

- on_finish, on_turn (없음): 활동이 끝날 때와 매 턴 실행할 Lua 함수의 `game.activity_functions` 키입니다.

- show_name (false): 진행 창에 활동의 이름을 표시합니다. 이름이 작업 대상인 활동에 씁니다.

- resume_if_same (없음): 멈춘 작업을 새로 시작하지 않고 이어서 하려면 같아야 하는 항목입니다.
  `placement`, `coords`, `str_values`, `tools` 중에서 고릅니다. 도구가 더는 없는 작업은 이어서 하지 않습니다.
  쓰지 않으면 `index`, `position`, `name`, `targets`를 비교합니다.

- from_actor (없음): activity actor에서 Lua로 옮긴 활동에 씁니다. 옛 세이브의 actor 필드 이름을 적습니다.
  `placement`와 `coords`는 칸, `abs_placement`는 절대 좌표로 된 칸, `tools`는 도구, `str_values`는 문자열이나
  아이템(종류를 읽음), `values`는 참과 거짓입니다. 진행 상황도 함께 읽습니다.

- rooted (false): true이면 활동하는 동안 반동이 줄고 식물 돌연변이가 땅에 뿌리를 내립니다. 몇 분 넘게 걸리고 발을 전혀 움직이지
  않고도 할 수 있는 활동이면 true로 설정합니다.

- special (false): 다른 활동과 다른 특수한 로직을 쓰는 활동입니다.

- complex_moves(false):
  - false이면 속도를 계산하지 않고 턴마다 이동력 100을 씁니다. JSON에서는 `complex_moves` 블록을 생략합니다.
  - true이면 다음 요소에 따라 속도와 이동력을 계산합니다.
    - max_assistants(0): 활동을 도울 수 있는 다른 생물의 최대 수입니다(0~32).
    - bench(false): 작업대를 쓸 수 있습니다.
    - light(false): 현재 밝기가 활동 속도에 영향을 줍니다.
    - speed(false): 생물의 속도가 활동 속도에 영향을 줍니다.
    - skills: `skill_name: modifier` 쌍으로 지정한 기술이 활동 속도에 영향을 줍니다. 기술에 따라 달라지지만 제작이나 건설처럼
      실행 중에 정해야 한다면 `"skills": true`로 표시합니다.
      - `"skills": true`
      - `"skills": ["fabrication", 5]`
    - stats: `stat_name: modifier` 쌍으로 지정한 능력치가 활동 속도에 영향을 줍니다. 능력치에 따라 달라지지만 제작이나 건설처럼
      실행 중에 정해야 한다면 `"stats": true`로 표시합니다.
      - `"stats": true`
      - `"stats": ["DEX", 5]`
    - qualities: `q_name: modifier` 쌍으로 지정한 도구 품질이 활동 속도에 영향을 줍니다. 품질에 따라 달라지지만 제작이나 건설처럼
      실행 중에 정해야 한다면 `"qualities": true`로 표시합니다.
      - `"qualities": true`
      - `"qualities": ["CUT_FINE", 5]`
    - morale(false): 생물의 현재 사기가 활동 속도에 영향을 줍니다.

    전체 블록의 예:
    "complex_moves": {
    "max_assistants": 2,
    "bench": true,
    "light": true,
    "speed": true,
    "stats": true,
    "skills": [ ], - //same as `"skills": true`
    "qualities": [ ["CUT_FINE", "5"] ],
    "morale": true
    }

- morale_blocked(false): 생물의 사기가 일정 수준보다 낮으면 활동을 하지 않습니다.

- verbose_tooltip(true): 자세한 정보를 보여 주는 확장 진행 창을 사용합니다.

- no_resume (false): 이어서 할 수 없고 항상 처음부터 다시 시작해야 합니다.

- multi_activity(false): 더 할 일이 없을 때까지 반복합니다. NPC와 아바타의 구역 활동에 씁니다.

- bubble_size_effect( none ): 활동하는 동안의 현실 버블 크기입니다. `none`은 평소 크기, `mobile`은 "Mobile Activity
  Bubble Size" 옵션(구역 활동, 이동), `idle`은 "Idle Activity Bubble Size" 옵션(수면, 독서, 대기)을 따릅니다. `idle`이면
  `time_skip`의 기본값이 true입니다.

- time_skip( `bubble_size_effect`가 `idle`이면 true ): true이면 게임이 이 활동을 건너뛰기 구간으로 실행할 수 있습니다.
  건너뛰기 구간에서는 활동, 스태미나 회복, 몬스터, NPC, 불을 매 턴 처리하고 배고픔, 갈증, 피로, 치유, 아이템 노화는 구간이 끝날 때 한
  번 처리합니다. false이면 한 턴씩 실행합니다.

- refuel_fires( false ): true이면 긴 활동을 하는 동안 캐릭터가 불에 땔감을 자동으로 넣습니다.

- auto_needs( false ): true이면 긴 활동을 하는 동안 캐릭터가 지정된 auto_consume 구역에서 자동으로 먹고 마십니다.

- rest_amount( 0.0 ): 활동이 HP 회복에 주는 휴식 효과입니다. 0.2이면 활동하는 동안 수면 시 HP 회복량의 20%를 회복합니다.

- suppress_comfort_lines( false ): false이면 rest_amount가 0보다 큰 활동을 할 때 플레이어가 얼마나 편안한지 알려 주는 문장을
  표시합니다. true이면 표시하지 않습니다.

## 종료

활동이 끝나는 경우는 다음과 같습니다.

1. `player_activity::set_to_null()` 호출

   일찍 끝났거나 데이터 손상, 아이템 소실 같은 문제가 생겼을 때 호출할 수 있습니다. 활동은 백로그에 들어가지 않습니다.

2. `moves_left` <= 0

   이 조건이 참이 되면 finish 함수가 있을 경우 호출합니다. finish 함수는 `set_to_null()`을 호출해야 합니다. finish 함수가
   없으면 activity_actor::do_turn이 `set_to_null()`을 대신 호출합니다.

3. `progress.complete()`

   `moves_left` <= 0과 거의 같지만 추가로 검사하고 진행 시스템을 사용합니다.

4. `Character::cancel_activity`

   활동을 취소하면 `activity_actor::finish`가 실행되지 않으므로 결과도 나오지 않습니다. 대신 `activity_actor::canceled`를
   호출합니다. suspendable 활동이면 사본을 `Character::backlog`에 저장합니다.

## 진행 상황

`progress_counter`는 활동의 진행 상황을 추적하는 클래스입니다.

- targets: 처리할 대상의 대기열입니다. 대상의 이름, moves_total, moves_left를 저장합니다.

- moves_total (0): 활동, 즉 모든 작업을 마치는 데 필요한 이동력의 합계입니다.

- moves_left (): 활동, 즉 모든 작업을 마칠 때까지 남은 이동력입니다.

- idx (1): 지금 처리하는 작업의 번호이며 1부터 셉니다.

- total_tasks (0): 끝난 작업과 대기 중인 작업을 합한 수입니다.

## 참고

캐릭터가 활동하는 동안 매 턴 `activity_actor::do_turn`을 호출합니다. JSON 속성에 따라 필요한 처리를 하고 do_turn 함수를 호출하며,
`moves_left`가 0 이하이면 finish 함수도 호출합니다.

MP3 플레이어로 음악을 듣는 활동처럼 최종 결과 없이 매 턴 무언가를 하는 활동도 있습니다. 음악을 들으면 플레이어의 배터리가 줄고 사기가
오릅니다.

활동을 실행하거나 끝낼 때 _어디서_ 할지, _어떤_ 아이템을 쓸지 같은 정보가 필요하면 활동 액터에 데이터 멤버를 추가합니다. 저장하고
불러온 뒤에도 활동이 유지되도록 그 데이터의 직렬화 함수도 추가합니다.

NPC가 활동할 수도 있으므로 좌표를 저장할 때 주의하세요. 로컬 좌표는 아바타의 위치를 기준으로 하므로 반드시 절대 좌표를 써야 합니다.

### `activity_actor::start`

활동을 캐릭터에게 배정할 때 정확히 한 번 호출합니다. 시간이나 속도를 기준으로 하는 활동에서
`player_activity::moves_left`/`player_activity::moves_total`을 설정할 때 유용합니다.

### `activity_actor::do_turn`

무한 루프를 막으려면 다음 중 하나를 만족해야 합니다.

- `do_turn`에서 `player_activity::progress.moves_left`를 줄입니다.

- `do_turn`에서 활동을 멈춥니다(위의 '종료' 참고).

예를 들어 `move_items_activity_actor::do_turn`은 캐릭터의 현재 이동력으로 옮길 수 있는 만큼 아이템을 옮기고, 남은 대상 아이템이
없으면 활동을 끝냅니다.

### `activity_actor::finish`

활동이 끝났을 때(`moves_left` <= 0) 호출합니다. 반드시 `player_activity::set_to_null()`을 호출하거나 새 활동을 배정해야 합니다.
끝난 활동에는 `Character::cancel_activity`를 호출하지 마세요. 활동의 사본이 `Character::backlog`에 들어가 이미 끝난 활동을 다시
이어서 할 수 있게 됩니다.
