---
title: 임무 만들기
---

## 임무 시작 시 목표 지점 지정하기

`mission_definition`의 `start`에 `assign_mission_target`을 넣으면 게임이 조건에 맞는 지형을 찾아 임무의 목표 지점으로 지정합니다.
**목표 지점을 찾거나 생성할 수 없으면 임무가 시작되지 않습니다.** 아이템 지급이나 지도 변경 등 다른 시작 효과도 적용되지 않습니다.
NPC가 제안한 임무는 조건이 바뀐 뒤 다시 수락을 시도할 수 있습니다.

예를 들어 다음 설정은 지하 2층에서 네크로폴리스의 지정된 지형을 찾습니다.

```json
{
  "start": {
    "assign_mission_target": {
      "om_terrain": "necropolis_c_44",
      "om_special": "Necropolis",
      "search_range": 180,
      "z": -2,
      "reveal_radius": 1
    }
  }
}
```

- `om_terrain`은 목표로 삼을 오버맵 지형 ID입니다. 이 항목만 필수입니다.
- `om_terrain_match_type`의 기본값은 `TYPE`입니다. 방향을 나타내는 접미사를 제외한 기본 지형 ID를 비교합니다.
- `om_special`에는 지형이 속한 특수 지형의 ID를 지정합니다. 기존 지형을 찾지 못하면 게임이 배치 조건에 따라 특수 지형 전체를 배치하려고 합니다.
- `must_see`가 `true`이면 플레이어가 이미 본 지형만 사용할 수 있으며 새 지형을 생성하지 않습니다.
- `min_distance`와 `search_range`는 최소 거리와 탐색 범위입니다. `z`는 탐색할 층의 절대 높이입니다.
- `reveal_radius`는 목표 주변을 지도에 표시할 반경입니다. 거리와 반경은 오버맵 타일 단위입니다.

[임무 정의와 전체 매개변수 설명(영어)](../../../../en/mod/json/creatures/missions_json.md#assign_mission_target)
