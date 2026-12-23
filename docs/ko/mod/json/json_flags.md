---
title: JSON 플래그
---

## 가구와 지형

### 조사 행동

가구나 지형의 `examine_action`에 넣는 이름입니다. 일부는 C++로, 일부는 Lua로 구현되어 있지만 JSON에서는 같은 방식으로 씁니다.

- `aggie_plant` 식물을 수확합니다.
- `autodoc` 오토닥 콘솔 메뉴를 엽니다. 제대로 작동하려면 `AUTODOC` 플래그와, `AUTODOC_COUCH` 플래그가 있는 인접한 가구가 필요합니다.
- `autoclave_empty` 오염된 CBM이 들어 있고 플레이어에게 물이 충분하면 오토클레이브를 가동합니다.
- `bars` 몸이 무정형(AMORPHOUS)이면 쇠창살 사이로 빠져나갑니다.
- `cardreader` 유효한 카드로 카드 리더기를 사용하거나 해킹을 시도합니다.
- `chainfence` 철책을 넘어갑니다.
- `controls_gate` 연결된 문을 여닫습니다.
- `dirtmound` 씨앗과 식물을 심습니다.
- `elevator` 엘리베이터를 타고 다른 층으로 갑니다.
- `fault` 설명 메시지만 표시합니다.
- `flower_poppy` 변이된 양귀비를 땁니다.
- `fswitch` 스위치를 누르면 바위가 움직입니다.
- `fungus` 지형이 무너지면서 포자를 내뿜습니다.
- `gaspump` 주유기를 사용합니다.
- `none` 아무 일도 하지 않습니다.
- `pedestal_temple` 석화된 안구가 있으면 신전을 엽니다.
- `pedestal_wyrm` 지렁이 괴물(wyrm)을 생성합니다.
- `pit_covered` 구덩이의 덮개를 치웁니다.
- `pit` 널빤지가 있으면 구덩이를 덮습니다.
- `portable_structure` 텐트처럼 휴대할 수 있는 구조물을 철거합니다.
- `recycle_compactor` 순수한 금속 물체를 기본 형태로 압축합니다.
- `rubble` 삽이 있으면 돌무더기를 치웁니다.
- `safe` 금고를 따려고 시도합니다.
- `shrub_marloss` 말로스 덤불에서 열매를 땁니다.
- `shrub_wildveggies` 덤불에서 야생 채소를 땁니다.
- `slot_machine` 도박을 합니다.
- `toilet` 변기의 물을 마시거나 담습니다.
- `trap` 함정을 다룹니다.
- `water_source` 수원에서 물을 마시거나 담습니다.

[전체 플래그와 행동 목록(영어)](../../../en/mod/json/json_flags.md)
