---
title: 자주 묻는 질문
---

# 요소 추가하기

## 몬스터 추가

1. `data/json/monsters.json`을 편집하거나 새 json 파일을 만들어 새 몬스터의 정의를 넣습니다
   (기존 항목을 복사하는 것이 좋습니다).
2. id 값이 다른 모든 몬스터 유형 사이에서 중복되지 않는지 확인합니다.
3. 이제 몬스터 유형은 유효하지만 아직 생성되지는 않습니다. 비슷한 몬스터들과 함께 생성되게 하려면
   monstergroups.json을 편집합니다. 알맞은 배열을 찾아 몬스터의 식별자(예: `mon_zombie`)를 넣습니다.
   `cost_multiplier`는 생성 비용을 높입니다. 비용이 높을수록 더 많은 '칸'을 차지하며, freq는 생성 빈도입니다.
   `mongroupdef.cpp`를 참고하세요.
4. 몬스터가 아이템을 떨어뜨리게 하려면 `monster_drops.json`을 편집합니다. 해당 몬스터 유형의 배열을 새로 만들어,
   지닐 수 있는 모든 map item group과 각각의 확률 값을 적습니다.
5. 몬스터는 특수 공격을 가질 수 있습니다. `data/json/lua/monster_attacks/`에 공격이 일어났는지를 반환하는 함수로
   Lua로 작성하고, 그 id를 몬스터의 `special_attacks`에 적습니다. 공격할 수 있는 조건을 `when`에 명시하면
   엔진은 그때에만 함수를 호출합니다. [몬스터 특수 공격](../mod/lua/cookbook.md#몬스터-특수-공격)을 참고하세요.
6. 몬스터가 죽을 때 하는 일은 `death_function`에 id 목록으로 적습니다. 대부분의 몬스터는 시체를 남기는 `NORMAL`,
   살점이 튀는 `SPLATTER`, 로봇의 잔해를 남기는 `BROKEN`을 쓰며, 이 셋은 `mondeath.cpp`에 있습니다. 나머지는
   `data/json/lua/monster_deaths.lua`에 Lua로 작성합니다. 모드에서는 `preload.lua`에
   `game.monster_death_functions["my_death"] = function(params) ... end`로 등록합니다. 함수는 `params.monster`와
   `params.killer`를 받으며, 죽인 이가 없으면 `params.killer`는 nil입니다. 대부분의 몬스터가 남기는 것도 남기려면
   `params.monster:leave_corpse()`나 `params.monster:leave_wreck()`를 호출하세요.
7. 플래그를 추가하면 `json_flags.md`와 `mtype.h`에 설명을 적으세요. 부탁합니다. 그러지 않으면
   밤중에 당신의 피를 산으로 바꿔 놓겠습니다.

## 지도에 구조물 추가

대부분의 "일반" 건물은 도시(서로 비교적 가까이 있는 건물들의 큰 무리)에 생성됩니다.

`omdata.h` 파일의 enum `oter_id` 구조에 건물의 이름(코드 식별자)을 정의합니다.

건물이 overmap에서 여러 방향으로 표시되게 하려면 방향마다 하나씩 식별자 4개를 추가해야 합니다
(각각 `south`, `east`, `west`, `north`에 해당합니다).

같은 파일의 `const oter_t oterlist[num_ter_types]` 구조에서 건물이 어떻게 표시되는지, 시야를 얼마나
가리는지, 어떤 extras 집합을 가지는지 정의합니다. 예:

```cpp
{"mil. surplus", '^', c_white, 5, build_extras, false, false},
{"mil. surplus", '>', c_white, 5, build_extras, false, false},
{"mil. surplus", 'v', c_white, 5, build_extras, false, false},
{"mil. surplus", '<', c_white, 5, build_extras, false, false}
```

이 구조의 앞부분에 있는 주석이 꽤 유용합니다. `mapgen.cpp` 파일에서 `draw_map(...);`이라는 서브루틴을 찾으면
거대한 분기문("switch")이 있습니다. 여기에 새 case 문을 추가해 새 건물을 정의하는 코드를 넣습니다.

대부분의 건물은 `SEEX*2 x SEEY*2` 타일의 정사각형 위에 지어진다는 점을 알아 두세요.

건물이 도시 경계 안뿐 아니라 밖에서도 생성되게 하려면 `omdata.h` 파일의 구조들을 참고하세요
(`#define OMSPEC_FREQ 7` 줄부터입니다).

이 구조들에는 소스 코드에도 주석이 달려 있습니다. enum `omspec_id` 구조의 `NUM_OMSPECS` 앞에 새 식별자를 추가한 뒤
`const overmap_special overmap_specials[NUM_OMSPECS]` 배열에 레코드를 추가합니다. 예:

```cpp
{ot_toxic_dump,   0,  5, 15, -1, mcat_null, 0, 0, 0, 0, &omspec_place::wilderness,0}
```

위 예제에 있는 상수들의 의미는 소스 코드의 `struct overmap_special` 구조에 달린 주석에 설명되어 있습니다.

## 바이오닉 추가

1. `data/json/bionics.json`을 편집해 비슷한 종류 근처에 바이오닉을 추가합니다. 각 필드에 대한 자세한 설명은
   `JSON_INFO.md`를 참고하세요.
2. 바이오닉을 게임 세계에서 아이템으로 얻을 수 있게 하려면 `item_groups.json`에 추가하고,
   `data/json/items/bionics.json`에 바이오닉 아이템을 추가합니다.
3. 효과는 알맞은 파일에 직접 코드로 작성합니다. 작동식 바이오닉은 `bionics.cpp`의
   `player::activate_bionic` 함수를 편집합니다.
4. 바이오닉 원거리 무기는 대응하는 바이오닉 무기를 `ranged.json`에 추가하고 `BIONIC_WEAPON` 플래그를 붙입니다.
5. 바이오닉 근접 무기는 바이오닉 무기를 `data/json/items/melee.json`에 추가하고 최소한
   `NON_STUCK`, `NO_UNWIELD`를 붙입니다.

## 방어구의 보호 계산 방식

1. 플레이어가 특정 신체 부위를 맞으면, 방어구의 보호 범위(coverage)에 따라 방어구에 맞는지
   가려지지 않은 부분에 맞는지가 결정됩니다(`1d100`을 굴려 보호 범위와 비교합니다).
2. 위 판정에 실패하면(즉 굴린 값이 보호 범위보다 크면) 방어구는 그 타격의 피해를 전혀 흡수하지 않으며
   손상되지도 않습니다.
3. 위 판정에 성공하면 방어구에 맞으며, 피해 일부를 흡수할 수 있고 그 과정에서 손상될 수 있습니다.
4. 해당 신체 부위에 입은 방어구의 각 겹마다 위 단계를 반복합니다.
5. 방어구는 타격 피해와 베기 피해를 막아 줍니다. 이 값은 방어구 두께에 `materials.json`에 있는
   재료의 타격 저항 계수와 베기 저항 계수를 각각 곱해 결정합니다.
6. 방어구가 두 가지 재료로 만들어졌으면 주재료(`66%`)와 부재료(`33%`)의 가중 평균을 사용합니다.
7. 재료의 저항 계수는 `PAPER` 재료를 기준으로 한 상대값입니다(균형을 위해 약간의 조정이
   필요할 수 있습니다).

## iuse 함수 추가

1. 새 아이템 사용 코드를 `iuse.cpp`와 `iuse.h`에 추가합니다.
2. 새 json_flag를 아이템에 추가합니다. 그리고 `item_factory.cpp`에서 iuse 함수와 연결합니다.
3. 새 플래그를 `json_flags.md`에 문서화합니다.

## 산 저항

산 저항은 아이템이 산 필드에 어떻게 반응하는지 결정합니다. 아이템의 산 저항은 재료들의 산 저항의 가중 평균입니다
(`item::acid_resist` 참고).

- 아이템의 산 저항이 0이면 매 턴 부식됩니다.
- 아이템의 산 저항이 0보다 크면 매 턴 부식될 확률이 있습니다.
- 아이템의 산 저항이 9보다 크면 산에 완전히 면역입니다.

산 저항 값은 `materials.json`에 있으며 다음과 같이 정의됩니다.

- 0 - 산 저항 없음(금속)
- 1 - 산에 어느 정도 저항함
- 2 - 산에 매우 강함
- 3 - 산에 완전히 저항함

# FAQ

**Q: 아이템이 NPC의 소지품에 나타나지 않게 하려면 어떻게 하나요?**

A: 아이템에 `TRADER_AVOID` 플래그를 추가하세요.

**Q: 지도 객체들은 대체 어떻게 되어 있는 건가요?**

A: 관련된 지도 객체는 submap, mapbuffer, map, overmap입니다. submap은 실제 지도 데이터를
SEEXxSEEY 크기의 조각으로 담습니다. 차량과 생성 지점은 비교적 드물게 있으므로 vector에 저장합니다.
submap은 하나뿐인 전역 mapbuffer인 MAPBUFFER에 있습니다. map은 현재 활성 상태인 플레이어 주변 영역을
감싼 객체입니다. grid라는, MAPSIZE * MAPSIZE개의 submap 포인터 배열을 가지고 있습니다. 이것은 2차원 배열이지만
(의문스러운) 색인 목적으로 1차원 배열에 대응시켜 놓았습니다. 플레이어가 한 submap에서 다른 submap으로 이동하면
`map::shift()`가 호출됩니다. 이 함수는 플레이어가 중앙에 있도록 grid의 포인터를 옮깁니다. grid의 진행 방향 가장자리는
`map::load()`가 채웁니다. 전에 방문한 적이 있는 submap이면 MAPBUFFER에서 불러옵니다. 그렇지 않으면 대응하는
overmap 칸의 유형에 따라 2x2 크기의 submap 묶음을 생성합니다. overmap은 지도의 큰 규모 구조(도시, 숲, 강, 도로
등의 위치와 배치)를 담습니다. overmap의 개수에는 제한이 없습니다. 플레이어가 새 지역에 들어가면 overmap이
추가로 생성됩니다.

**Q: NPC/몬스터와 지도는 어떤 관계인가요? 어떻게, 어디에 저장되나요? 저장되기는 하나요?**

A: 이제 모든 NPC는 overmap에 저장됩니다. active npcs에는 현재 활성 상태인 NPC만 들어 있습니다. 활성 NPC의
좌표와 overmap 좌표는 서로 다릅니다. 따라서 NPC를 저장할 때 좌표를 변환해야 합니다. 그러지 않으면
NPC가 잘못된 위치에 저장됩니다. 그리고 네, 저장됩니다.
