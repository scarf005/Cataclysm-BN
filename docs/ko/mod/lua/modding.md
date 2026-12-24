---
title: Lua 모드 만들기
---

## 게임 실행 중 Lua 다시 불러오기

`Reload Lua Code`에 키를 지정해 누르거나 Lua 콘솔에서 `gdebug.reload_lua_code()`를 실행합니다. 처음에는 지정된 키가
없습니다. 게임이 파일을 감시하지 않으므로 직접 실행해야 합니다. [`preload.lua`](#preloadlua)와 [`main.lua`](#mainlua)를 다시
실행합니다. 게임을 다시 시작해야 하는 것은 [스크립트 예제](./cookbook.md#게임-실행-중-lua-다시-불러오기)에 있습니다.

일반 Lua 스크립트에서 이 명령을 실행하면 예상하지 못한 결과가 생길 수 있습니다.

## 게임 데이터를 불러오는 순서

(R)로 표시한 단계는 Lua를 다시 불러올 때도 실행됩니다. JSON은 다시 불러오지 않습니다.

1. (R) Lua를 쓰는 모드마다 [`preload.lua`](#preloadlua)를 실행합니다.
2. 모드의 JSON을 불러옵니다.
3. 불러온 데이터를 완성합니다. `copy-from`을 이때 처리합니다.
4. Lua를 쓰는 모드마다 [`finalize.lua`](#finalizelua)를 실행합니다.
5. 데이터가 올바른지 검사합니다.
6. (R) Lua를 쓰는 모드마다 [`main.lua`](#mainlua)를 실행합니다.

세 스크립트는 모두 선택 사항입니다.

### `preload.lua`

훅을 등록하고, 아이템 사용 효과처럼 JSON이 참조할 함수를 등록합니다.

### `finalize.lua`

`copy-from`을 처리한 뒤의 JSON 정의를 고치는 용도이지만, 아직 API가 없습니다.

### `main.lua`

모드의 실행 중 상태, 게임 시작 시 초기화, 저장과 불러오기, `preload.lua`에서 등록한 훅의 내용을 작성합니다.
