---
title: Luaスクリプトの例
---

## 調べる動作ができるか確認する

ジャンプのようなキーは、動作できるマスを強調表示します。`game.examine_checks` に同じ名前で登録した関数がそれを判定します。
関数は `user` と `pos` を受け取って `bool` を返します。状態を変えたり、メッセージを出したりしてはいけません。

```lua
local can_jump = game.examine_checks["jump_over_tile"]
game.examine_checks["jump_over_tile"] = function(params)
    return params.user:get_stamina() > 5000 and can_jump(params)
end
```

`game.examine_functions` の関数はこの確認とは別に実行されるため、同じ条件を自分で確認する必要があります。

## モンスターの特殊攻撃

モンスターの特殊攻撃を Lua 関数で作成できます。`game.monster_attack_functions` に攻撃の ID で登録します。

| コールバック | params のフィールド | 戻り値 |
| ------------ | ------------------- | ------ |
| (単一)       | `monster`           | `bool` |

関数は `preload.lua` で登録します。ゲームはすべての `preload.lua` を実行した後、JSON を読み込む前にこのテーブルを読み取ります。
`main.lua` で追加した項目は反映されません。

モンスターの JSON では、`special_attacks` に攻撃の ID とクールダウン（ターン数）を指定します。ID に `lua:` は付けません。
`[ "my_squeak", 10 ]` と `{ "id": "my_squeak", "cooldown": 10 }` は同じ意味です。Lua、C++、`monster_attacks.json`
のどこにもない ID を指定すると JSON エラーになります。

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

ゲームは、クールダウンが終わった攻撃の関数を呼び出します。目標がいるか、攻撃が届くかは関数の中で確認してください。

- 攻撃した場合は `true` を返します。クールダウンが再び始まり、モンスターはその行動で他の特殊攻撃を行いません。
- 攻撃しなかった場合は `false` を返します。攻撃は使用可能なまま残り、モンスターは同じ行動で他の特殊攻撃を試すことができます。

攻撃しても行動力は自動では減らないため、`z:mod_moves` に負の値を渡します。関数でエラーが起きると、ゲームはエラーを表示し、
クールダウンを再び開始します。

ゲーム本体の Lua による攻撃は `data/json/lua/monster_attacks.lua` にあります。MOD が同じ ID で関数を登録すると、その ID
を使うすべてのモンスターの攻撃が置き換わります。元の関数を呼び出すこともできます。

```lua
local dance = game.monster_attack_functions["DANCE"]
game.monster_attack_functions["DANCE"] = function(params)
    gapi.add_msg("音楽が始まります。")
    return dance(params)
end
```

このテーブルにあるのは Lua で書かれた攻撃だけです。`GRAB` のようにまだ C++ にある攻撃も同じ ID で登録して置き換えられますが、
元の値は `nil` です。

[すべての例（英語）](../../../en/mod/lua/cookbook.md)

## ゲーム実行中の Lua の再読み込み

Lua ファイルを編集した後、`Reload Lua Code` に割り当てたキーを押すか、Lua コンソールで `gdebug.reload_lua_code()` を実行します。
ゲームはすべての MOD の `preload.lua` と `main.lua` を再び実行し、それらが `require` するファイルもディスクから読み直します。
すでに存在するアイテム、モンスター、罠、家具と進行中の行動も新しい関数を使います。

ファイルにエラーがあると、ゲームはエラーを表示し、以前のコードをすべてそのまま使います。

そのまま残るもの:

- `game.mod_storage` の値。`preload.lua` が設定する値は、ワールドにまだ値がないときだけ使われます。
- `game.mod_runtime` の値のうち、スクリプトが再び設定しないもの。
- フックは一度ずつ実行されます。ゲームの途中でコールバックが追加したフックも残ります。

再起動が必要なもの。ゲームは該当するコールバックの名前をメッセージで知らせます。

- `game.iuse_functions` のように JSON が参照するテーブルに追加した新しい名前や、`can_use` などの新しいフィールド。
- 削除したコールバックや、関数からテーブルに変えたコールバック。再起動するまで以前のコードが実行されます。

メッセージなしで再起動が必要なもの: JSON ファイル、`finalize.lua`、コールバックのテーブルにある関数以外の値。
再読み込みでは `on_game_load` フックは実行されません。
