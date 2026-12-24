# 함정

### trap

```json
{
  "type": "trap",                // 함정을 정의합니다
  "id": "tr_caltrops_glass",     // 고유 ID
  "name": "glass caltrops",      // 표시할 이름
  "color": "dark_gray",          // 타일을 쓰지 않거나 스프라이트가 없을 때 표시할 기호의 색
  "symbol": "_",                 // 타일을 쓰지 않거나 스프라이트가 없을 때 표시할 기호
  "looks_like": "tr_caltrops",   // 타일셋에 이 함정의 타일이 없으면 대신 쓸 타일
  "visibility": 6,               // 플레이어가 설치하지 않은 함정을 발견하기 어려운 정도. 지각과 비교합니다. 0이면 플레이어에게 항상 보입니다
  "avoidance": 6,                // 밟았을 때 함정을 피하기 어려운 정도. 0이면 밟아도 작동하지 않습니다
  "difficulty": 0,               // 해체 난이도. 높을수록 어렵습니다
  "action": "caltrops_glass",    // 작동하면 하는 일. 아래 설명을 참고하세요
  "spell_data": { "id": "spell_trap_can_alarm_trigger" },   // `spell` 동작을 쓰는 함정이 시전할 주문의 `id`
  "map_regen": "microlab_shifting_hall",    // `map_regen` 동작을 쓰는 함정이 해당 구역에 적용할 `mapgen_update` 항목
  "remove_on_trigger": true,     // 작동한 뒤 함정을 없앨지 여부. 남아서 계속 작동해야 하면 생략합니다. 지형이 만드는 함정에는 권장하지 않습니다
  "trigger_items": [ "tripwire", "shotgun_d", { "item": "shot_hull", "quantity": 2, "charges": 1 } ],   // 작동하면 나오는 아이템. `quantity`번 만들고 각각 `charges`만큼 채웁니다(탄약처럼 기본 묶음 크기가 있는 아이템에 사용). `beartrap`, `snare_light`, `snare_heavy`, `pit_spikes`, `pit_glass`, `crossbow`는 동작 자체에서도 아이템을 떨어뜨립니다
  "drops": [ "tripwire", "shotgun_d", { "item": "shot_00", "quantity": 2, "charges": 1 } ],   // 해체에 성공하면 나오는 아이템. `quantity`와 `charges`는 `trigger_items`와 같은 방식으로 씁니다
  "vehicle_data": {              // 차량 바퀴가 지나갈 때의 동작. 플레이어나 몬스터가 밟았을 때와는 별개입니다
    "do_explosion": true,        // true이면 함정을 밟은 차량 타일에만 피해를 주지 않고 폭발을 일으킵니다
    "damage": 1000,              // 함정을 밟은 차량 타일이 받는 피해. `do_explosion`이 true이면 폭발 중심의 기본 피해
    "shrapnel": 8,               // 폭발할 때의 파편 피해
    "sound_volume": 10,          // 작동할 때 나는 소리의 크기. 생략할 수 있습니다
    "sound": "Boom!",            // 메시지 기록에 "You hear %s" 형식으로 표시할 소리 설명
    "sound_type": "explosion",   // 가능한 종류: background, weather, music, movement, speech, activity, destructive_activity, alarm, combat, alert, order
    "sound_variant": "default"   // 사용할 소리의 변형
  },
  "benign": true,                // 침낭이나 깔때기처럼 해롭지 않은 물건이라는 뜻입니다. 밟을 때 플레이어에게 확인하지 않고, `PATH_AVOID_DANGER_2` 플래그가 있는 몬스터도 피하지 않습니다. 실제로 해를 끼치는 `action`과 함께 쓰지 마세요
  "funnel_radius": 200           // 깔때기에 사용합니다. 비가 오면 이 값에 따라 물을 모아 같은 타일의 빈 용기를 채웁니다
  "floor_bedding_warmth": -1000, // 침낭 등에 사용합니다. 그 위에서 잘 때 더해지는 보온 효과
},
```

#### action

다음 동작을 쓸 수 있습니다. `none`, `ledge`, `map_regen`, `spell`, `lua`는 trapfunc.cpp에 있고, 나머지는
`data/json/lua/trap_actions.lua`에 있습니다.

- `none` - 아무 일도 하지 않습니다. 깔때기처럼 함정 동작이 필요 없는 것에 씁니다.
- `bubble` - 뽁뽁이를 밟아 터지는 소리만 냅니다.
- `glass` - 밟은 대상에게 약한 베기 피해를 주고 유리가 깨지는 소리를 냅니다.
- `cot` - 플레이어와 NPC에게는 안전하지만, 몬스터는 걸려 비틀거리느라 한 턴을 잃습니다.
- `beartrap` - 피해를 주고, 대상이 빠져나올 때까지 그 타일에 묶어 둡니다. 묶였다면 덫 아이템은 빠져나온 뒤에 떨어집니다.
- `board` - 밟은 대상에게 약한 피해를 주고 행동력을 줄입니다.
- `caltrops` - 밟은 대상에게 피해를 주고 행동력을 줄입니다.
- `caltrops_glass` - `caltrops`와 기본 효과가 같고 유리가 깨지는 소리가 더 납니다.
- `tripwire` - 대상이 걸려 넘어지면 약한 피해를 주고, 옆으로 밀어내며 행동력을 줄입니다.
- `crossbow` - 관통 피해를 주며 빗나갈 수 있습니다. 볼트는 부러질 수 있어서 동작이 직접 떨어뜨립니다.
- `shotgun` - 작동시킨 대상에게 큰 탄환 피해를 줍니다. 함정 ID가 `tr_shotgun_2`이면 한 번이 아니라 두 번 맞습니다.
- `blade` - 작동시킨 대상을 칼날로 쳐서 타격 피해와 베기 피해를 줍니다.
- `snare_light` - 피해를 주고, 대상이 빠져나올 때까지 그 타일에 묶어 둡니다. 효과가 끝나면 관련 아이템이 나옵니다.
- `snare_heavy` - `snare_light`와 비슷하지만 피해가 더 크고, 대상이 빠져나올 때 나오는 아이템이 다릅니다.
- `landmine` - 중간 정도의 피해와 많은 파편을 내며 폭발합니다.
- `boobytrap` - `landmine`과 효과가 같고 작동할 때의 메시지만 다릅니다.
- `telepad` - 대상을 8타일 안의 무작위 위치로 순간이동시키고 teleglow 효과를 줍니다. 벽 속으로 이동할 위험이 있습니다.
- `goo` - 플레이어와 NPC는 점액에 느려지고 피해를 입을 수 있습니다. 슬라임이 아닌 몬스터는 속도가 줄고, 로봇이 아니면
  슬라임으로 변합니다.
- `dissector` - 대상에게 베기 피해를 줍니다. `ROBOT` 종에는 효과가 없습니다.
- `pit` - 대상이 낙하 피해를 입고, 기어 나올 때까지 갇힙니다.
- `pit_spikes` - `pit`에 가시 피해가 더해집니다. 가시가 부러지면 아이템이 나오고 지형이 `t_pit`으로 바뀔 수 있습니다.
- `pit_glass` - `pit_spikes`와 비슷하지만, 부서지면 나무 창 대신 유리 조각이 나옵니다.
- `lava` - 작동시킨 대상에게 큰 열 피해를 줍니다.
- `portal` - 현재 `telepad`와 효과가 같습니다.
- `sinkhole` - 작동하면 지형을 `t_pit`으로 바꾸고 구덩이에 빠지는 효과를 냅니다. 플레이어는 갈고리, 채찍, 긴 밧줄이 있거나 Web
  Diver 변이가 있으면 빠지지 않으려고 시도할 수 있습니다.
- `ledge` - 아래층으로 떨어지며, 낙하 피해를 입을 수 있습니다.
- `temple_flood` - 이상한 신전에서 주변 바닥을 깊은 물로 바꾸는 하드코딩된 이벤트를 일으킵니다. NPC나 몬스터가 아니라 플레이어만
  작동시킬 수 있습니다.
- `temple_toggle` - 이상한 신전에서 빨강, 초록, 파랑 퍼즐 타일을 바닥과 벽 사이에서 전환합니다. 플레이어만 작동시킬 수 있습니다.
- `glow` - 플레이어와 NPC에게 무작위로 방사선이나 섬광 효과를 줍니다. 몬스터는 대신 산성 피해를 입거나 속도가 줄 수 있습니다.
- `hum` - 거의 들리지 않는 소리부터 귀가 먹먹한 소리까지 무작위 크기로 웅웅거립니다.
- `shadow` - 근처에 그림자 몬스터를 불러냅니다. 플레이어만 작동시킬 수 있습니다.
- `map_regen` - 함정의 `map_regen`에 지정한 mapgen 업데이트를 함정이 있는 맵 타일에 적용합니다. 업데이트가 함정을 없애거나
  바꿀 수 있으므로 `remove_on_trigger`와 `trigger_items`는 처리하지 않습니다.
- `drain` - 방어구와 면역을 무시하고 대상에게 아주 작은 피해를 줍니다.
- `spell` - 함정의 `spell_data`에 지정한 주문을 작동시킨 대상을 중심으로 시전합니다. 주문에는 대체로 `min_aoe`가 있어야 하며,
  모든 주문 효과가 제대로 작동하지는 않습니다.
- `snake` - `shadow`와 비슷하게 근처에 그림자 뱀을 불러냅니다. NPC와 몬스터도 작동시킬 수 있습니다.

#### Lua로 만드는 동작

그 밖의 `action`은 `game.itrap_functions`에 있는 Lua 함수의 이름입니다. 게임이 함정을 불러올 때 함수를 찾으므로 `preload.lua`에서
등록하세요. C++에도 Lua에도 없는 이름은 오류입니다.

| params 필드 | 설명                                                       |
| ----------- | ---------------------------------------------------------- |
| `target`    | 함정 위의 아바타, NPC 또는 몬스터. 아이템이 건드리면 `nil` |
| `pos`       | 함정이 있는 곳. 대상이 있는 곳과 다를 수 있습니다          |
| `trap`      | 함정의 ID                                                  |
| `name`      | 번역된 함정 이름                                           |

함정이 작동했으면 `true`를 반환하세요. 그러면 대상이 함정을 알게 됩니다. `trigger_items`와 `remove_on_trigger`를 적용하려면
`finish_trap_at`을 호출하세요. 아바타를 순간이동시키는 등 맵을 움직이는 일보다 먼저 호출해야 합니다.

```lua
-- preload.lua
game.itrap_functions["my_whoopee_cushion"] = function(params)
  if not params.target then return false end
  gapi.sound({ pos = params.pos, volume = "60 dB", category = "alarm", text = "Pfft!" })
  gapi.get_map():finish_trap_at(params.pos)
  return true
end
```

모드가 이미 있는 Lua 동작의 이름으로 함수를 등록하면, 그 동작을 쓰는 모든 함정에 새 함수가 적용됩니다.
